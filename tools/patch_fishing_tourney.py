# -*- coding: utf-8 -*-
"""在 fishing-app 基线上增量叠加「赛事」外壳（可复现、每处断言唯一）。

铁律：
  - 只加外壳：赛事开关 + 倒计时 + 积分累加 + 证书页；收线四拍/鱼种/鱼竿/钓场/存档一行不动。
  - 注释掉的原文保留语义，便于 review。
  - 每处 replace 前断言 old 在文件里恰好出现 n 次，否则中止（不静默改错）。
  - 重复运行安全：已打过补丁会检测到标记并跳过。

运行： python tools/patch_fishing_tourney.py
"""
import os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "main", "fishing.c")
MARK = "/* === TOURNAY_PATCH v1 === */"

with open(SRC, "r", encoding="utf-8") as f:
    s = f.read()

if MARK in s:
    print("[SKIP] 补丁已应用过，未重复修改。")
    sys.exit(0)

edits = []  # (label, old, new, expect_count)


def add(label, old, new, expect=1):
    edits.append((label, old, new, expect))


# ---------- 1) 全局变量：赛事状态 + 证书页对象 ----------
add("1a 赛事状态变量",
'''/* 上鱼结算 */
static lv_obj_t *g_result      = NULL;''',
'''/* === TOURNAY_PATCH v1 === 赛事外壳（UI 层，不动 fishing_logic 的玩法/存档）
 * 赛事 = 限时计分模式：进赛事后现有钓鱼流程完全不变，每次上鱼把分累加到
 * s_tn.score，倒计时到 0 弹证书页。段位/积分存独立 NVS key，不碰存档 blob。 */
typedef struct {
    bool   on;            /* 赛事进行中 */
    int    remain_ms;     /* 剩余毫秒 */
    int    score;         /* 本场累计得分 */
    int    catches;       /* 本场上鱼数 */
    int    species_bits;  /* 本场鱼种位图（bit i = 鱼 i），27 种放得下 */
    int    end_ms;        /* 结束时间戳（用于证书页用时） */
} tourney_t;
static tourney_t s_tn = { false, 0, 0, 0, 0, 0 };
#define TOURNEY_DURATION_MS 180000   /* 3 分钟（待用户最终拍板，改这里即可） */

/* 上鱼结算 */
static lv_obj_t *g_result      = NULL;''')

add("1b 证书页对象",
'''static lv_obj_t *g_res_info    = NULL;
''',
'''static lv_obj_t *g_res_info    = NULL;

/* 赛事证书页 */
static lv_obj_t *g_award       = NULL;
static lv_obj_t *g_award_cup   = NULL;
static lv_obj_t *g_award_title = NULL;
static lv_obj_t *g_award_rank  = NULL;
static lv_obj_t *g_award_sub   = NULL;
static lv_obj_t *g_award_pts   = NULL;
static lv_obj_t *g_award_stats = NULL;
''')

# ---------- 2) NVS：段位/最高分读写 ----------
add("2 NVS赛事读写",
'''/* 声音开关的读写。''',
'''/* 赛事段位/最高分符号。必须在 nvs_load_tourney() 之前定义（C 先定义后使用）。 */
#define TN_RANK_COUNT 4
static const char *const TN_RANKS[TN_RANK_COUNT] = { "见习钓手", "正式钓手", "资深钓手", "钓鱼大师" };
static int s_tn_rank = 0;            /* 当前段位索引，NVS 持久化 */
static int s_tn_best = 0;            /* 赛事最高分，NVS 持久化 */
#define NVS_KEY_TN_RANK "tn_rank"
#define NVS_KEY_TN_BEST "tn_best"

/* 赛事段位/最高分的读写。独立 key，刻意和游戏进度 blob 分开：
 * 加赛事不用动 fishing_save_serialize 的结构，老存档照旧能读。 */
static void nvs_load_tourney(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    uint8_t v = 0;
    if (nvs_get_u8(h, NVS_KEY_TN_RANK, &v) == ESP_OK && v < TN_RANK_COUNT) s_tn_rank = v;
    uint32_t best = 0;
    if (nvs_get_u32(h, NVS_KEY_TN_BEST, &best) == ESP_OK) s_tn_best = (int)best;
    nvs_close(h);
}

static void nvs_save_tourney(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NVS_KEY_TN_RANK, (uint8_t)s_tn_rank);
    nvs_set_u32(h, NVS_KEY_TN_BEST, (uint32_t)s_tn_best);
    nvs_commit(h);
    nvs_close(h);
}

/* 声音开关的读写。''')

