# -*- coding: utf-8 -*-
"""用户上机反馈补丁（可复现、每处断言唯一）：
  1) 进赛事先弹「赛事开始」准备页，按 OK 才开钓（之前直接抛竿，无提示）
  2) 赛事进行中顶栏中间显示倒计时 mm:ss（之前只算不画，主画面看不到）

基线：已打过 patch_fishing_tourney.py 的 fishing.c（TOURNAY_PATCH v1 已存在）。
运行： python tools/patch_fishing_tourney_feedback.py
"""
import os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "main", "fishing.c")
LAYOUT = os.path.join(ROOT, "tools", "check_ui_layout.py")
MARK = "/* === TOURNEY_FEEDBACK_PATCH v1 === */"

with open(SRC, "r", encoding="utf-8") as f:
    s = f.read()

if MARK in s:
    print("[SKIP] 反馈补丁已应用过，未重复修改。")
    sys.exit(0)

edits = []


def add(label, old, new, expect=1):
    edits.append((label, old, new, expect))


# ---------- 1) 赛事准备中标志 ----------
add("1 赛事准备标志",
'''static tourney_t s_tn = { false, 0, 0, 0, 0, 0 };
#define TOURNEY_DURATION_MS 90000    /* 90 秒（用户 2026-12-09 定：3 分钟太长） */''',
'''static tourney_t s_tn = { false, 0, 0, 0, 0, 0 };
#define TOURNEY_DURATION_MS 90000    /* 90 秒（用户 2026-12-09 定：3 分钟太长） */
/* === TOURNEY_FEEDBACK_PATCH v1 === 赛事准备页标志：
 * true = 玩家在菜单选了「赛事」但还没按 OK 开钓，此时显示准备页。
 * 单独放，不改 tourney_t 结构（避免动 NVS/存档相关的初始化）。 */
static bool s_tn_starting = false;''')

# ---------- 2) 准备页对象声明 ----------
add("2 准备页对象声明",
'''static lv_obj_t *g_award_stats = NULL;

/* 菜单：5 项玩法设置''',
'''static lv_obj_t *g_award_stats = NULL;

/* 赛事准备页（进入赛事先弹，按 OK 才开钓） */
static lv_obj_t *g_tn_start = NULL;

/* 菜单：5 项玩法设置''')

# ---------- 3) 准备页面板创建（在证书面板之后、菜单之前） ----------
add("3 准备页面板创建",
'''    use_cjk12(g_award_stats);

    /* ---------- 菜单：概念图''',
'''    use_cjk12(g_award_stats);

    /* ---------- 赛事准备页：进赛事先弹，明确提示"比赛开始" ----------
     * 深蓝底金字，与证书页同风格；奖杯复用 award_trophy 同一张贴图（1:1）。
     * 面板起点 (0,HUD_H=22)，pad_all=0，子元素坐标即面板内坐标。 */
    g_tn_start = lv_obj_create(scr);
    lv_obj_set_size(g_tn_start, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_tn_start, 0, HUD_H);
    lv_obj_set_style_bg_color(g_tn_start, lv_color_make(8, 24, 48), 0);
    lv_obj_set_style_bg_opa(g_tn_start, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_tn_start, 0, 0);
    lv_obj_set_style_pad_all(g_tn_start, 0, 0);
    lv_obj_clear_flag(g_tn_start, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_tn_start, LV_OBJ_FLAG_HIDDEN);
    make_box(g_tn_start, 12, 10, 216, 2, lv_color_make(238, 190, 96));
    make_box(g_tn_start, 12, 262, 216, 2, lv_color_make(238, 190, 96));
    make_box(g_tn_start, 12, 10, 2, 254, lv_color_make(238, 190, 96));
    make_box(g_tn_start, 226, 10, 2, 254, lv_color_make(238, 190, 96));
    {
        lv_obj_t *t = make_label(g_tn_start, "赛事开始", 56, 26, lv_color_make(255, 224, 140));
        use_cjk(t);
    }
    make_box(g_tn_start, 30, 52, 180, 1, lv_color_make(238, 190, 96));
    {
        /* 奖杯：屏幕中心(120,104) → 面板内 (98, 60)，44x48 */
        lv_obj_t *cup = lv_img_create(g_tn_start);
        lv_img_set_src(cup, &award_trophy);
        lv_obj_set_pos(cup, 98, 60);
    }
    {
        lv_obj_t *t = make_label(g_tn_start, "限时 90 秒", 62, 126, lv_color_make(108, 190, 174));
        use_cjk(t);
    }
    {
        lv_obj_t *t = make_label(g_tn_start, "按得分晋级", 66, 156, lv_color_make(232, 240, 248));
        use_cjk(t);
    }

    /* ---------- 菜单：概念图''')

