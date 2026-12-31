/*
 * mosquito.c - Don't Let the Mosquito Reach 100 应用层（英文默认构建 / AI Passport / ESP32-C3 / LVGL v9, 240x320, 三键）
 *
 * 与「灯下拍蚊_水墨试玩版V4.html」同源玩法与坐标（360x480 → 240x320，S=2/3）：
 *   蚊子沿路线飞过 → 淡墨痕迹留在屏上 → 盘香点燃开始倒计时 → 玩家按 ↑/↓ 复现 5 步
 *   → 前 4 下只记进度，最后一下才在终点墨滴炸开；按错或香尽被叮起小红疙瘩。
 *   1–3 关有箭头提示（作答开头闪现后消散）；4–9 关只看墨线；10 关起墨线时隐时现
 *   且难度递增；作答期轨迹展示 5 秒后消失，每 5 关减 1 秒，最低 1 秒；
 *   盘香时限随关卡递减；30 关后蚊子飞行逐步加速。
 *
 * V4 四项（2026-12-31，与电脑试玩版同源）：
 *   ① 4 种蚊性（4 张童画蚊子一一对应）：普通墨蚊 / 急飞蚊（某一步 0.42× 时长）/
 *      虚影蚊（某一段墨线淡到几乎看不见）/ 假动作蚊（某一步先朝反方向晃一下再回真节点，
 *      墨痕不跟着晃）；每局蚊性由封面「换蚊子」决定，首次遇见写入挑战榜「蚊谱收录」。
 *   ② 连击续香：每连中 3 下，盘香总时长增加（0.8s 起，每档 +0.2s，单次上限 1.6s，
 *      每关累计上限 3.2s），盘香上方飘红字「续香 +0.8s」并响双音。
 *   ③ 首局 2 步试拍教学：第一次开始不计时、只飞 2 步、箭头亮 2.6 秒，按错不扣血自动重播，
 *      第 2 下才拍爆；完成后正式进第 1 关（存档记 tut=1，不再出现）。
 *   ④ 挑战榜改版：段位（拍蚊学徒 / 执扇人 / 灭蚊宗师，按最高关卡）+ 距下一段差几关、
 *      最高关卡 / 最高连击 / 累计拍死 / 百蚊挑战（满 100 显示已达成）+ 蚊谱收录 4 格；
 *      封面底行与结束页也显示段位。
 *
 * 三键：UP / DOWN 复现升降（封面用于选菜单），OK 开始 / 确认，长按 OK 回主界面。
 * 存档：NVS 命名空间 "mq_save"，存最高关卡/最高连击/单局与累计拍蚊数/蚊谱/教学标记/音量。
 *
 * LVGL 铁律（本工程血泪教训，务必遵守）：
 *   1) 所有 lv_obj_* 只在 bsp_lvgl_lock 内调用。
 *   2) 周期刷新绝不无条件重绘：文字/图片/坐标/颜色全部影子比对后再写。
 *   3) 隐藏图一律切 1x1 且绝不 lv_obj_set_size（lv_img 默认 LV_SIZE_CONTENT）。
 *   4) 每个 panel 显式 pad_all=0（否则整体右下偏 13px）。
 *   5) 全屏底图最先建并 move_to_index(0) 沉底；其上只改 pos / src，不改样式。
 *   6) UI 一律 RGB565 不透明底图 + RGB565A8 小精灵，禁整屏半透明层。
 *   7) 中文一律用 fishing_cjk_16 / fishing_cjk_12 子集字库，改文案后重跑 gen_font。
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "lvgl.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "mosquito_audio.h"
#include "mosquito_assets_en.h"

/* ===================== 基础常量（与试玩版同源坐标） ===================== */
#define SCR_W 240
#define SCR_H 320
#define S 0.6666667f
#define HUD_H 22
#define BAR_Y 272
#define BAR_H 48
#define ARM_Y ((int)(372 * S))          /* 248 */
#define ROUNDS 5
#define TUT_STEPS 2
#define MAX_BUMP 3
#define MAX_BONUS_X10 32                /* 每关续香累计上限 3.2s（0.1s 单位） */
#define COIL_X 193
#define COIL_Y 224
#define COIL_BOX 88
#define COIL_PX (COIL_X - COIL_BOX / 2) /* 149 */
#define COIL_PY (COIL_Y - COIL_BOX / 2) /* 180 */
#define KEY_DEBOUNCE_MS 130

static const int BUMPS_X[3] = { 67, 120, 173 };

static const lv_image_dsc_t *const MOSQ_DSC[4] = {
    &mq_mosq_0_dsc, &mq_mosq_1_dsc, &mq_mosq_2_dsc, &mq_mosq_3_dsc
};
static const lv_image_dsc_t *const GAL_DSC[4] = {
    &mq_ms_0_dsc, &mq_ms_1_dsc, &mq_ms_2_dsc, &mq_ms_3_dsc
};
static const lv_image_dsc_t *const COIL_DSC[16] = {
    &mq_coil_00_dsc, &mq_coil_01_dsc, &mq_coil_02_dsc, &mq_coil_03_dsc,
    &mq_coil_04_dsc, &mq_coil_05_dsc, &mq_coil_06_dsc, &mq_coil_07_dsc,
    &mq_coil_08_dsc, &mq_coil_09_dsc, &mq_coil_10_dsc, &mq_coil_11_dsc,
    &mq_coil_12_dsc, &mq_coil_13_dsc, &mq_coil_14_dsc, &mq_coil_15_dsc
};
static const lv_image_dsc_t *const BURST_DSC[3] = {
    &mq_burst_0_dsc, &mq_burst_1_dsc, &mq_burst_2_dsc
};

/* 4 种蚊性（与 4 张童画蚊子贴图一一对应） */
static const char *const TYPE_NAME[4] = {
    "Ink", "Swift", "Ghost", "Feint"
};
static const char *const RANK_NAME[3] = {
    "Apprentice", "Fan Bearer", "Mosquito Master"
};
static int rank_idx(int lv) { return lv >= 30 ? 2 : (lv >= 10 ? 1 : 0); }
static int next_rank_lv(int lv) { return lv < 10 ? 10 : (lv < 30 ? 30 : 0); }

/* 1x1 全透明图：隐藏小精灵的可靠路径（铁律 3/10） */
static const uint8_t tiny_map[3] = { 0, 0, 0 };
static const lv_image_dsc_t tiny_dsc = {
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.cf = LV_COLOR_FORMAT_RGB565A8,
    .header.w = 1,
    .header.h = 1,
    .header.stride = 2,
    .data_size = sizeof(tiny_map),
    .data = tiny_map,
};

#define C_INK    lv_color_make(36, 31, 26)
#define C_RED    lv_color_make(197, 68, 47)
#define C_PAPER  lv_color_make(233, 221, 194)
#define C_MIST   lv_color_make(122, 110, 92)
#define C_SUB    lv_color_make(92, 82, 68)
#define C_GREEN  lv_color_make(75, 107, 51)

LV_FONT_DECLARE(fishing_cjk_16);
LV_FONT_DECLARE(fishing_cjk_12);

