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
#define UI_REFRESH_MS 120

enum { SC_DAY=0, SC_HOME, SC_NIGHT, SC_MORNING, SC_ENDING };
enum { ACT_OK=0, ACT_PREV, ACT_NEXT };

typedef struct { bsp_btn_t btn; bsp_btn_ev_t ev; } btn_ev_t;

static QueueHandle_t s_btn_q;
static spm_state_t st;
static int screen = SC_DAY;
static int cursor = 0;
static spm_result_t last_result;
static uint32_t last_ui_ms = 0;
static bool need_refresh = true;
static uint32_t anim_tick = 0;

/* UI 对象 */
static lv_obj_t *bg_img, *cat_img;
static lv_obj_t *l_top, *l_rent, *l_scene, *l_opts, *l_hint, *l_toast;

/* 快照（上次真正写入的字符串）+ 本次要显示的内容（tmp） */
#define BUF 200
static char last_top[BUF], last_rent[BUF], last_scene[BUF], last_opts[BUF], last_hint[BUF], last_toast[BUF];
static char tmp_top[BUF], tmp_rent[BUF], tmp_scene[BUF], tmp_opts[BUF], tmp_hint[BUF], tmp_toast[BUF];
static const void *s_cat_src = NULL;
static int  s_cat_y = -1;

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

/* 夜里所有事件处理完 -> 过夜结算 -> 早晨 */
static void settle_to_morning(void) {
    memset(&last_result, 0, sizeof(last_result));
    spm_finish_night(&st, &last_result);   /* 内部已 draw 下一夜的 events、queue_at=0 */
    screen = SC_MORNING; cursor = 0; need_refresh = true;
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
        if (!ev) { settle_to_morning(); break; }
        if (!spm_can_choice(&st, cursor)) { set_toast("钱不够，这件事做不了，换一个"); return; }
        if (!spm_choose(&st, cursor, &last_result)) { set_toast("现在做不了这件事"); return; }
        st.queue_at++;
        if (st.queue_at >= st.queue_n) settle_to_morning();  /* 关键：过夜结算 */
        else { cursor = 0; need_refresh = true; }
        break;
    }

    case SC_MORNING:
        screen = SC_DAY; cursor = 0; need_refresh = true; break;
    }
}

static void move_cursor(int dir) {
    int n = 3;
    if (screen == SC_HOME) n = 2;
    else if (screen == SC_NIGHT) { const spm_event_t *ev = spm_current_event(&st); n = ev ? 3 : 1; }
    else if (screen == SC_MORNING || screen == SC_ENDING) n = 1;
    cursor = (cursor + dir + n) % n;
    need_refresh = true;
}

static void handle_act(int act) {
    if (act == ACT_OK) do_ok();
    else if (act == ACT_PREV) move_cursor(-1);
    else if (act == ACT_NEXT) move_cursor(1);
}

/* ---------- 文案构建（写入 tmp_*） ---------- */
static void build_text(void) {
    snprintf(tmp_top, BUF, "第 %u 夜   ¥%d   心力 %d", st.night, st.money, st.energy);
    int left = spm_rent_nights_left(&st);
    if (st.money >= SPM_RENT_AMOUNT)
        snprintf(tmp_rent, BUF, "交租还有 %d 夜 · 钱够了", left);
    else
        snprintf(tmp_rent, BUF, "交租还有 %d 夜 · 还差 ¥%d", left, SPM_RENT_AMOUNT - st.money);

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
        snprintf(tmp_hint, BUF, "◁ 选  ○ 确认  ▷ 选");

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

    } else if (screen == SC_MORNING) {
        snprintf(tmp_scene, BUF, "醒来 · 第 %u 夜", st.night);
        if (last_result.result_kind==2)      snprintf(tmp_opts,BUF,"房租交上了，屋子添了件东西。");
        else if (last_result.result_kind==3) snprintf(tmp_opts,BUF,"房租欠着，房东来过一趟。");
        else if (last_result.result_kind==1) snprintf(tmp_opts,BUF,"昨晚的事，回来了。");
        else                                 snprintf(tmp_opts,BUF,"日子照旧，猫还醒着。");
        snprintf(tmp_hint, BUF, "○ 过今天");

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
    set_text_if(l_rent, last_rent, tmp_rent);
    set_text_if(l_scene,last_scene,tmp_scene);
    set_text_if(l_opts, last_opts, tmp_opts);
    set_text_if(l_hint, last_hint, tmp_hint);
    set_text_if(l_toast,last_toast,tmp_toast);
    /* toast 是一次性的：显示后清空 tmp，下次无新 toast 时不再显示 */
    tmp_toast[0] = 0;

    /* 猫睁眼/闭眼切 src；呼吸只改 y。猫走了结局切到空窗（用背景露白，隐藏猫） */
    const void *want_src;
    bool cat_gone = (screen==SC_ENDING && st.ending==SPM_END_CAT_LEFT);
    if (cat_gone) want_src = 0;                       /* NULL -> 不绘制 */
    else if (st.cat_well<=1 || (anim_tick%9)==0) want_src = &spm_cat_blink_dsc;
    else want_src = &spm_cat_open_dsc;
    if (want_src != s_cat_src) {
        lv_img_set_src(cat_img, want_src ? want_src : &spm_cat_open_dsc);
        lv_obj_add_flag(cat_img, LV_OBJ_FLAG_HIDDEN);
        if (!cat_gone) lv_obj_clear_flag(cat_img, LV_OBJ_FLAG_HIDDEN);
        s_cat_src = want_src;
    }
    int y = 40 + ((anim_tick % 6 < 4) ? 0 : 1);
    if (y != s_cat_y) { lv_obj_set_y(cat_img, y); s_cat_y = y; }
}