# ---------- 3) build_ui：奖杯贴图 + 证书面板（插在结算面板之后、菜单之前） ----------
add("3 证书面板构建",
'''    lv_label_set_long_mode(g_res_info, LV_LABEL_LONG_WRAP);

    /* ---------- 菜单：概念图 screen_menu_after() 五条规范复刻 ----------''',
'''    lv_label_set_long_mode(g_res_info, LV_LABEL_LONG_WRAP);

    /* ---------- 赛事晋级证书（B 方案，坐标与电脑试玩同源） ---------- */
    g_award = lv_obj_create(scr);
    lv_obj_set_size(g_award, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_award, 0, HUD_H);
    lv_obj_set_style_bg_color(g_award, lv_color_make(8, 24, 48), 0);
    lv_obj_set_style_bg_opa(g_award, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_award, 0, 0);
    lv_obj_set_style_pad_all(g_award, 0, 0);
    lv_obj_clear_flag(g_award, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_award, LV_OBJ_FLAG_HIDDEN);
    /* 双线金框：外框屏幕(12,32)-(228,286)，面板内减 HUD_H=22。
     * 用 make_box 画 1px 线（不透明，不产生 alpha 混合），不用带边框的 panel 叠加。 */

    make_box(g_award, 12, 10, 216, 2, lv_color_make(238, 190, 96));
    make_box(g_award, 12, 262, 216, 2, lv_color_make(238, 190, 96));
    make_box(g_award, 12, 10, 2, 254, lv_color_make(238, 190, 96));
    make_box(g_award, 226, 10, 2, 254, lv_color_make(238, 190, 96));
    make_box(g_award, 17, 15, 206, 1, lv_color_make(60, 90, 120));
    make_box(g_award, 17, 259, 206, 1, lv_color_make(60, 90, 120));
    make_box(g_award, 17, 15, 1, 244, lv_color_make(60, 90, 120));
    make_box(g_award, 222, 15, 1, 244, lv_color_make(60, 90, 120));
    g_award_title = make_label(g_award, "晋 级 证 书", 60, 22, lv_color_make(255, 224, 140));
    use_cjk(g_award_title);
    make_box(g_award, 30, 44, 180, 1, lv_color_make(238, 190, 96));
    /* 奖杯：屏幕中心(120,104)，贴图 44x48 → 面板内左上 (98, 82) */
    g_award_cup = lv_img_create(g_award);
    lv_image_set_src(g_award_cup, &award_trophy);
    lv_obj_set_pos(g_award_cup, 98, 82);
    g_award_rank = make_label(g_award, "正式钓手", 74, 128, lv_color_make(255, 224, 140));
    use_cjk(g_award_rank);
    g_award_sub = make_label(g_award, "从 见习钓手 晋级", 56, 156, lv_color_make(108, 190, 174));
    use_cjk12(g_award_sub);
    g_award_pts = make_label(g_award, "+0", 66, 172, lv_color_make(255, 224, 140));
    g_award_stats = make_label(g_award, "鱼种 0 · 用时 0:00 · 评级 A", 34, 232, lv_color_make(147, 167, 189));
    use_cjk12(g_award_stats);

    /* ---------- 菜单：概念图 screen_menu_after() 五条规范复刻 ----------''')

# ---------- 4) 菜单 6→7 行：卡片与 key/value 数组 ----------
add("4a 菜单数组扩容",
'''static lv_obj_t *g_menu_rows[6];         /* 右侧 value label（真实游戏状态） */
static lv_obj_t *g_menu_keys[6];         /* 左侧 key label（固定文案） */
static lv_obj_t *g_menu_selbar = NULL;   /* 选中行左侧 3px 红竖条 */
static lv_obj_t *g_menu_cards[6];        /* 6 行卡片：选中态=切换自身底色，不用覆盖色块盖字 */''',
'''static lv_obj_t *g_menu_rows[7];         /* 右侧 value label（真实游戏状态） */
static lv_obj_t *g_menu_keys[7];         /* 左侧 key label（固定文案） */
static lv_obj_t *g_menu_selbar = NULL;   /* 选中行左侧 3px 红竖条 */
static lv_obj_t *g_menu_cards[7];        /* 7 行卡片：选中态=切换自身底色，不用覆盖色块盖字 */''')