static uint32_t now_ms(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static uint32_t g_rng = 20261225;
static uint32_t rnd_u32(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}
static int rnd_pct(void) { return (int)(rnd_u32() % 100); }

/* ===================== 存档 ===================== */
#define NV_NS "mq_save"
static uint16_t g_best = 0;         /* 最高连击 */
static uint16_t g_best_level = 1;   /* 最高关卡 */
static uint16_t g_best_run = 0;     /* 单局最多拍死 */
static uint32_t g_total_kills = 0;  /* 累计拍死 */
static uint16_t g_run_kills = 0;    /* 本局拍死 */
static uint8_t g_types = 0;         /* 蚊谱收录位掩码（bit0..3） */
static uint8_t g_tut_done = 0;      /* 首局 2 步试拍是否已完成 */
static uint8_t g_vol = 60;

static void save_load(void) {
    nvs_handle_t h;
    if (nvs_open(NV_NS, NVS_READWRITE, &h) == ESP_OK) {
        uint16_t u16 = 0;
        uint32_t u32 = 0;
        uint8_t v = 60;
        uint8_t t8 = 0;
        if (nvs_get_u16(h, "best", &u16) == ESP_OK) g_best = u16;
        if (nvs_get_u16(h, "lvl", &u16) == ESP_OK && u16 > 0) g_best_level = u16;
        if (nvs_get_u16(h, "run", &u16) == ESP_OK) g_best_run = u16;
        if (nvs_get_u32(h, "kill", &u32) == ESP_OK) g_total_kills = u32;
        if (nvs_get_u8(h, "types", &t8) == ESP_OK) g_types = (uint8_t)(t8 & 0x0F);
        if (nvs_get_u8(h, "tut", &t8) == ESP_OK) g_tut_done = t8 ? 1 : 0;
        if (nvs_get_u8(h, "vol", &v) == ESP_OK) g_vol = v;
        nvs_close(h);
    }
}
static void save_stats(void) {
    nvs_handle_t h;
    if (nvs_open(NV_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u16(h, "best", g_best);
        nvs_set_u16(h, "lvl", g_best_level);
        nvs_set_u16(h, "run", g_best_run);
        nvs_set_u32(h, "kill", g_total_kills);
        nvs_set_u8(h, "types", g_types);
        nvs_set_u8(h, "tut", g_tut_done);
        nvs_commit(h);
        nvs_close(h);
    }
}
static void save_vol(void) {
    nvs_handle_t h;
    if (nvs_open(NV_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "vol", g_vol);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ===================== 游戏状态 ===================== */
typedef enum {
    ST_COVER = 0,
    ST_SHOW,
    ST_INPUT,
    ST_BITE,
    ST_MISSWAIT,
    ST_RETRY,       /* 试拍按错：不扣血，自动重播 */
    ST_CLEAR,
    ST_OVER,
    ST_BOARD
} state_t;

typedef struct { int x, y; } pt_t;
typedef struct { bsp_btn_t btn; bsp_btn_ev_t ev; } btn_ev_t;

static state_t state = ST_COVER;
static int level = 1, combo = 0, bumps = 0, cursor = 0;
static int mosq_idx = 0, cover_sel = 0;   /* mosq_idx：封面选定的蚊性 */
static int mtype = 0;                     /* 本关蚊性 0..3 */
static int fast_step = 0, ghost_step = 0, feint_step = 0;
static bool tut = false;                  /* 正在 2 步试拍教学 */
static int bonus_x10 = 0;                 /* 本关续香累计（0.1s 单位） */
static uint32_t t_bonus_fx = 0;           /* 续香飘字起点；0=不显示 */
static char s_bonus_fx[48] = "";
static pt_t path[6];
static int dirs[5];                       /* -1 上, +1 下 */
static uint32_t t_start = 0, t_answer = 0, t_phase = 0;
static uint32_t coil_hold_ms = 0;         /* 定格时的已燃烧毫秒 */
static int burst_active = 0;
static int bite_target = 0;

static int rounds_now(void) { return tut ? TUT_STEPS : ROUNDS; }
static bool is_hint(void)  { return tut || level <= 3; }
static bool is_hard(void)  { return !tut && level >= 10; }
static bool is_night(void) { return !tut && level >= 15; }

/* 每步飞行时间：1–30 关从 900ms 递减到 420ms；30 关后逐步加速，最低 180ms */
static int step_ms(void) {
    if (level <= 30) {
        int v = 900 - (level - 1) * 45;
        return v < 420 ? 420 : v;
    }
    int v = 420 - (level - 30) * 15;
    return v < 180 ? 180 : v;
}
/* 单步飞行时长：急飞蚊某一步缩到 0.42 倍 */
static int step_dur(int i) {
    int base = step_ms();
    if (!tut && mtype == 1 && i == fast_step) {
        int v = base * 42 / 100;
        return v < 60 ? 60 : v;
    }
    return base;
}
static int show_total_ms(void) {
    int n = rounds_now(), t = 0;
    for (int i = 0; i < n; i++) t += step_dur(i);
    return t;
}
/* 作答期轨迹展示时长：≤10 关 5 秒，15/20/25/30 关各减 1 秒，最低 1 秒 */
static int trail_sec(void) {
    int k = (level - 10) / 5;
    if (k < 0) k = 0;
    if (k > 4) k = 4;
    return 5 - k;
}
/* 盘香（作答）时限：随关卡平滑递减，始终留足最后 5 下输入 */
static int answer_sec_x10(void) {
    int x10;
    if (level <= 10)       x10 = 240 - (level - 1) * 10;   /* 24.0s → 15.0s */
    else if (level <= 20)  x10 = 150 - (level - 10) * 5;   /* 14.5s → 10.0s */
    else if (level <= 30)  x10 = 100 - (level - 20) * 3;   /*  9.7s →  7.0s */
    else                   x10 =  70 - (level - 30) * 2;   /*  6.8s →  3.0s */
    return x10 < 30 ? 30 : x10;
}
/* 盘香总时限（0.1s 单位）：基础 + 续香 */
static int coil_total_x10(void) { return answer_sec_x10() + bonus_x10; }
static int coil_total_ms(void) { return coil_total_x10() * 100; }

/* ===================== UI 影子缓存（防无条件 invalidate） ===================== */
typedef struct {
    lv_obj_t *obj;
    const lv_image_dsc_t *src;
    lv_coord_t x, y;
} img_slot_t;

static img_slot_t s_slots[28];
static int s_nslot = 0;
static lv_obj_t *g_bg, *g_cover, *g_over;
static lv_obj_t *g_trail[5];
static lv_point_precise_t s_pts[5][6];
static lv_obj_t *g_dot[5], *g_arrow[5];
static lv_obj_t *g_mosq, *g_front, *g_burst, *g_bump[3], *g_coil;
static lv_obj_t *g_lbl_bonus;
static lv_obj_t *g_hud, *g_bar;
static lv_obj_t *g_lbl_lv, *g_lbl_badge, *g_lbl_combo, *g_hud_dot[3];
static lv_obj_t *g_lbl_msg, *g_lbl_sub;
static lv_obj_t *g_lbl_cover_menu[4], *g_lbl_cover_best;
static lv_obj_t *g_lbl_over_info, *g_lbl_over_rank, *g_lbl_over_tip;
static lv_obj_t *g_board, *g_lbl_board_title, *g_lbl_board_rank, *g_lbl_board_next;
static lv_obj_t *g_lbl_board[4], *g_lbl_board_val[4];
static lv_obj_t *g_lbl_dex_title, *g_lbl_dex_val;
static lv_obj_t *g_gal[4], *g_lbl_gal[4];
static lv_obj_t *g_lbl_board_tip;

static QueueHandle_t s_btn_q = NULL;

static const char *s_last_lv = NULL, *s_last_badge = NULL, *s_last_combo = NULL;
static const char *s_last_msg = NULL, *s_last_sub = NULL, *s_last_best = NULL;
static const char *s_last_over = NULL, *s_last_over_rank = NULL, *s_last_over_tip = NULL;
static const char *s_last_bonus = NULL;
static const char *s_last_menu[4] = { NULL, NULL, NULL, NULL };
static const char *s_last_board_title = NULL, *s_last_board_tip = NULL;
static const char *s_last_board_rank = NULL, *s_last_board_next = NULL;
static const char *s_last_board[4] = { NULL, NULL, NULL, NULL };
static const char *s_last_board_val[4] = { NULL, NULL, NULL, NULL };
static const char *s_last_dex_title = NULL, *s_last_dex_val = NULL;
static const char *s_last_gal[4] = { NULL, NULL, NULL, NULL };
static int s_board_on = -1;
static char s_buf[4][64];
static int s_slot = 0;
static const char *fmt(const char *f, ...) {
    char *b = s_buf[s_slot++ & 3];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, 64, f, ap);
    va_end(ap);
    return b;
}

static void set_text_cached(lv_obj_t *o, const char *s, const char **cache) {
    if (!s) s = "";
    if (*cache && strcmp(*cache, s) == 0) return;
    lv_label_set_text(o, s);
    *cache = lv_label_get_text(o);   /* LVGL 内部已复制，指针稳定 */
}

static img_slot_t *slot_of(lv_obj_t *o) {
    for (int i = 0; i < s_nslot; i++) {
        if (s_slots[i].obj == o) return &s_slots[i];
    }
    return NULL;
}

static lv_obj_t *make_img(const lv_image_dsc_t *dsc, lv_coord_t x, lv_coord_t y) {
    lv_obj_t *o = lv_img_create(lv_scr_act());
    lv_img_set_src(o, dsc);
    lv_obj_set_pos(o, x, y);
    if (s_nslot < (int)(sizeof(s_slots) / sizeof(s_slots[0]))) {
        s_slots[s_nslot].obj = o;
        s_slots[s_nslot].src = dsc;
        s_slots[s_nslot].x = x;
        s_slots[s_nslot].y = y;
        s_nslot++;
    }
    return o;
}

static void img_set_src(lv_obj_t *o, const lv_image_dsc_t *dsc) {
    img_slot_t *s = slot_of(o);
    if (!s || s->src == dsc) return;
    s->src = dsc;
    lv_img_set_src(o, dsc);
}

static void img_set_pos(lv_obj_t *o, lv_coord_t x, lv_coord_t y) {
    img_slot_t *s = slot_of(o);
    if (!s || (s->x == x && s->y == y)) return;
    s->x = x;
    s->y = y;
    lv_obj_set_pos(o, x, y);
}

static void hide_img(lv_obj_t *o) { img_set_src(o, &tiny_dsc); }

static void img_center(lv_obj_t *o, const lv_image_dsc_t *dsc, int cx, int cy) {
    img_set_src(o, dsc);
    int w = (int)dsc->header.w, h = (int)dsc->header.h;
    int x = cx - w / 2, y = cy - h / 2;
    /* 不钳制到屏内：大图（如 160x160 炸墨）须以蚊子为中心，屏外由 LVGL 自然裁剪 */
    img_set_pos(o, (lv_coord_t)x, (lv_coord_t)y);
}

static void set_label_color_cached(lv_obj_t *o, lv_color_t c, int *last) {
    /* lv_color_t 在 RGB565 下就是 16bit，可直接比较整数值 */
    uint16_t v = lv_color_to_u16(c);
    if (*last == (int)v) return;
    *last = (int)v;
    lv_obj_set_style_text_color(o, c, 0);
}

static void make_panel(lv_obj_t **out, int x, int y, int w, int h) {
    lv_obj_t *p = lv_obj_create(lv_scr_act());
    lv_obj_set_size(p, w, h);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_style_pad_all(p, 0, 0);          /* 铁律 8 */
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_bg_color(p, C_PAPER, 0);   /* 不透明，禁整屏 alpha */
    *out = p;
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, "");
    return l;
}

static void build_ui(void) {
    /* 底图先建，最后 move_to_index(0) 沉底 */
    g_bg = make_img(&mq_bg_dsc, 0, 0);

    /* 5 条轨迹线 */
    for (int i = 0; i < 5; i++) {
        lv_obj_t *ln = lv_line_create(lv_scr_act());
        lv_obj_set_style_line_color(ln, C_INK, 0);
        lv_obj_set_style_line_width(ln, 2, 0);
        lv_obj_set_style_line_rounded(ln, true, 0);
        lv_obj_set_style_line_opa(ln, LV_OPA_0, 0);
        lv_line_set_points(ln, s_pts[i], 0);
        g_trail[i] = ln;
    }
    /* 5 个朱红进度点 + 5 个手绘箭头 */
    for (int i = 0; i < 5; i++) {
        g_dot[i] = make_img(&tiny_dsc, 0, 0);
        g_arrow[i] = make_img(&tiny_dsc, 0, 0);
    }
    g_burst = make_img(&tiny_dsc, 0, 0);
    g_mosq = make_img(MOSQ_DSC[0], 0, 0);
    g_front = make_img(&tiny_dsc, 0, 0);
    for (int i = 0; i < 3; i++) g_bump[i] = make_img(&tiny_dsc, 0, 0);
    g_coil = make_img(&mq_coil_00_dsc, COIL_PX, COIL_PY);

    /* 续香飘字（盘香正上方；只改文本，位置固定） */
    g_lbl_bonus = make_label(lv_scr_act(), COIL_X - 40, 166, &fishing_cjk_12, C_RED);
    lv_obj_set_width(g_lbl_bonus, 80);
    lv_obj_set_style_text_align(g_lbl_bonus, LV_TEXT_ALIGN_CENTER, 0);

    /* 顶部 HUD */
    make_panel(&g_hud, 0, 0, SCR_W, HUD_H);
    g_lbl_lv    = make_label(g_hud, 6, 4, &fishing_cjk_12, C_INK);
    g_lbl_badge = make_label(g_hud, 54, 4, &fishing_cjk_12, C_RED);
    g_lbl_combo = make_label(g_hud, 162, 4, &fishing_cjk_12, C_INK);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = lv_obj_create(g_hud);
        lv_obj_set_size(d, 7, 7);
        lv_obj_set_pos(d, 124 + i * 10, 8);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 1, 0);
        lv_obj_set_style_border_color(d, C_INK, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_0, 0);
        lv_obj_set_style_pad_all(d, 0, 0);
        g_hud_dot[i] = d;
    }

    /* 底部信息栏：两行文字，盘香即倒计时本体，不再显示数字秒与时间条 */
    make_panel(&g_bar, 0, BAR_Y, SCR_W, BAR_H);
    g_lbl_msg = make_label(g_bar, 4, 9, &fishing_cjk_16, C_INK);
    lv_obj_set_width(g_lbl_msg, SCR_W - 8);
    lv_obj_set_style_text_align(g_lbl_msg, LV_TEXT_ALIGN_CENTER, 0);
    g_lbl_sub = make_label(g_bar, 4, 31, &fishing_cjk_12, C_SUB);
    lv_obj_set_width(g_lbl_sub, SCR_W - 8);
    lv_obj_set_style_text_align(g_lbl_sub, LV_TEXT_ALIGN_CENTER, 0);

    /* 封面（全屏 RGB565）+ 封面菜单（后建，在封面之上） */
    g_cover = make_img(&mq_cover_dsc, 0, 0);
    g_lbl_cover_best = make_label(lv_scr_act(), 10, 236, &fishing_cjk_12, C_SUB);
    lv_obj_set_width(g_lbl_cover_best, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_cover_best, LV_TEXT_ALIGN_CENTER, 0);
    for (int i = 0; i < 4; i++) {
        g_lbl_cover_menu[i] = make_label(lv_scr_act(), 10, 256 + i * 15,
                                         &fishing_cjk_12, C_INK);
        lv_obj_set_width(g_lbl_cover_menu[i], SCR_W - 20);
        lv_obj_set_style_text_align(g_lbl_cover_menu[i], LV_TEXT_ALIGN_CENTER, 0);
    }

    /* 结束页（全屏 RGB565，建在封面菜单之后，能盖住封面菜单；其文案再后建） */
    g_over = make_img(&tiny_dsc, 0, 0);
    g_lbl_over_info = make_label(lv_scr_act(), 10, 96, &fishing_cjk_12, C_INK);
    lv_obj_set_width(g_lbl_over_info, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_over_info, LV_TEXT_ALIGN_CENTER, 0);
    g_lbl_over_rank = make_label(lv_scr_act(), 10, 118, &fishing_cjk_12, C_MIST);
    lv_obj_set_width(g_lbl_over_rank, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_over_rank, LV_TEXT_ALIGN_CENTER, 0);
    g_lbl_over_tip = make_label(lv_scr_act(), 10, 292, &fishing_cjk_16, C_INK);
    lv_obj_set_width(g_lbl_over_tip, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_over_tip, LV_TEXT_ALIGN_CENTER, 0);

    /* 挑战榜：整屏不透明面板，不显示时移出屏外（铁律 10，不用 HIDDEN 恢复）
     * 240x320 布局：标题 8 / 段位 32 / 距下一段 56 / 四行数据 78..182 /
     *               蚊谱行 190 / 4 格蚊谱图 214..256 / 名字 262 / 提示 294 */
    make_panel(&g_board, SCR_W, 0, SCR_W, SCR_H);
    g_lbl_board_title = make_label(g_board, 0, 8, &fishing_cjk_16, C_RED);
    lv_obj_set_width(g_lbl_board_title, SCR_W);
    lv_obj_set_style_text_align(g_lbl_board_title, LV_TEXT_ALIGN_CENTER, 0);
    g_lbl_board_rank = make_label(g_board, 0, 32, &fishing_cjk_16, C_INK);
    lv_obj_set_width(g_lbl_board_rank, SCR_W);
    lv_obj_set_style_text_align(g_lbl_board_rank, LV_TEXT_ALIGN_CENTER, 0);
    g_lbl_board_next = make_label(g_board, 10, 56, &fishing_cjk_12, C_MIST);
    lv_obj_set_width(g_lbl_board_next, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_board_next, LV_TEXT_ALIGN_CENTER, 0);

    static const char *ROWS[4] = { "Best Level", "Best Combo", "Total Slaps", "100-Mosquito" };
    for (int i = 0; i < 4; i++) {
        int y = 78 + i * 28;
        g_lbl_board[i] = make_label(g_board, 24, y + 3, &fishing_cjk_12, C_SUB);
        g_lbl_board_val[i] = make_label(g_board, 110, y, &fishing_cjk_16, C_INK);
        lv_obj_set_width(g_lbl_board_val[i], 100);
        lv_obj_set_style_text_align(g_lbl_board_val[i], LV_TEXT_ALIGN_RIGHT, 0);
        set_text_cached(g_lbl_board[i], ROWS[i], &s_last_board[i]);
    }

    g_lbl_dex_title = make_label(g_board, 24, 192, &fishing_cjk_12, C_SUB);
    set_text_cached(g_lbl_dex_title, "Mosquito Dex", &s_last_dex_title);
    g_lbl_dex_val = make_label(g_board, 110, 188, &fishing_cjk_16, C_INK);
    lv_obj_set_width(g_lbl_dex_val, 100);
    lv_obj_set_style_text_align(g_lbl_dex_val, LV_TEXT_ALIGN_RIGHT, 0);

    for (int i = 0; i < 4; i++) {
        int cx = 42 + i * 52;
        int w = (int)GAL_DSC[i]->header.w, h = (int)GAL_DSC[i]->header.h;
        g_gal[i] = make_img(&tiny_dsc, (lv_coord_t)(cx - w / 2), (lv_coord_t)(214 + (42 - h) / 2));
        g_lbl_gal[i] = make_label(g_board, cx - 25, 262, &fishing_cjk_12, C_INK);
        lv_obj_set_width(g_lbl_gal[i], 50);
        lv_obj_set_style_text_align(g_lbl_gal[i], LV_TEXT_ALIGN_CENTER, 0);
        set_text_cached(g_lbl_gal[i], "???", &s_last_gal[i]);
    }

    g_lbl_board_tip = make_label(g_board, 10, 294, &fishing_cjk_12, C_SUB);
    lv_obj_set_width(g_lbl_board_tip, SCR_W - 20);
    lv_obj_set_style_text_align(g_lbl_board_tip, LV_TEXT_ALIGN_CENTER, 0);
    set_text_cached(g_lbl_board_tip, "OK / Hold to return", &s_last_board_tip);
    set_text_cached(g_lbl_board_title, "Records", &s_last_board_title);

    /* 铁律 5：全屏底图沉底 */
    lv_obj_move_to_index(g_bg, 0);
}

