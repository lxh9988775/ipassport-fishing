/* spm.c — 《十八平米》LVGL 应用层。
 *
 * 屏幕 240x320，三键：◁左(UP) 选上一项 / 〇中(OK) 确认 / ▷右(DOWN) 选下一项。
 * 玩法逻辑全在 spm_state.c；本文件只负责显示与按键分发。
 *
 * 流程：白天选活儿 → 回屋(看今晚/喂猫) → 夜里逐件事件抉择 → 过夜结算 →
 *       早晨看结果 → 次日白天。猫身体归零/欠租3期/交满4期进入结局屏。
 *
 * 铁律：
 *  1) 所有 lv_* 只在 game_task 持锁调用；按键回调只入队。
 *  2) 周期刷新只在内容变化时 set_text/set_src/set_pos（每对象存 last 快照），
 *     相同则完全不碰 LVGL，杜绝发烫/WDT。
 *  3) 背景 RGB565 move_to_index(0) 沉底；猫 RGB565A8 只切 src、只改 y，不 set_size。
 *  4) 面板 pad_all=0；中文 label 常驻只改 text（魔法线验证路径，不用 HIDDEN）。
 *  5) LV_MEM 96KB，无整屏半透明层。
 */
#include "spm_state.h"
#include "spm_assets.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "spm";

LV_FONT_DECLARE(spm_cjk_16);

#define SCR_W 240

enum { SC_DAY=0, SC_HOME, SC_NIGHT, SC_DIARY, SC_MORNING, SC_ENDING, SC_LEDGER };
enum { ACT_OK=0, ACT_PREV, ACT_NEXT };

typedef struct { bsp_btn_t btn; bsp_btn_ev_t ev; } btn_ev_t;

static QueueHandle_t s_btn_q;
static spm_state_t st;
static int screen = SC_DAY;
static int cursor = 0;
static spm_result_t last_result;
static bool need_refresh = true;

/* UI 对象 */
static lv_obj_t *bg_img, *cat_img;
static lv_obj_t *l_top, *l_energy, *l_rent, *l_scene, *l_opts, *l_hint, *l_toast;

/* 快照（上次真正写入的字符串）+ 本次要显示的内容（tmp） */
#define BUF 200
static char last_top[BUF], last_energy[BUF], last_rent[BUF], last_scene[BUF], last_opts[BUF], last_hint[BUF], last_toast[BUF];
static char tmp_top[BUF], tmp_energy[BUF], tmp_rent[BUF], tmp_scene[BUF], tmp_opts[BUF], tmp_hint[BUF], tmp_toast[BUF];
static const void *s_cat_src = NULL;

static uint32_t now_ms(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

static void use_cjk(lv_obj_t *l) {
    lv_obj_set_style_text_font(l, &spm_cjk_16, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xEDE5D4), 0);
}