add("4b 菜单卡片构建 6→7 行",
'''    g_menu_cards[0] = make_panel(g_menu, 10, 46, 220, 34, lv_color_make(16, 32, 54));
    g_menu_cards[1] = make_panel(g_menu, 10, 84, 220, 34, lv_color_make(16, 32, 54));
    g_menu_cards[2] = make_panel(g_menu, 10, 122, 220, 34, lv_color_make(16, 32, 54));
    g_menu_cards[3] = make_panel(g_menu, 10, 160, 220, 34, lv_color_make(16, 32, 54));
    g_menu_cards[4] = make_panel(g_menu, 10, 198, 220, 34, lv_color_make(16, 32, 54));
    g_menu_cards[5] = make_panel(g_menu, 10, 236, 220, 34, lv_color_make(16, 32, 54));
    for (int i = 0; i < 6; ++i) {
        make_box(g_menu_cards[i], 1, 33, 218, 1, lv_color_make(27, 46, 66));  /* 下暗边 */
        make_box(g_menu_cards[i], 219, 1, 1, 32, lv_color_make(27, 46, 66));  /* 右暗边 */
    }''',
'''    /* 7 行压紧：面板内 y = 44 + i*33，行高31；末行底 44+6*33+31=273 < 面板高274。 */
    g_menu_cards[0] = make_panel(g_menu, 10, 44, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[1] = make_panel(g_menu, 10, 77, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[2] = make_panel(g_menu, 10, 110, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[3] = make_panel(g_menu, 10, 143, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[4] = make_panel(g_menu, 10, 176, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[5] = make_panel(g_menu, 10, 209, 220, 31, lv_color_make(16, 32, 54));
    g_menu_cards[6] = make_panel(g_menu, 10, 242, 220, 31, lv_color_make(16, 32, 54));
    for (int i = 0; i < 7; ++i) {
        make_box(g_menu_cards[i], 1, 30, 218, 1, lv_color_make(27, 46, 66));  /* 下暗边 */
        make_box(g_menu_cards[i], 219, 1, 1, 29, lv_color_make(27, 46, 66));  /* 右暗边 */
    }''')

add("4c 选中竖条起点",
'''    g_menu_selbar = make_box(g_menu, 10, 46, 3, 34, lv_color_make(198, 76, 104));''',
'''    g_menu_selbar = make_box(g_menu, 10, 44, 3, 31, lv_color_make(198, 76, 104));''')

add("4d 菜单 key 行 6→7",
'''    lv_obj_t *menu_key5 = make_label(g_menu_cards[5], "声音", 10, 9, lv_color_make(206, 220, 234));
    g_menu_keys[0] = menu_key0; g_menu_keys[1] = menu_key1;
    g_menu_keys[2] = menu_key2; g_menu_keys[3] = menu_key3;
    g_menu_keys[4] = menu_key4; g_menu_keys[5] = menu_key5;
    for (int i = 0; i < 6; ++i) use_cjk12(g_menu_keys[i]);''',
'''    lv_obj_t *menu_key5 = make_label(g_menu_cards[5], "声音", 10, 8, lv_color_make(206, 220, 234));
    lv_obj_t *menu_key6 = make_label(g_menu_cards[6], "赛事", 10, 8, lv_color_make(238, 190, 96));
    g_menu_keys[0] = menu_key0; g_menu_keys[1] = menu_key1;
    g_menu_keys[2] = menu_key2; g_menu_keys[3] = menu_key3;
    g_menu_keys[4] = menu_key4; g_menu_keys[5] = menu_key5; g_menu_keys[6] = menu_key6;
    for (int i = 0; i < 7; ++i) use_cjk12(g_menu_keys[i]);''')

add("4e 菜单 value 行 6→7",
'''    lv_obj_t *menu_row5 = make_label(g_menu_cards[5], "", 72, 10, lv_color_make(140, 164, 190));
    g_menu_rows[0] = menu_row0; g_menu_rows[1] = menu_row1;
    g_menu_rows[2] = menu_row2; g_menu_rows[3] = menu_row3;
    g_menu_rows[4] = menu_row4; g_menu_rows[5] = menu_row5;
    for (int i = 0; i < 6; ++i) use_cjk12(g_menu_rows[i]);''',
'''    lv_obj_t *menu_row5 = make_label(g_menu_cards[5], "", 72, 9, lv_color_make(140, 164, 190));
    lv_obj_t *menu_row6 = make_label(g_menu_cards[6], "", 72, 9, lv_color_make(140, 164, 190));
    g_menu_rows[0] = menu_row0; g_menu_rows[1] = menu_row1;
    g_menu_rows[2] = menu_row2; g_menu_rows[3] = menu_row3;
    g_menu_rows[4] = menu_row4; g_menu_rows[5] = menu_row5; g_menu_rows[6] = menu_row6;
    for (int i = 0; i < 7; ++i) use_cjk12(g_menu_rows[i]);''')