static void board_show(bool on) {
    if (s_board_on == (int)on) return;
    s_board_on = (int)on;
    lv_obj_set_pos(g_board, on ? 0 : SCR_W, 0);
}

/* ===================== 轨迹绘制 ===================== */
static void update_trail_geometry(int upto, int from) {
    static lv_point_precise_t last[5][6];
    static int lastn[5];
    for (int i = 0; i < 5; i++) {
        int n = 0;
        if (i + 1 <= upto && i + 1 >= from && i + 1 >= 1) {
            pt_t a = path[i], b = path[i + 1];
            int mx = (a.x + b.x) / 2;
            int my = (a.y + b.y) / 2 + ((i % 2) ? -5 : 5);
            for (int k = 0; k <= 5; k++) {
                float t = k / 5.0f, u = 1.0f - t;
                s_pts[i][n].x = (lv_value_precise_t)(u * u * a.x + 2 * u * t * mx + t * t * b.x);
                s_pts[i][n].y = (lv_value_precise_t)(u * u * a.y + 2 * u * t * my + t * t * b.y);
                n++;
            }
        }
        if (lastn[i] != n || (n > 0 && memcmp(last[i], s_pts[i], sizeof(lv_point_precise_t) * n) != 0)) {
            lv_line_set_points(g_trail[i], s_pts[i], n);
            if (n > 0) memcpy(last[i], s_pts[i], sizeof(lv_point_precise_t) * n);
            lastn[i] = n;
        }
    }
}