static lv_obj_t *mk_label(lv_obj_t *parent, int x, int y, int w) {
    lv_obj_t *l = lv_label_create(parent);
    use_cjk(l);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* 只有新内容与上次不同才真正 set_text —— 头号防发烫手段 */
static void set_text_if(lv_obj_t *l, char *last, const char *s) {
    if (strncmp(last, s, BUF - 1) == 0) return;
    snprintf(last, BUF, "%s", s);
    lv_label_set_text(l, last);
}

/* 心力 5 格：● 满 / ○ 空；房租进度条：■ 已攒 / · 未攒（只用字库里有的符号） */
static void energy_bar(char *buf, int v) {
    int i;
    if (v < 0) { v = 0; }
    if (v > 5) { v = 5; }
    buf[0] = 0;
    for (i = 0; i < v;  i++) strcat(buf, "\xE2\x97\x8F");   /* ● U+25CF */
    for (i = v; i < 5;  i++) strcat(buf, "\xE2\x97\x8B");   /* ○ U+25CB */
}
static void rent_bar(char *buf, int money) {
    int slots = 10, on = money * slots / 500, i;
    buf[0] = 0;
    if (on > slots) { on = slots; }
    if (on < 0) { on = 0; }
    for (i = 0; i < on;    i++) strcat(buf, "\xE2\x96\xA0"); /* ■ U+25A0 */
    for (i = on; i < slots; i++) strcat(buf, "\xC2\xB7");    /* · U+00B7 */
}

static void set_toast(const char *s) { snprintf(tmp_toast, BUF, "%s", s); need_refresh = true; }

/* ---------- 流程 ---------- */
static void reset_game(void) {
    spm_init(&st, (uint16_t)(now_ms() & 0xFFFF));
    spm_draw_events(&st);
    screen = SC_DAY; cursor = 0; memset(&last_result, 0, sizeof(last_result));
    memset(last_top,0,sizeof(last_top)); memset(last_scene,0,sizeof(last_scene));
    memset(last_opts,0,sizeof(last_opts)); memset(last_hint,0,sizeof(last_hint));
    need_refresh = true;
}

/* 夜里所有事件处理完 -> 过夜结算 -> 日记卡（演示版多一步） */
static void settle_to_diary(void) {
    memset(&last_result, 0, sizeof(last_result));
    spm_finish_night(&st, &last_result);   /* 内部已 draw 下一夜的 events、queue_at=0 */
    screen = SC_DIARY; cursor = 0; need_refresh = true;
}

static void do_ok(void) {
    switch (screen) {
    case SC_ENDING:
        if (st.ending == SPM_END_SETTLED) { st.ending = SPM_END_NONE; screen = SC_DAY; }
        else reset_game();
        cursor = 0; need_refresh = true; break;

    case SC_DAY:
        if (!spm_day_work(&st, cursor, &last_result)) { set_toast("接私活要关系，也要心力≥2"); return; }
        screen = SC_HOME; cursor = 1; need_refresh = true; break;

    case SC_HOME:
        if (cursor == 1) {
            if (!spm_feed_cat(&st, &last_result)) { set_toast("钱不够，喂不了"); return; }
            set_toast("喂了猫 · 猫精神+1"); need_refresh = true;
        } else { cursor = 0; screen = SC_NIGHT; need_refresh = true; }
        break;

    case SC_NIGHT: {
        const spm_event_t *ev = spm_current_event(&st);
        if (!ev) { settle_to_diary(); break; }
        if (!spm_can_choice(&st, cursor)) { set_toast("钱不够，这件事做不了，换一个"); return; }
        if (!spm_choose(&st, cursor, &last_result)) { set_toast("现在做不了这件事"); return; }
        st.queue_at++;
        if (st.queue_at >= st.queue_n) settle_to_diary();  /* 关键：过夜结算 -> 日记 */
        else { cursor = 0; need_refresh = true; }
        break;
    }

    case SC_DIARY:
        /* 演示版：落下日记这页 -> 早晨；若已触发结局则进结局屏 */
        if (st.ending != SPM_END_NONE) screen = SC_ENDING;
        else screen = SC_MORNING;
        cursor = 0; need_refresh = true; break;

    case SC_MORNING:
        screen = SC_DAY; cursor = 0; need_refresh = true; break;

    case SC_LEDGER:
        screen = SC_MORNING; cursor = 0; need_refresh = true; break;
    }
}

static void move_cursor(int dir) {
    int n = 3;
    if (screen == SC_HOME) n = 2;
    else if (screen == SC_NIGHT) { const spm_event_t *ev = spm_current_event(&st); n = ev ? 3 : 1; }
    else if (screen == SC_DIARY) n = 3;
    else if (screen == SC_MORNING || screen == SC_ENDING || screen == SC_LEDGER) n = 1;
    cursor = (cursor + dir + n) % n;
    need_refresh = true;
}

static void handle_act(int act) {
    /* 演示版：▷ 在白天是翻页(进账本)、在早晨是看账本 */
    if (act == ACT_NEXT && (screen == SC_DAY || screen == SC_MORNING)) {
        screen = SC_LEDGER; cursor = 0; need_refresh = true; return;
    }
    if (act == ACT_OK) do_ok();
    else if (act == ACT_PREV) move_cursor(-1);
    else if (act == ACT_NEXT) move_cursor(1);
}

/* ---------- 文案构建（写入 tmp_*） ---------- */
static void build_text(void) {
    /* 顶栏：第 N 夜 + 钱（演示版把心力单独一行画成 5 格） */
    snprintf(tmp_top, BUF, "第 %u 夜      ¥ %d", st.night, st.money);
    energy_bar(tmp_energy, st.energy);

    int left = spm_rent_nights_left(&st);
    /* 房租进度条演示版：距交租 N 夜 · 条 · 还差 ¥X */
    char bar[64]; rent_bar(bar, st.money);
    if (st.money >= SPM_RENT_AMOUNT)
        snprintf(tmp_rent, BUF, "交租 %d 夜 · %s · 够了", left, bar);
    else
        snprintf(tmp_rent, BUF, "交租 %d 夜 · %s · 差 ¥%d", left, bar, SPM_RENT_AMOUNT - st.money);

    /* 预警（不覆盖用户临时 toast，仅在无 toast 时显示） */
    if (tmp_toast[0] == 0) {
        if (spm_warn_cat(&st) == 2)      snprintf(tmp_toast, BUF, "猫站不稳了，今晚不喂它就会走");
        else if (spm_warn_cat(&st) == 1) snprintf(tmp_toast, BUF, "猫走路打晃，花 ¥30 喂它还来得及");
        else if (spm_warn_rent(&st))     snprintf(tmp_toast, BUF, "房东放话：再欠一期就得搬");
    }

    if (screen == SC_DAY) {
        snprintf(tmp_scene, BUF, "白天 · 今天做点什么");
        const char *labels[3] = {"零散工 ¥+120 心力-2", "接私活 ¥+220 心力-3", "歇一天 ¥+0 心力+2"};
        char b[BUF]; b[0]=0;
        for (int i=0;i<3;i++) {
            const char *mark = (i==cursor)?"▶":" ";
            const char *dim = (i==1 && !spm_can_private(&st))?" (需关系)":"";
            snprintf(b+strlen(b), sizeof(b)-strlen(b), "%s %s%s\n", mark, labels[i], dim);
        }
        snprintf(tmp_opts, BUF, "%s", b);
        snprintf(tmp_hint, BUF, "◁ 选  ○ 确认  ▷ 账本");

    } else if (screen == SC_HOME) {
        snprintf(tmp_scene, BUF, "回屋 · 猫在窗边");
        snprintf(tmp_opts, BUF, "%s 看看今晚\n%s 喂猫 ¥30 猫精神+1",
                 cursor==0?"▶":" ", cursor==1?"▶":" ");
        snprintf(tmp_hint, BUF, "◁ 选  ○ 确认  ▷ 选");

    } else if (screen == SC_NIGHT) {
        const spm_event_t *ev = spm_current_event(&st);
        if (!ev) { snprintf(tmp_scene,BUF,"夜里 · 没事发生"); tmp_opts[0]=0; }
        else {
            const char *pool = ev->pool==SPM_POOL_LANDLORD?"房东":ev->pool==SPM_POOL_FAMILY?"家人":
                               ev->pool==SPM_POOL_BODY?"身体":ev->pool==SPM_POOL_CHANCE?"机会":
                               ev->pool==SPM_POOL_FRIEND?"朋友":"猫";
            snprintf(tmp_scene, BUF, "夜里·%s\n%s", pool, ev->text);
            char b[BUF]; b[0]=0;
            for (int i=0;i<3;i++) {
                const char *mark = (i==cursor)?"▶":" ";
                const char *aff = spm_can_afford(&st,&ev->choices[i].now)?"":" (钱不够)";
                snprintf(b+strlen(b), sizeof(b)-strlen(b), "%s %s%s\n", mark, ev->choices[i].label, aff);
            }
            snprintf(tmp_opts, BUF, "%s", b);
        }
        snprintf(tmp_hint, BUF, "◁ 选  ○ 确认  ▷ 选");

    } else if (screen == SC_DIARY) {
        /* 演示版：夜里收尾写一张日记卡，三句里选一句落下 */
        static const char *lines[3] = {
            "今天也没赢，但没输。",
            "账还没算完，猫先睡了。",
            "有人回了句话，灯就没那么暗。"
        };
        snprintf(tmp_scene, BUF, "收尾 · 一张日记卡\n写下今晚的一句话。");
        char b[BUF]; b[0]=0;
        for (int i=0;i<3;i++)
            snprintf(b+strlen(b), sizeof(b)-strlen(b), "%s %s\n",
                     (i==cursor)?"▶":" ", lines[i]);
        snprintf(tmp_opts, BUF, "%s", b);
        snprintf(tmp_hint, BUF, "◁▷ 换一句   ○ 落下这页");

    } else if (screen == SC_MORNING) {
        snprintf(tmp_scene, BUF, "醒来 · 第 %u 夜", st.night);
        char b[BUF]; b[0]=0;
        if (last_result.result_kind==2)      snprintf(b,sizeof(b),"房租交上了，屋子添了件东西。");
        else if (last_result.result_kind==3) snprintf(b,sizeof(b),"房租欠着，房东来过一趟。");
        else if (last_result.result_kind==1) snprintf(b,sizeof(b),"昨晚的事，回来了。");
        else                                 snprintf(b,sizeof(b),"日子照旧，猫还醒着。");
        /* 演示版早晨显示最新一期账本 */
        if (st.ledger_n > 0) {
            const spm_ledger_t *rec = &st.ledger[st.ledger_n-1];
            char b2[BUF * 2];
            b[BUF/2] = 0;  /* 限长，避免拼接溢出 */
            snprintf(b2, sizeof(b2), "%s\n\n第 %u 期账本 · %s\n挣 ¥%d 花 ¥%d 房租 ¥%d",
                     b, rec->period, rec->paid?"交上了":"欠着",
                     rec->earned, rec->spent, rec->rent);
            snprintf(tmp_opts, BUF, "%.*s", BUF-1, b2);
        } else {
            snprintf(tmp_opts, BUF, "%s", b);
        }
        snprintf(tmp_hint, BUF, "○ 过今天   ▷ 看账本");

    } else if (screen == SC_LEDGER) {
        snprintf(tmp_scene, BUF, "账本 · 日子怎么过的");
        char b[BUF]; b[0]=0;
        if (st.ledger_n == 0) snprintf(b, sizeof(b), "还没到过交租夜。");
        else {
            int shown=0;
            for (int i=(int)st.ledger_n-1; i>=0 && shown<4; i--, shown++) {
                const spm_ledger_t *rec=&st.ledger[i];
                char one[128];
                snprintf(one, sizeof(one), "第 %u 期 · %s  挣¥%d 花¥%d 结余¥%d\n",
                         rec->period, rec->paid?"交上":"欠着", rec->earned, rec->spent, rec->money_after);
                strncat(b, one, sizeof(b)-strlen(b)-1);
            }
        }
        char foot[96];
        snprintf(foot, sizeof(foot), "\n交租 ¥500 / 每7夜 · 已交 %u · 欠 %u", st.rent_paid, st.rent_owed);
        strncat(b, foot, sizeof(b)-strlen(b)-1);
        snprintf(tmp_opts, BUF, "%s", b);
        snprintf(tmp_hint, BUF, "○ 返回");

    } else if (screen == SC_ENDING) {
        if (st.ending == SPM_END_CAT_LEFT)
            snprintf(tmp_scene,BUF,"猫走了\n\n它三天没吃上东西，昨晚蹲在门口，天亮时不在了。桌上留着没动过的猫粮。\n\n○ 重开一局");
        else if (st.ending == SPM_END_MOVED_OUT)
            snprintf(tmp_scene,BUF,"搬出十八平米\n\n房东第三次来过之后，你开始收东西。箱子不大，几年下来也就这些。\n\n○ 重开一局");
        else
            snprintf(tmp_scene,BUF,"在这座城站住了\n\n第四期房租交出去的时候，你没多想。猫在窝里翻了个身，窗外还是那些灯。\n\n○ 接着过日子");
        tmp_opts[0]=0;
        snprintf(tmp_hint, BUF, "○ 重新开始");
    }

}

static void refresh_ui(void) {
    build_text();
    {   /* 首帧诊断：确认 build_text 真的产出内容 */
        static bool s_logged = false;
        if (!s_logged) {
            ESP_LOGI(TAG, "first frame: top='%s' scene='%s' opts='%s'", tmp_top, tmp_scene, tmp_opts);
            s_logged = true;
        }
    }
    set_text_if(l_top,  last_top,  tmp_top);
    set_text_if(l_energy,last_energy,tmp_energy);
    set_text_if(l_rent, last_rent, tmp_rent);
    set_text_if(l_scene,last_scene,tmp_scene);
    set_text_if(l_opts, last_opts, tmp_opts);
    set_text_if(l_hint, last_hint, tmp_hint);
    set_text_if(l_toast,last_toast,tmp_toast);
    /* toast 是一次性的：显示后清空 tmp，下次无新 toast 时不再显示 */
    tmp_toast[0] = 0;

    /* 猫睁眼/闭眼切 src；呼吸只改 y。猫走了结局切到空窗（用背景露白，隐藏猫） */
    /* 猫图静止：不做呼吸位移、不切眨眼帧。
       背景全屏图 + 猫透明层已首帧绘制，任何周期性的 set_y / set_src
       都会触发整区域重绘 + alpha 混合，C3 单核持续发烫。
       只有"猫走了"结局切到 1x1 空图（余烬线验证路径，不用 HIDDEN）。 */
    bool cat_gone = (screen==SC_ENDING && st.ending==SPM_END_CAT_LEFT);
    const void *want_src = cat_gone ? &spm_none_dsc : &spm_cat_open_dsc;
    if (want_src != s_cat_src) {
        lv_img_set_src(cat_img, want_src);
        s_cat_src = want_src;
    }
}

static void build_ui(void) {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);

    /* 顶栏底色条：演示版顶部是深色 HUD 区 */
    lv_obj_t *topbar = lv_obj_create(scr);
    lv_obj_set_pos(topbar, 0, 0);
    lv_obj_set_size(topbar, 240, 62);
    lv_obj_set_style_pad_all(topbar, 0, 0);
    lv_obj_set_style_bg_color(topbar, lv_color_hex(0x0E0C09), 0);
    lv_obj_set_style_bg_opa(topbar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_style_radius(topbar, 0, 0);
    lv_obj_move_to_index(topbar, 1);   /* 在背景图之上、猫之下 */

    bg_img = lv_img_create(scr);
    lv_img_set_src(bg_img, &spm_bg_dsc);
    lv_obj_set_pos(bg_img, 0, 0);
    lv_obj_set_style_pad_all(bg_img, 0, 0);
    lv_obj_move_to_index(bg_img, 0);

    cat_img = lv_img_create(scr);
    lv_img_set_src(cat_img, &spm_cat_open_dsc);
    /* 猫放到门口偏右的小位置（演示版是场景里的小猫，不是占满半屏的大头） */
    lv_obj_set_pos(cat_img, 156, 64);
    lv_obj_set_style_pad_all(cat_img, 0, 0);
    s_cat_src = &spm_cat_open_dsc;

    /* 顶栏三行：第N夜+钱 / 心力5格 / 房租进度条 */
    l_top    = mk_label(topbar, 8, 3, 224);
    l_energy = mk_label(topbar, 8, 24, 224);
    l_rent   = mk_label(topbar, 8, 43, 224);
    lv_obj_set_style_text_color(l_top, lv_color_hex(0xE8B260), 0);
    lv_obj_set_style_text_color(l_rent, lv_color_hex(0x9DB5A0), 0);

    /* 面板：深棕底 + 金边（演示版配色），位置上移占中部 */
    lv_obj_t *panel = lv_obj_create(scr);
    lv_obj_set_pos(panel, 6, 118);
    lv_obj_set_size(panel, 228, 156);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x181410), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xC08A3E), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_radius(panel, 8, 0);
    lv_obj_set_style_pad_left(panel, 10, 0);
    lv_obj_set_style_pad_top(panel, 8, 0);

    l_scene = mk_label(panel, 2, 0, 204);
    lv_obj_set_style_text_color(l_scene, lv_color_hex(0xE8B260), 0);
    l_opts  = mk_label(panel, 2, 52, 204);
    l_hint  = mk_label(scr, 8, 288, 224);
    l_toast = mk_label(scr, 8, 264, 224);
    lv_obj_set_style_text_color(l_toast, lv_color_hex(0xE8B260), 0);

    /* 资源诊断：确认对象创建成功、贴图/字库数据真的落地（黑屏定位用） */
    ESP_LOGI(TAG, "ui obj scr=%p kids=%d bg=%p cat=%p top=%p panel=%p scene=%p opts=%p hint=%p toast=%p",
             (void*)scr, lv_obj_get_child_cnt(scr), (void*)bg_img, (void*)cat_img,
             (void*)l_top, (void*)panel, (void*)l_scene, (void*)l_opts, (void*)l_hint, (void*)l_toast);
    ESP_LOGI(TAG, "res bg=%dx%d stride=%d dsz=%lu cf=%d cat_dsz=%lu font_lh=%d glyphfn=%p",
             spm_bg_dsc.header.w, spm_bg_dsc.header.h, spm_bg_dsc.header.stride,
             (unsigned long)spm_bg_dsc.data_size, (int)spm_bg_dsc.header.cf,
             (unsigned long)spm_cat_open_dsc.data_size,
             spm_cjk_16.line_height, (const void*)spm_cjk_16.get_glyph_dsc);

    need_refresh = true;
}