# ---------- 5) show_only：加证书页 which=8 ----------
add("5a show_only 隐藏",
'''    lv_obj_add_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
    if (which == 0) lv_obj_clear_flag(g_scene,     LV_OBJ_FLAG_HIDDEN);''',
'''    lv_obj_add_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_award,     LV_OBJ_FLAG_HIDDEN);
    if (which == 0) lv_obj_clear_flag(g_scene,     LV_OBJ_FLAG_HIDDEN);''')

add("5b show_only 显示",
'''    if (which == 7) lv_obj_clear_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
''',
'''    if (which == 7) lv_obj_clear_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
    if (which == 8) lv_obj_clear_flag(g_award,      LV_OBJ_FLAG_HIDDEN);
''')

add("5c show_only 提示",
'''        case 7: hint = "上下翻·OK详情·长按返回"; break;
        default: break;''',
'''        case 7: hint = "上下翻·OK详情·长按返回"; break;
        case 8: hint = "OK 继续 · 长按返回"; break;
        default: break;''')

# ---------- 6) refresh_ui：证书页分支 ----------
add("6 refresh_ui 证书页分支",
'''static void refresh_ui(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    hud_batt_refresh();                    /* 顶栏电量：所有页面都刷新 */
    switch (st.state) {''',
'''static void refresh_ui(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    hud_batt_refresh();                    /* 顶栏电量：所有页面都刷新 */
    if (s_tn.on && s_tn.remain_ms <= 0) {  /* 赛事时间到：证书页优先 */
        show_only(8); refresh_award();
        return;
    }
    switch (st.state) {''')

# ---------- 7) refresh_award 函数（插在 refresh_result 之前） ----------
add("7 refresh_award 函数",
'''static void refresh_result(const fishing_status_t *st) {''',
'''/* 赛事证书页刷新：只在进入时算一次，靠值缓存避免周期重绘。
 * 段位口径：本场得分 >= 门槛则晋级一档（最多到大师），否则保级。 */
static int s_award_shown = -1;   /* 上次画的场次序号，-1=未画；同一场不重算重绘 */
static void refresh_award(void) {
    if (s_award_shown == s_tn.end_ms) return;   /* 同一场证书：一次画完不再碰 LVGL */
    s_award_shown = s_tn.end_ms;
    int old_rank = s_tn_rank;
    if (s_tn.score >= 300)      s_tn_rank = 3;      /* 大师 */
    else if (s_tn.score >= 180) s_tn_rank = 2;      /* 资深 */
    else if (s_tn.score >= 80)  s_tn_rank = 1;      /* 正式 */
    if (s_tn_rank > old_rank) nvs_save_tourney();   /* 晋级才写盘 */
    if (s_tn.score > s_tn_best) { s_tn_best = s_tn.score; nvs_save_tourney(); }

    char buf[96];
    /* 段位大字 / 副标 / 积分 / 数据行：直接 set_text（进入证书页只走一次） */
    lv_label_set_text(g_award_rank, TN_RANKS[s_tn_rank]);
    if (s_tn_rank > old_rank) {
        snprintf(buf, sizeof(buf), "从 %s 晋级", TN_RANKS[old_rank]);
    } else {
        snprintf(buf, sizeof(buf), "保级 · %s", TN_RANKS[s_tn_rank]);
    }
    lv_label_set_text(g_award_sub, buf);
    snprintf(buf, sizeof(buf), "+%d", s_tn.score);
    lv_label_set_text(g_award_pts, buf);
    int used = TOURNEY_DURATION_MS / 1000;   /* 赛事打满全程：用时 3:00 */
    int species = 0; for (int i = 0; i < FISH_SPECIES_COUNT; ++i) if (s_tn.species_bits & (1u << i)) species++;
    const char *grade = s_tn.score >= 180 ? "S" : (s_tn.score >= 80 ? "A" : "B");
    snprintf(buf, sizeof(buf), "鱼种 %d · 用时 %d:%02d · 评级 %s",
             species, used / 60, used % 60, grade);
    lv_label_set_text(g_award_stats, buf);
}

static void refresh_result(const fishing_status_t *st) {''')