/* 整条轨迹透明度（0..16）；虚影蚊对应那一段淡到 16%（q*0.16） */
static void set_trail_opa(int q) {
    static int last_q[5] = { -1, -1, -1, -1, -1 };
    for (int i = 0; i < 5; i++) {
        int lq = q;
        if (!tut && mtype == 2 && i == ghost_step) lq = q * 16 / 100;
        if (lq < 0) lq = 0;
        if (lq == last_q[i]) continue;
        last_q[i] = lq;
        lv_obj_set_style_line_opa(g_trail[i],
                                  (lv_opa_t)(LV_OPA_COVER * lq / 16), 0);
    }
}

/* ===================== 关卡与状态推进 ===================== */
static void gen_path(void) {
    int n = rounds_now();
    path[0].x = (int)(40 * S);
    path[0].y = (int)(205 * S);
    int y = 205;
    for (int i = 0; i < n; i++) {
        int sign = rnd_pct() < 50 ? -1 : 1;
        int dy = sign * (46 + (int)(rnd_u32() % 23));
        int ny = y + dy;
        if (ny < 100) { ny = y + 50; dy = 50; }
        if (ny > 310) { ny = y - 50; dy = -50; }
        path[i + 1].x = (int)((40 + (i + 1) * 52) * S);
        path[i + 1].y = (int)(ny * S);
        dirs[i] = dy > 0 ? 1 : -1;
        y = ny;
    }
}