static void build_ui(void) {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);

    bg_img = lv_img_create(scr);
    lv_img_set_src(bg_img, &spm_bg_dsc);
    lv_obj_set_pos(bg_img, 0, 0);
    lv_obj_set_style_pad_all(bg_img, 0, 0);
    lv_obj_move_to_index(bg_img, 0);

    cat_img = lv_img_create(scr);
    lv_img_set_src(cat_img, &spm_cat_open_dsc);
    lv_obj_set_pos(cat_img, 57, 40);
    lv_obj_set_style_pad_all(cat_img, 0, 0);
    s_cat_src = &spm_cat_open_dsc; s_cat_y = 40;

    l_top  = mk_label(scr, 8, 4, 224);
    l_rent = mk_label(scr, 8, 24, 224);

    lv_obj_t *panel = lv_obj_create(scr);
    lv_obj_set_pos(panel, 6, 150);
    lv_obj_set_size(panel, 228, 148);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x121722), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x605646), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, 8, 0);

    l_scene = mk_label(panel, 8, 4, 212);
    l_opts  = mk_label(panel, 8, 66, 212);
    l_hint  = mk_label(scr, 8, 302, 224);
    l_toast = mk_label(scr, 8, 276, 224);
    lv_obj_set_style_text_color(l_toast, lv_color_hex(0xE8B260), 0);

    /* 资源诊断：确认对象创建成功、贴图/字库数据真的落地（黑屏定位用） */
    ESP_LOGI(TAG, "ui obj scr=%p kids=%d bg=%p cat=%p top=%p panel=%p scene=%p opts=%p hint=%p toast=%p",
             (void*)scr, lv_obj_get_child_cnt(scr), (void*)bg_img, (void*)cat_img,
             (void*)l_top, (void*)panel, (void*)l_scene, (void*)l_opts, (void*)l_hint, (void*)l_toast);
    ESP_LOGI(TAG, "res bg_head=%02X%02X%02X%02X magic=%08lx cf=%d %dx%d stride=%d font_lh=%d glyphfn=%p",
             ((const uint8_t*)spm_bg_dsc.data)[0], ((const uint8_t*)spm_bg_dsc.data)[1],
             ((const uint8_t*)spm_bg_dsc.data)[2], ((const uint8_t*)spm_bg_dsc.data)[3],
             (unsigned long)spm_bg_dsc.header.magic, (int)spm_bg_dsc.header.cf,
             spm_bg_dsc.header.w, spm_bg_dsc.header.h, spm_bg_dsc.header.stride,
             spm_cjk_16.line_height, (const void*)spm_cjk_16.get_glyph_dsc);

    /* ===== 临时视觉诊断层（定位黑屏后删）=====
       红/绿纯色块验证 LVGL 描画通路；ASCII 文字验证默认字体通路。
       若这些能显示而背景图/猫/中文不显示 → 问题在图片/中文字体渲染。 */
    {
        lv_obj_t *d = lv_obj_create(scr);
        lv_obj_set_size(d, 50, 50); lv_obj_set_pos(d, 2, 2);
        lv_obj_set_style_pad_all(d, 0, 0);
        lv_obj_set_style_border_width(d, 0, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(0xFF2020), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        d = lv_obj_create(scr);
        lv_obj_set_size(d, 50, 50); lv_obj_set_pos(d, 188, 2);
        lv_obj_set_style_pad_all(d, 0, 0);
        lv_obj_set_style_border_width(d, 0, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(0x20FF20), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_t *t = lv_label_create(scr);
        lv_obj_set_pos(t, 2, 58);
        lv_obj_set_style_text_color(t, lv_color_hex(0xFFFFFF), 0);
        lv_label_set_text(t, "ABC 123");
    }
    need_refresh = true;
}

/* ---------- 主循环与按键 ---------- */
static void game_task(void *arg) {
    (void)arg;
    for (;;) {
        btn_ev_t e;
        if (xQueueReceive(s_btn_q, &e, 0) == pdTRUE && e.ev == BSP_BTN_CLICK) {
            int act = (e.btn==BSP_BTN_OK)?ACT_OK:((e.btn==BSP_BTN_UP)?ACT_PREV:ACT_NEXT);
            handle_act(act);
        }
        anim_tick++;
        uint32_t now = now_ms();
        if (need_refresh || now - last_ui_ms >= UI_REFRESH_MS) {
            if (bsp_lvgl_lock(100)) {
                last_ui_ms = now; need_refresh = false;
                refresh_ui();
                bsp_lvgl_unlock();
            }
        }
        /* 心跳：确认任务在跑、刷新没断（每 ~3s 一条，稳住后删） */
        if ((anim_tick % 100) == 0)
            ESP_LOGI(TAG, "heartbeat tick=%u screen=%d need=%d", anim_tick, screen, (int)need_refresh);
        vTaskDelay(pdMS_TO_TICKS(30));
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