# ---------- 8) refresh_menu：第7行 value + 选中态 7 行 + sy 33 ----------
add("8a refresh_menu 循环7行+第7项值",
'''    for (int i = 0; i < 6; ++i) {
        const char *txt = "";
        switch (i) {
            case 0: txt = ""; break;   /* 「开始钓鱼」整行是标题，右侧留空 */
            case 1: txt = fishing_rod_name(st->rod); break;
            case 2: txt = fishing_bait_name(st->bait); break;
            case 3: txt = fishing_spot_name(st->spot); break;
            case 4: snprintf(buf, sizeof(buf), "%d/%d", st->codex_total, FISH_SPECIES_COUNT); txt = buf; break;
            case 5: txt = fishing_audio_is_muted() ? "关" : "开"; break;
            default: break;
        }
        set_text_cached(g_menu_rows[i], txt);
    }''',
'''    for (int i = 0; i < 7; ++i) {
        const char *txt = "";
        switch (i) {
            case 0: txt = ""; break;   /* 「开始钓鱼」整行是标题，右侧留空 */
            case 1: txt = fishing_rod_name(st->rod); break;
            case 2: txt = fishing_bait_name(st->bait); break;
            case 3: txt = fishing_spot_name(st->spot); break;
            case 4: snprintf(buf, sizeof(buf), "%d/%d", st->codex_total, FISH_SPECIES_COUNT); txt = buf; break;
            case 5: txt = fishing_audio_is_muted() ? "关" : "开"; break;
            case 6: txt = TN_RANKS[s_tn_rank]; break;   /* 赛事行显示当前段位 */
            default: break;
        }
        set_text_cached(g_menu_rows[i], txt);
    }''')

add("8b 选中态 7行 + sy 33",
'''        if (g_menu_sel_last >= 0 && g_menu_sel_last < 6) {
            lv_obj_set_style_bg_color(g_menu_cards[g_menu_sel_last], lv_color_make(16, 32, 54), 0);
        }
        g_menu_sel_last = g_menu_idx;
        lv_obj_set_style_bg_color(g_menu_cards[g_menu_idx], lv_color_make(24, 46, 74), 0);
        int sy = 46 + g_menu_idx * 38;''',
'''        if (g_menu_sel_last >= 0 && g_menu_sel_last < 7) {
            lv_obj_set_style_bg_color(g_menu_cards[g_menu_sel_last], lv_color_make(16, 32, 54), 0);
        }
        g_menu_sel_last = g_menu_idx;
        lv_obj_set_style_bg_color(g_menu_cards[g_menu_idx], lv_color_make(24, 46, 74), 0);
        int sy = 44 + g_menu_idx * 33;''')

# ---------- 9) 按键：菜单 6→7 + 第7项进赛事 ----------
add("9a 菜单上下环绕 6→7",
'''        if (btn == BSP_BTN_UP)   { if (g_menu_edit) menu_change_value(-1); else g_menu_idx = (g_menu_idx + 5) % 6; }
        else if (btn == BSP_BTN_DOWN) { if (g_menu_edit) menu_change_value(1); else g_menu_idx = (g_menu_idx + 1) % 6; }''',
'''        if (btn == BSP_BTN_UP)   { if (g_menu_edit) menu_change_value(-1); else g_menu_idx = (g_menu_idx + 6) % 7; }
        else if (btn == BSP_BTN_DOWN) { if (g_menu_edit) menu_change_value(1); else g_menu_idx = (g_menu_idx + 1) % 7; }''')

add("9b 赛事项 OK 进入",
'''            } else if (g_menu_idx == 5) {
                /* 声音：只有开/关两态，单击直接切、立刻存''',
'''            } else if (g_menu_idx == 6) {
                /* 赛事：开工！复位本场计分、倒计时，然后照常抛竿进钓鱼流程。 */
                s_tn.on = true; s_tn.remain_ms = TOURNEY_DURATION_MS;
                s_tn.score = 0; s_tn.catches = 0; s_tn.species_bits = 0;
                s_award_shown = -1;
                fishing_exit_menu();
                fishing_cast();
            } else if (g_menu_idx == 5) {
                /* 声音：只有开/关两态，单击直接切、立刻存''')