static void clear_round_visuals(void) {
    burst_active = 0;
    hide_img(g_burst);
    hide_img(g_front);
    for (int i = 0; i < 5; i++) {
        hide_img(g_dot[i]);
        hide_img(g_arrow[i]);
    }
    set_trail_opa(0);
    update_trail_geometry(0, 1);
}

static void begin_level(void) {
    clear_round_visuals();
    bonus_x10 = 0;
    t_bonus_fx = 0;
    gen_path();
    cursor = 0;
    int n = rounds_now();
    if (tut) {
        mtype = 0;                       /* 试拍固定普通墨蚊 */
    } else {
        mtype = mosq_idx;
        bool dirty = false;
        uint8_t bit = (uint8_t)(1u << mtype);
        if (!(g_types & bit)) { g_types = (uint8_t)(g_types | bit); dirty = true; }
        if (level > g_best_level) { g_best_level = (uint16_t)level; dirty = true; }
        if (dirty) save_stats();
    }
    fast_step = (int)(rnd_u32() % (uint32_t)n);
    ghost_step = (int)(rnd_u32() % (uint32_t)n);
    feint_step = (int)(rnd_u32() % (uint32_t)n);
    state = ST_SHOW;
    t_start = now_ms();
    coil_hold_ms = 0;
    mosquito_audio_buzz(true);
}

static void start_game(void) {
    level = 1; combo = 0; bumps = 0; g_run_kills = 0;
    for (int i = 0; i < 3; i++) hide_img(g_bump[i]);
    hide_img(g_cover);
    hide_img(g_over);
    set_text_cached(g_lbl_over_info, "", &s_last_over);
    set_text_cached(g_lbl_over_rank, "", &s_last_over_rank);
    set_text_cached(g_lbl_over_tip, "", &s_last_over_tip);
    if (!g_tut_done) {
        /* 首局：先来一关 2 步试拍教学（固件固定随机种子，保证每台设备试拍路线一致） */
        tut = true;
        g_rng = 20261225u;
    } else {
        tut = false;
    }
    begin_level();
}

static void trigger_bite(uint32_t now) {
    bite_target = bumps < 3 ? bumps : 2;
    coil_hold_ms = now - t_answer;
    state = ST_BITE;
    t_phase = now;
    mosquito_audio_buzz(false);
    mosquito_audio_sfx(MQ_SFX_BITE);
}

/* 连击续香：每连中 3 下给盘香回补时长（0.8s 起，每档 +0.2s，单次≤1.6s，每关≤3.2s） */
static void grant_bonus(uint32_t now) {
    if (tut) return;
    if (combo <= 0 || combo % 3 != 0) return;
    int tier = combo / 3;
    int g10 = 8 + 2 * (tier - 1);
    if (g10 > 16) g10 = 16;
    if (bonus_x10 + g10 > MAX_BONUS_X10) g10 = MAX_BONUS_X10 - bonus_x10;
    if (g10 <= 0) return;
    bonus_x10 += g10;
    t_bonus_fx = now;
    snprintf(s_bonus_fx, sizeof(s_bonus_fx), "+%d.%ds Incense", g10 / 10, g10 % 10);
    mosquito_audio_sfx(MQ_SFX_BONUS);
}

static void input_dir(int d, uint32_t now) {
    if (state == ST_OVER) { start_game(); return; }
    if (state != ST_INPUT) return;
    if (d != dirs[cursor]) {
        combo = 0;
        if (tut) {
            /* 试拍按错：不扣血，自动重看 */
            state = ST_RETRY;
            t_phase = now;
            mosquito_audio_buzz(false);
            mosquito_audio_sfx(MQ_SFX_BITE);
            return;
        }
        bumps++;
        if (bumps > 3) bumps = 3;
        trigger_bite(now);
        return;
    }
    int n = rounds_now();
    cursor++;
    if (tut) {
        if (cursor >= n) {
            burst_active = 1;
            img_center(g_burst, BURST_DSC[0], path[n].x, path[n].y);
            hide_img(g_mosq);
            coil_hold_ms = 0;
            state = ST_CLEAR;
            t_phase = now;
            g_tut_done = 1;
            save_stats();
            mosquito_audio_buzz(false);
            mosquito_audio_sfx(MQ_SFX_SLAP);
        } else {
            t_start = now;      /* 箭头重新闪现 2.6 秒 */
            img_center(g_dot[cursor - 1], &mq_dot_dsc, path[cursor].x, path[cursor].y);
        }
        return;
    }
    combo++;
    if (combo > g_best) { g_best = (uint16_t)combo; save_stats(); }
    if (cursor >= ROUNDS) {
        /* 只有最后一下才把蚊子打爆 */
        g_run_kills++;
        g_total_kills++;
        if (g_run_kills > g_best_run) g_best_run = g_run_kills;
        save_stats();
        burst_active = 1;
        img_center(g_burst, BURST_DSC[0], path[ROUNDS].x, path[ROUNDS].y);
        hide_img(g_mosq);
        coil_hold_ms = now - t_answer;
        state = ST_CLEAR;
        t_phase = now;
        mosquito_audio_buzz(false);
        mosquito_audio_sfx(MQ_SFX_SLAP);
    } else {
        grant_bonus(now);
        t_start = now;      /* 箭头重新闪现 */
        img_center(g_dot[cursor - 1], &mq_dot_dsc,
                   path[cursor].x, path[cursor].y);
    }
}