# ---------- 4) show_only 加准备页(9) ----------
add("4a show_only 隐藏准备页",
'''    lv_obj_add_flag(g_award,     LV_OBJ_FLAG_HIDDEN);
    if (which == 0) lv_obj_clear_flag(g_scene,     LV_OBJ_FLAG_HIDDEN);''',
'''    lv_obj_add_flag(g_award,     LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tn_start,  LV_OBJ_FLAG_HIDDEN);
    if (which == 0) lv_obj_clear_flag(g_scene,     LV_OBJ_FLAG_HIDDEN);''')

add("4b show_only 显示准备页",
'''    if (which == 8) lv_obj_clear_flag(g_award,      LV_OBJ_FLAG_HIDDEN);

    const char *hint = NULL;''',
'''    if (which == 8) lv_obj_clear_flag(g_award,      LV_OBJ_FLAG_HIDDEN);
    if (which == 9) lv_obj_clear_flag(g_tn_start,   LV_OBJ_FLAG_HIDDEN);

    const char *hint = NULL;''')

add("4c show_only 准备页提示",
'''        case 8: hint = "OK 继续 · 长按返回"; break;
        default: break;''',
'''        case 8: hint = "OK 继续 · 长按返回"; break;
        case 9: hint = "OK 开钓 · 长按返回菜单"; break;
        default: break;''')

# ---------- 5) refresh_ui：准备页优先 + 倒计时画到顶栏中间 ----------
add("5 refresh_ui 准备页与倒计时",
'''static void refresh_ui(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    hud_batt_refresh();                    /* 顶栏电量：所有页面都刷新 */
    if (s_tn.on && s_tn.remain_ms <= 0) {  /* 赛事时间到：证书页优先 */
        show_only(8); refresh_award();
        return;
    }
    switch (st.state) {''',
'''static void refresh_ui(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    hud_batt_refresh();                    /* 顶栏电量：所有页面都刷新 */
    if (s_tn_starting) {                   /* 赛事准备页：先弹提示，等玩家按 OK 开钓 */
        show_only(9);
        return;
    }
    if (s_tn.on && s_tn.remain_ms <= 0) {  /* 赛事时间到：证书页优先 */
        show_only(8); refresh_award();
        return;
    }
    switch (st.state) {''')

# 倒计时覆盖：放在 switch 之后（各 refresh 写完"得分/最高"后覆盖中间项）
add("5b 倒计时覆盖顶栏中间",
'''        default:                               show_only(0); refresh_scene(&st);       break;
    }
}

/* ===================== 按键处理 ===================== */''',
'''        default:                               show_only(0); refresh_scene(&st);       break;
    }
    /* 赛事进行中：顶栏中间项改为倒计时 mm:ss（原来是"最高 xxx"）。
     * 只在秒数变化时 set_text（缓存比对），不每帧重绘，符合防卡顿铁律。 */
    if (s_tn.on && s_tn.remain_ms > 0) {
        int sec = (s_tn.remain_ms + 999) / 1000;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sec / 60, sec % 60);
        set_text_cached(g_lbl_high, tbuf);
    }
}

/* ===================== 按键处理 ===================== */''')