/* ---------- 主循环与按键 ---------- */
static void game_task(void *arg) {
    (void)arg;
    for (;;) {
        /* 事件驱动：阻塞等按键，不在 30ms 空转。
           背景图 240x320 + 猫 RGB565A8 首帧已绘制，任何无谓的周期扫描
           都会让 LVGL 反复合成整屏、C3 单核发烫。只有按键/显式刷新才唤醒。 */
        btn_ev_t e;
        if (xQueueReceive(s_btn_q, &e, pdMS_TO_TICKS(500)) == pdTRUE) {
            if (e.ev == BSP_BTN_CLICK) {
                int act = (e.btn==BSP_BTN_OK)?ACT_OK:((e.btn==BSP_BTN_UP)?ACT_PREV:ACT_NEXT);
                handle_act(act);
            }
        }
        if (need_refresh) {
            if (bsp_lvgl_lock(100)) {
                need_refresh = false;
                refresh_ui();
                bsp_lvgl_unlock();
            }
        }
    }
}

void spm_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    if (!s_btn_q) return;
    btn_ev_t e = { btn, ev };
    xQueueSend(s_btn_q, &e, 0);
}

void spm_app_start(void) {
    s_btn_q = xQueueCreate(16, sizeof(btn_ev_t));
    memset(&st, 0, sizeof(st));
    spm_init(&st, 0x5A11); /* 固定种子，开机首夜事件可复现 */
    spm_draw_events(&st);
    if (bsp_lvgl_lock(1000)) {
        build_ui();
        refresh_ui();   /* 首帧必须同锁内刷出，不能只靠 task 调度 */
        bsp_lvgl_unlock();
    } else {
        ESP_LOGE(TAG, "LVGL lock timeout at boot");
    }
    bsp_button_init(spm_on_key, NULL);
    xTaskCreate(game_task, "spm", 8192, NULL, 5, NULL);
    ESP_LOGI(TAG, "《十八平米》已启动 night=%u money=%d", st.night, st.money);
}