static void back_to_cover(void) {
    mosquito_audio_buzz(false);
    state = ST_COVER;
    cover_sel = 0;
    tut = false;
    board_show(false);
    hide_img(g_over);
    set_text_cached(g_lbl_over_info, "", &s_last_over);
    set_text_cached(g_lbl_over_rank, "", &s_last_over_rank);
    set_text_cached(g_lbl_over_tip, "", &s_last_over_tip);
    mosquito_audio_sfx(MQ_SFX_KEY);
}

static void cover_ok(void) {
    if (cover_sel == 0) {
        start_game();
    } else if (cover_sel == 1) {
        mosq_idx = (mosq_idx + 1) % 4;
        mosquito_audio_sfx(MQ_SFX_KEY);
    } else if (cover_sel == 2) {
        g_vol = (uint8_t)(g_vol >= 50 ? 0 : 60);
        mosquito_audio_set_volume(g_vol);
        save_vol();
        mosquito_audio_sfx(MQ_SFX_KEY);
    } else {
        state = ST_BOARD;
        mosquito_audio_sfx(MQ_SFX_KEY);
    }
}

/* ===================== 每帧状态推进（绝对时间，低帧率不卡） ===================== */
static void step(uint32_t now) {
    if (state == ST_COVER) {
        board_show(false);
        img_set_src(g_cover, &mq_cover_dsc);
        set_text_cached(g_lbl_cover_best,
                        fmt("%s · LV %d · x%d",
                            RANK_NAME[rank_idx(g_best_level)], g_best_level, g_best),
                        &s_last_best);
        static int menu_col[4] = { -1, -1, -1, -1 };
        for (int i = 0; i < 4; i++) {
            const char *txt;
            if (i == 0) txt = "Press OK to Play";
            else if (i == 1) txt = fmt("Mosquito: %s", TYPE_NAME[mosq_idx]);
            else if (i == 2) txt = g_vol == 0 ? "Sound: Off" : "Sound: On";
            else txt = "Records";
            set_text_cached(g_lbl_cover_menu[i],
                            i == cover_sel ? fmt("> %s <", txt) : txt, &s_last_menu[i]);
            set_label_color_cached(g_lbl_cover_menu[i],
                                   i == cover_sel ? C_RED : C_INK, &menu_col[i]);
        }
        /* 结束页文案清空，避免叠在封面上 */
        set_text_cached(g_lbl_over_info, "", &s_last_over);
        set_text_cached(g_lbl_over_rank, "", &s_last_over_rank);
        set_text_cached(g_lbl_over_tip, "", &s_last_over_tip);
        set_text_cached(g_lbl_bonus, "", &s_last_bonus);
        return;
    }

    if (state == ST_BOARD) {
        board_show(true);
        set_text_cached(g_lbl_cover_best, "", &s_last_best);
        for (int i = 0; i < 4; i++) set_text_cached(g_lbl_cover_menu[i], "", &s_last_menu[i]);
        int ri = rank_idx(g_best_level);
        set_text_cached(g_lbl_board_rank, RANK_NAME[ri], &s_last_board_rank);
        int nl = next_rank_lv(g_best_level);
        if (nl > 0) {
            set_text_cached(g_lbl_board_next,
                            fmt("Next: %s in %d LV", RANK_NAME[ri + 1], nl - g_best_level),
                            &s_last_board_next);
        } else {
            set_text_cached(g_lbl_board_next, "Top rank reached", &s_last_board_next);
        }
        set_text_cached(g_lbl_board_val[0], fmt("Level %d", g_best_level), &s_last_board_val[0]);
        set_text_cached(g_lbl_board_val[1], fmt("%d x", g_best), &s_last_board_val[1]);
        set_text_cached(g_lbl_board_val[2], fmt("%d", g_total_kills), &s_last_board_val[2]);
        if (g_total_kills >= 100) {
            set_text_cached(g_lbl_board_val[3], "Done", &s_last_board_val[3]);
        } else {
            set_text_cached(g_lbl_board_val[3], fmt("%d / 100", g_total_kills), &s_last_board_val[3]);
        }
        int got = 0;
        for (int i = 0; i < 4; i++) {
            bool have = ((g_types >> i) & 1) != 0;
            if (have) got++;
            img_set_src(g_gal[i], have ? GAL_DSC[i] : &tiny_dsc);
            set_text_cached(g_lbl_gal[i], have ? TYPE_NAME[i] : "???", &s_last_gal[i]);
        }
        set_text_cached(g_lbl_dex_val, fmt("%d / 4", got), &s_last_dex_val);
        return;
    }

    /* 游戏/结束态清空封面菜单标签，防止与底部信息栏叠字（切空文本，不依赖 HIDDEN 恢复） */
    board_show(false);
    set_text_cached(g_lbl_cover_best, "", &s_last_best);
    for (int i = 0; i < 4; i++) set_text_cached(g_lbl_cover_menu[i], "", &s_last_menu[i]);

    if (state == ST_SHOW) {
        int total = show_total_ms();
        int since = (int)(now - t_start);
        if (since >= total) {
            state = ST_INPUT;
            t_start = now;
            t_answer = now;
            mosquito_audio_buzz(false);
            mosquito_audio_sfx(MQ_SFX_TURN);
        }
    } else if (state == ST_INPUT) {
        if (!tut && (int)(now - t_answer) >= coil_total_ms()) {
            combo = 0;
            bumps++;
            if (bumps > 3) bumps = 3;
            trigger_bite(now);
        }
    } else if (state == ST_BITE) {
        int age = (int)(now - t_phase);
        if (age >= 380) {
            img_center(g_bump[bite_target], &mq_bump_dsc,
                       BUMPS_X[bite_target], ARM_Y - 2);
            hide_img(g_mosq);
            if (bumps < MAX_BUMP) {
                img_center(g_front, &mq_front_dsc, BUMPS_X[bite_target], ARM_Y - 16);
            }
            if (bumps >= MAX_BUMP) {
                coil_hold_ms = 1000000000u;   /* 香尽 */
                state = ST_OVER;
                hide_img(g_front);
                mosquito_audio_buzz(false);
            } else {
                state = ST_MISSWAIT;
                t_phase = now;
            }
        }
    } else if (state == ST_RETRY) {
        if ((int)(now - t_phase) >= 900) begin_level();
    } else if (state == ST_MISSWAIT) {
        if ((int)(now - t_phase) >= 480) begin_level();
    } else if (state == ST_CLEAR) {
        int wait_ms = tut ? 1300 : 820;
        if ((int)(now - t_phase) >= wait_ms) {
            if (tut) {
                tut = false;
                level = 1;
                combo = 0;
                bumps = 0;
            } else {
                level++;
            }
            begin_level();
        }
    }

    /* 盘香燃烧进度（试拍不计时，始终满香） */
    int coil_prog_1000 = 0;
    if (tut) {
        coil_prog_1000 = 0;
    } else if (state == ST_INPUT) {
        int limit_ms = coil_total_ms();
        coil_prog_1000 = limit_ms > 0 ? (int)((now - t_answer) * 1000 / limit_ms) : 0;
    } else if (state == ST_OVER) {
        coil_prog_1000 = 1000;
    } else if (state == ST_BITE || state == ST_MISSWAIT || state == ST_CLEAR || state == ST_RETRY) {
        int limit_ms = coil_total_ms();
        coil_prog_1000 = limit_ms > 0 ? (int)(coil_hold_ms * 1000 / limit_ms) : 0;
    }
    if (coil_prog_1000 < 0) coil_prog_1000 = 0;
    if (coil_prog_1000 > 1000) coil_prog_1000 = 1000;
    img_set_src(g_coil, COIL_DSC[coil_prog_1000 * 15 / 1000]);

    /* 续香飘字：显示 0.95 秒后清空 */
    if (t_bonus_fx && (uint32_t)(now - t_bonus_fx) < 950) {
        set_text_cached(g_lbl_bonus, s_bonus_fx, &s_last_bonus);
    } else {
        set_text_cached(g_lbl_bonus, "", &s_last_bonus);
    }

    /* 轨迹、箭头、蚊子位置 */
    if (state == ST_SHOW) {
        int n = rounds_now();
        int since = (int)(now - t_start);
        int total = show_total_ms();
        int k = 0, acc = 0;
        while (k < n - 1 && since >= acc + step_dur(k)) {
            acc += step_dur(k);
            k++;
        }
        int tin = since - acc;
        int upto = k + 1;
        int mx = path[k + 1].x, my = path[k + 1].y;
        if (!tut && mtype == 3 && k == feint_step) {
            /* 假动作蚊：该步前半段先朝反方向晃出去（墨痕不跟），后半段回到真正节点 */
            int dur = step_dur(k);
            float tt = dur > 0 ? (float)tin / (float)dur : 1.0f;
            int ax = path[k].x, ay = path[k].y;
            int bx = path[k + 1].x, by = path[k + 1].y;
            int d = dirs[k];
            int fx = ax + (int)(14 * S);
            int fy = ay - d * (int)(30 * S);
            if (tt < 0.58f) {
                float u = tt / 0.58f;
                float e = u * u * (3.0f - 2.0f * u);
                mx = (int)(ax + (fx - ax) * e);
                my = (int)(ay + (fy - ay) * e);
                upto = k;
            } else {
                float u = (tt - 0.58f) / 0.42f;
                if (u > 1.0f) u = 1.0f;
                float e = u * u * (3.0f - 2.0f * u);
                mx = (int)(fx + (bx - fx) * e);
                my = (int)(fy + (by - fy) * e);
                upto = k + 1;
            }
        }
        float a = is_hint() ? 0.95f :
                  (is_hard() ? 0.76f : 1.0f) - (float)since / total * 0.45f;
        float lo = is_hard() ? 0.42f : 0.55f;
        if (a < lo) a = lo;
        update_trail_geometry(upto, 1);
        set_trail_opa((int)(a * 16));
        for (int i = 0; i < ROUNDS; i++) {
            if (is_hint() && i < upto) {
                img_center(g_arrow[i],
                           dirs[i] < 0 ? &mq_arrow_up_dsc : &mq_arrow_down_dsc,
                           path[i + 1].x, path[i + 1].y);
            } else hide_img(g_arrow[i]);
        }
        img_center(g_mosq, MOSQ_DSC[mtype], mx, my);
    } else if (state == ST_INPUT || state == ST_MISSWAIT || state == ST_CLEAR || state == ST_RETRY) {
        int n = rounds_now();
        update_trail_geometry(n, cursor + 1);
        int trail_gone = (state == ST_INPUT && !tut &&
                          (int)(now - t_answer) >= trail_sec() * 1000);
        int q;
        if (trail_gone) {
            q = 0;
        } else if (is_hard()) {
            int period = is_night() ? 1100 : 1500;
            float breath = (sinf((float)now / period * 6.2831853f) + 1.0f) * 0.5f;
            float lo = is_night() ? 0.04f : 0.10f;
            float hi = is_night() ? 0.70f : 0.82f;
            q = (int)((lo + breath * (hi - lo)) * 16);
        } else {
            float age_s = (float)(now - t_answer) / 1000.0f;
            float a = 0.88f - age_s * 0.06f;
            if (a < 0.46f) a = 0.46f;
            q = (int)(a * 16);
        }
        set_trail_opa(q);
        /* 前三关（及试拍）箭头作答开头闪现 → 消散 */
        int aq = 0;
        if (state == ST_INPUT && is_hint() && !trail_gone) {
            int hold_ms = tut ? 2600 : 800 - (level - 1) * 150;
            int age_ms = (int)(now - t_start);
            aq = age_ms < hold_ms ? 15 :
                 (int)(15 * (1 - (age_ms - hold_ms) / 500.0f));
            if (aq < 0) aq = 0;
        }
        for (int i = 0; i < ROUNDS; i++) {
            if (state == ST_INPUT && i >= cursor && i < n && aq > 0) {
                img_center(g_arrow[i],
                           dirs[i] < 0 ? &mq_arrow_up_dsc : &mq_arrow_down_dsc,
                           path[i + 1].x, path[i + 1].y);
            } else hide_img(g_arrow[i]);
        }
        if (state == ST_INPUT) {
            img_center(g_mosq, MOSQ_DSC[mtype], path[n].x, path[n].y);
        } else hide_img(g_mosq);
    } else if (state == ST_BITE) {
        int age = (int)(now - t_phase);
        float k = age / 380.0f;
        if (k > 1) k = 1;
        float e = k * k * (3 - 2 * k);
        int n = rounds_now();
        int sx = path[n].x, sy = path[n].y;
        int tx = BUMPS_X[bite_target], ty = ARM_Y - 2;
        img_center(g_mosq, MOSQ_DSC[mtype],
                   (int)(sx + (tx - sx) * e), (int)(sy + (ty - sy) * e));
        for (int i = 0; i < ROUNDS; i++) hide_img(g_arrow[i]);
        set_trail_opa(0);
    } else if (state == ST_OVER) {
        img_set_src(g_over, &mq_over_dsc);
        hide_img(g_mosq);
        for (int i = 0; i < ROUNDS; i++) hide_img(g_arrow[i]);
        set_trail_opa(0);
        set_text_cached(g_lbl_bonus, "", &s_last_bonus);
        set_text_cached(g_lbl_over_info,
                        fmt("Reached LV %d · Best x%d", level, g_best), &s_last_over);
        set_text_cached(g_lbl_over_rank,
                        fmt("Rank: %s · %d Slaps",
                            RANK_NAME[rank_idx(g_best_level)], g_total_kills),
                        &s_last_over_rank);
        set_text_cached(g_lbl_over_tip, "OK to play again", &s_last_over_tip);
        return;
    }

    /* 炸墨 3 帧 */
    static int last_burst_frame = -1;
    int bf = -1;
    if (burst_active) {
        int age = (int)(now - t_phase);
        if (age > 850 || state != ST_CLEAR) {
            burst_active = 0;
        } else {
            bf = age * 3 / 850;
            if (bf > 2) bf = 2;
        }
    }
    if (bf != last_burst_frame) {
        last_burst_frame = bf;
        img_set_src(g_burst, bf < 0 ? &tiny_dsc : BURST_DSC[bf]);
    }

    /* HUD 与底栏（游戏态显示；封面/结束态被全屏图盖住） */
    img_set_src(g_over, &tiny_dsc);
    set_text_cached(g_lbl_lv, tut ? "Trial" : fmt("LV %d", level), &s_last_lv);
    const char *badge = tut ? "TRIAL" :
                        (is_night() ? "NIGHT" : (is_hard() ? "FADE" :
                        (is_hint() ? "HINT" : "TRACE")));
    set_text_cached(g_lbl_badge, badge, &s_last_badge);
    static int badge_col = -1, msg_col = -1, hud_dot_col[3] = { -1, -1, -1 };
    set_label_color_cached(g_lbl_badge, (tut || is_hint()) ? C_GREEN : C_RED, &badge_col);
    set_text_cached(g_lbl_combo, fmt("x%d", combo), &s_last_combo);
    for (int i = 0; i < 3; i++) {
        int want = i < bumps ? (int)lv_color_to_u16(C_RED) : -1;
        if (want == hud_dot_col[i]) continue;
        hud_dot_col[i] = want;
        if (want >= 0) {
            lv_obj_set_style_bg_color(g_hud_dot[i], C_RED, 0);
            lv_obj_set_style_bg_opa(g_hud_dot[i], LV_OPA_COVER, 0);
        } else {
            lv_obj_set_style_bg_opa(g_hud_dot[i], LV_OPA_0, 0);
        }
    }

    const char *msg = "Swat it before incense ends";
    const char *sub = "↑ UP   ↓ DOWN   Incense = timer";
    int urgent = 0;
    if (state == ST_SHOW) {
        if (tut) {
            msg = "Trial · Watch how it flies";
            sub = "Arrows flash first · remember them";
        } else {
            msg = is_hint() ? "Watch · learn the arrows" :
                  (is_hard() ? "Watch · ink fades in and out" : "Watch · learn the ink trail");
            sub = fmt("%s · Trail %d s", TYPE_NAME[mtype], trail_sec());
        }
    } else if (state == ST_INPUT) {
        if (tut) {
            msg = cursor == 0 ? "Now press ↑ / ↓" : "One more · final tap bursts";
            sub = "No timer in trial · follow arrows";
        } else {
            int left_x10 = coil_total_x10() - (int)((now - t_answer) / 100);
            if (left_x10 < 0) left_x10 = 0;
            urgent = left_x10 < 25;
            int trail_gone = (int)(now - t_answer) >= trail_sec() * 1000;
            msg = urgent ? "Incense almost out · ↑ / ↓" :
                  (trail_gone ? "Trail gone · ↑ / ↓" : "Match the trail with ↑ / ↓");
        }
    } else if (state == ST_BITE || state == ST_MISSWAIT) {
        msg = "Missed · one red bump!";
    } else if (state == ST_RETRY) {
        msg = "No penalty · watch again";
        sub = "No timer in trial · follow arrows";
    } else if (state == ST_CLEAR) {
        if (tut) {
            msg = "Trial done · Let's play!";
            sub = "5 steps · 3 lives · incense timer";
        } else {
            msg = "Perfect 5 · Next level";
        }
    }
    set_text_cached(g_lbl_msg, msg, &s_last_msg);
    set_text_cached(g_lbl_sub, sub, &s_last_sub);
    set_label_color_cached(g_lbl_msg,
                           ((state == ST_BITE || state == ST_MISSWAIT ||
                             state == ST_RETRY) || urgent) ? C_RED : C_INK,
                           &msg_col);
}