# ---------- 6) handle_btn：准备页拦截（OK 开钓） ----------
add("6 handle_btn 准备页拦截",
'''    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK && fishing_hold_take_stale_click()) {
        return;
    }

    /* ---- 赛事证书页：''',
'''    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK && fishing_hold_take_stale_click()) {
        return;
    }

    /* ---- 赛事准备页：OK 开钓（复位计分+倒计时+抛竿），其余键吞掉 ---- */
    if (s_tn_starting) {
        if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK) {
            s_tn_starting = false;
            s_tn.on = true; s_tn.remain_ms = TOURNEY_DURATION_MS;
            s_tn.score = 0; s_tn.catches = 0; s_tn.species_bits = 0;
            s_award_shown = -1;
            fishing_exit_menu();
            fishing_cast();
            fishing_audio_play(SFX_CLICK);
        }
        return;
    }

    /* ---- 赛事证书页：''')

# ---------- 7) 菜单第6项 OK：改为弹准备页 ----------
add("7 菜单赛事项改弹准备页",
'''            } else if (g_menu_idx == 6) {
                /* 赛事：开工！复位本场计分、倒计时，然后照常抛竿进钓鱼流程。 */
                s_tn.on = true; s_tn.remain_ms = TOURNEY_DURATION_MS;
                s_tn.score = 0; s_tn.catches = 0; s_tn.species_bits = 0;
                s_award_shown = -1;
                fishing_exit_menu();
                fishing_cast();
            } else if (g_menu_idx == 5) {''',
'''            } else if (g_menu_idx == 6) {
                /* 赛事：先弹准备页提示"赛事开始"，玩家按 OK 才复位计分并开钓。 */
                s_tn_starting = true;
                fishing_audio_play(SFX_CLICK);
            } else if (g_menu_idx == 5) {''')

# ---------- 8) handle_long_press：准备页长按回菜单 ----------
add("8 长按准备页回菜单",
'''static void handle_long_press(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    switch (st.state) {''',
'''static void handle_long_press(void) {
    /* 赛事准备页长按 = 取消赛事回菜单（底层还在 STATE_MENU，不要 exit_menu） */
    if (s_tn_starting) {
        s_tn_starting = false;
        fishing_audio_play(SFX_CLICK);
        return;
    }
    fishing_status_t st;
    fishing_get_status(&st);
    switch (st.state) {''')

# ===== 应用 =====
for label, old, new, expect in edits:
    cnt = s.count(old)
    if cnt != expect:
        print("[FAIL] %s: 期望 %d 处，实际 %d 处，中止（不静默改错）" % (label, expect, cnt))
        sys.exit(1)
    s = s.replace(old, new, 1)
    print("[OK] %s" % label)

with open(SRC, "w", encoding="utf-8", newline="\n") as f:
    f.write(s)
print("[DONE] fishing.c 已打反馈补丁，共 %d 处" % len(edits))

# ---------- 9) 布局检查器：加准备页为互斥面板(9) ----------
with open(LAYOUT, "r", encoding="utf-8") as f:
    lay = f.read()
old_panels = '"g_award": 8}   # 赛事晋级证书：show_only(8)，与其余面板运行期互斥'
new_panels = '"g_award": 8, "g_tn_start": 9}   # 赛事证书(8)/准备页(9)：show_only 与其余面板运行期互斥'
if old_panels in lay:
    lay = lay.replace(old_panels, new_panels, 1)
    with open(LAYOUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(lay)
    print("[OK] 布局检查器加 g_tn_start:9")
elif "g_tn_start" in lay:
    print("[SKIP] 布局检查器已含 g_tn_start")
else:
    print("[FAIL] 布局检查器 PANELS 锚点找不到，请人工检查")
    sys.exit(1)