# ---------- 10) 长按返回：证书页/赛事中退出 ----------
add("10 长按返回",
'''        case STATE_SUBSPOT:
            fishing_back_to_spot_select();
            fishing_audio_play(SFX_CLICK);
            break;
        default:
            break;''',
'''        case STATE_SUBSPOT:
            fishing_back_to_spot_select();
            fishing_audio_play(SFX_CLICK);
            break;
        default:
            /* 赛事证书页：长按退出赛事回待机；赛事进行中长按也退出赛事。 */
            if (s_tn.on) {
                s_tn.on = false; s_tn.remain_ms = 0;
                s_award_shown = -1;
                fishing_audio_play(SFX_CLICK);
            }
            break;''')

# ---------- 11) game_task：倒计时 + 上鱼累加 + 到点音效 ----------
add("11a 倒计时与积分累加",
'''        fishing_event_t evt = fishing_tick(now);
        if (evt == EVT_BITE_START)        fishing_audio_play(SFX_BITE);
        else if (evt == EVT_BITE_TIMEOUT) fishing_audio_play(SFX_MISS);
        else if (evt == EVT_CATCH)        { fishing_audio_play(SFX_CATCH); nvs_save_now(); }
        else if (evt == EVT_ESCAPE)       fishing_audio_play(SFX_MISS);''',
'''        fishing_event_t evt = fishing_tick(now);
        if (evt == EVT_BITE_START)        fishing_audio_play(SFX_BITE);
        else if (evt == EVT_BITE_TIMEOUT) fishing_audio_play(SFX_MISS);
        else if (evt == EVT_CATCH) {
            fishing_audio_play(SFX_CATCH); nvs_save_now();
            if (s_tn.on) {  /* 赛事累计：用逻辑层已算好的 res->score，不改任何计分公式 */
                const catch_result_t *r = fishing_last_catch();
                if (r && r->species >= 0) {
                    s_tn.score += r->score;
                    s_tn.catches++;
                    if (r->species < 32) s_tn.species_bits |= (1u << r->species);
                }
            }
        }
        else if (evt == EVT_ESCAPE)       fishing_audio_play(SFX_MISS);

        /* 赛事倒计时：只在真正钓鱼场景里走，证书页/菜单暂停。 */
        if (s_tn.on && s_tn.remain_ms > 0) {
            s_tn.remain_ms -= (reeling ? LOOP_REELING_MS : LOOP_IDLE_MS);
            if (s_tn.remain_ms <= 0) { s_tn.remain_ms = 0; s_tn.end_ms = now; }
        }''')

# ---------- 12) 证书页 OK 单击拦截（放在吞迟到单击之后、所有状态分支之前） ----------
add("12a 证书页OK拦截",
'''    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK && fishing_hold_take_stale_click()) {
        return;
    }

    /* ---- 收线中：按住 / 松开 ----''',
'''    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK && fishing_hold_take_stale_click()) {
        return;
    }

    /* ---- 赛事证书页：时间到后只认 OK继续 / 长按返回，不把按键漏给底层状态 ----
     * 证书页是 UI 外壳覆盖在底层状态之上；若不拦截，OK 单击会漏给底层的
     * CATCH/IDLE 分支（抛竿/结算返回），画面虽仍是证书页但底层已乱。 */
    if (s_tn.on && s_tn.remain_ms <= 0) {
        if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK) {
            s_tn.on = false; s_award_shown = -1;
            fishing_audio_play(SFX_CLICK);
        }
        return;
    }

    /* ---- 收线中：按住 / 松开 ----''')

# ---------- 13) 启动时加载赛事段位 ----------
add("13 启动加载段位",
'''    fishing_init(now_ms());''',
'''    fishing_init(now_ms());
    nvs_load_tourney();''')

# ---------- 应用全部替换（每处断言出现次数） ----------
print("补丁块数：", len(edits))
for label, old, new, expect in edits:
    cnt = s.count(old)
    if cnt != expect:
        print("[FAIL] %s：期望匹配 %d 次，实际 %d 次。未写回。" % (label, expect, cnt))
        sys.exit(1)
    s = s.replace(old, new, expect)
    print("[OK] %s" % label)

with open(SRC, "w", encoding="utf-8", newline="\n") as f:
    f.write(s)
print("[DONE] 已写入 %s，共 %d 处改动。" % (SRC, len(edits)))