/* ===================== 按键分发 ===================== */
static uint32_t g_last_key_ms = 0;
static bsp_btn_t g_last_key_btn = (bsp_btn_t)-1;

static void handle_btn(bsp_btn_t btn, bsp_btn_ev_t ev) {
    /* 长按 OK 随时回主界面（BSP_BTN_LONG 为长按开始，后续不会补发 CLICK） */
    if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK && state != ST_COVER) {
        back_to_cover();
        return;
    }
    if (ev != BSP_BTN_CLICK) return;
    uint32_t t = now_ms();
    if (btn == g_last_key_btn && (uint32_t)(t - g_last_key_ms) < KEY_DEBOUNCE_MS) return;
    g_last_key_btn = btn;
    g_last_key_ms = t;

    if (state == ST_COVER) {
        if (btn == BSP_BTN_UP) {
            cover_sel = (cover_sel + 3) % 4;
            mosquito_audio_sfx(MQ_SFX_KEY);
        } else if (btn == BSP_BTN_DOWN) {
            cover_sel = (cover_sel + 1) % 4;
            mosquito_audio_sfx(MQ_SFX_KEY);
        } else if (btn == BSP_BTN_OK) {
            cover_ok();
        }
        return;
    }
    if (state == ST_BOARD) {
        if (btn == BSP_BTN_OK || btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            state = ST_COVER;
            cover_sel = 0;
            mosquito_audio_sfx(MQ_SFX_KEY);
        }
        return;
    }
    if (state == ST_OVER) {
        if (btn == BSP_BTN_OK) start_game();
        return;
    }
    if (state == ST_SHOW) return;   /* 演示阶段只观看，不误触 */
    if (btn == BSP_BTN_UP)        input_dir(-1, t);
    else if (btn == BSP_BTN_DOWN) input_dir(+1, t);
    /* 作答期 OK 不参与方向输入，与试玩版一致 */
}

void mosquito_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    if (!s_btn_q) return;
    btn_ev_t e = { btn, ev };
    xQueueSend(s_btn_q, &e, 0);
}

/* ===================== 主任务 ===================== */
#define LOOP_MS 20
static void mosquito_task(void *arg) {
    (void)arg;
    for (;;) {
        btn_ev_t e;
        if (bsp_lvgl_lock(200)) {
            while (xQueueReceive(s_btn_q, &e, 0) == pdTRUE) {
                handle_btn(e.btn, e.ev);
            }
            step(now_ms());
            bsp_lvgl_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(LOOP_MS));
    }
}

/* ===================== 入口 ===================== */
void mosquito_app_start(void) {
    s_btn_q = xQueueCreate(16, sizeof(btn_ev_t));
    g_rng = now_ms() ^ 0x9e3779b9u;
    save_load();
    mosq_idx = (int)(rnd_u32() % 4);
    cover_sel = 0;
    state = ST_COVER;

    if (bsp_lvgl_lock(1000)) {
        build_ui();
        step(now_ms());
        bsp_lvgl_unlock();
    }
    mosquito_audio_start();
    mosquito_audio_set_volume(g_vol);
    xTaskCreate(mosquito_task, "mosquito", 8192, NULL, 5, NULL);
}
