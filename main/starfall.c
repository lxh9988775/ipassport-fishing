/*
 * starfall.c —— 《星陨 STARFALL》关卡版固件（横屏）
 *
 * 玩法：五关任务 + 三档难度 + 倒计时 + 时间即资源(OK脉冲耗2.5s) + 关间成长。
 * 渲染：裸 framebuffer（uint16 RGB565，屏幕字节序）→ esp_lcd_panel_draw_bitmap。
 *   横屏：bsp_display_init 后调 esp_lcd_panel_swap_xy(panel,true)，逻辑坐标 320x240。
 *   分段：WIN_H=80，320*80*2=51.2KB，符合无 PSRAM 的 C3。
 *   DMA：单缓冲必须等 on_color_trans_done 回调，避免段间串位（已真机验证方案）。
 * 输入：三键电压轮询。上/下=沿屏幕纵向走位，OK=开始/确认/脉冲。自动射击。
 * 字库：自带 5x7 点阵英文字库，HUD 全英文数字，不依赖中文字体。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_pins.h"
#include "starfall.h"
#include "starfall_cjk.h"   /* 自动生成：tools/gen_starfall_font.py，12x12 中文点阵 */

static const char *TAG = "starfall";

/* 横屏逻辑分辨率（物理 240x320，ROTATION_90 后按 320x240 绘制） */
#define SCR_W 320
#define SCR_H 240
#define WIN_H 80
#define PULSE_TIME 2.5f

/* 方向：4 种横屏 MADCTL 组合。真机握持方向以"按键在下沿"为准，
 * 与社区"上键在右手边"不同，故提供自检页让用户选定。
 * 索引 0..3 存 NVS "dir"；启动自检页按 OK 循环切换，看到正立即为正确值。
 * 组 0 = 仅 swap_xy（旧版，真机是镜像/倒置的 bug 版）
 * 组 1 = swap_xy + mirror_y（ROTATION_90）
 * 组 2 = swap_xy + mirror_x（ROTATION_270）
 * 组 3 = swap_xy + mirror_x + mirror_y（180°转置）
 * 预览脚本 preview_starfall_v2_firmware.py 同源读取当前值。 */
typedef struct { bool swap_xy, mirror_x, mirror_y; const char *label; } DirCfg;
static const DirCfg DIRS[4] = {
    {true,  false, false, "S only"},
    {true,  false, true,  "S+MY"},
    {true,  true,  false, "S+MX"},
    {true,  true,  true,  "S+MX+MY"},
};
static int G_dir = 1;       /* 默认 ROTATION_90，自检页可改 */
static int G_dirlock = 0;   /* 1=用户已在真机锁定方向，开机跳过自检 */

/* ---------- 颜色：C565 已含 ST7789 字节交换 ---------- */
static inline uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v << 8) | (v >> 8));
}
static uint16_t CY, MG, GD, GR, WH, DIM, VT, RD;

/* ---------- framebuffer + DMA 同步 ---------- */
static uint16_t *fb;
static int fb_y0 = 0;
static SemaphoreHandle_t s_xfer_done;
static bool IRAM_ATTR on_xfer_done(esp_lcd_panel_io_handle_t io,
                                   esp_lcd_panel_io_event_data_t *edata, void *ctx) {
    (void)io; (void)edata; (void)ctx;
    BaseType_t yield = pdFALSE;
    if (s_xfer_done) xSemaphoreGiveFromISR(s_xfer_done, &yield);
    return (yield == pdTRUE);
}
static inline void px(int x, int y, uint16_t c) {
    y -= fb_y0;
    if (x < 0 || x >= SCR_W || y < 0 || y >= WIN_H) return;
    fb[y * SCR_W + x] = c;
}
static void fill_rect(int x, int y, int w, int h, uint16_t c) {
    y -= fb_y0;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > WIN_H) h = WIN_H - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        uint16_t *row = fb + (y + j) * SCR_W + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}
static void fill_screen(uint16_t c) {
    for (int i = 0; i < SCR_W * WIN_H; i++) fb[i] = c;
}
static void hline(int x, int y, int w, uint16_t c) { fill_rect(x, y, w, 1, c); }

/* ---------- 5x7 点阵字库 ---------- */
static const uint8_t FONT[64][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00},{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40},
};
#define FONT_N ((int)(sizeof(FONT)/sizeof(FONT[0])))
static int glyph(char ch, int x, int y, uint16_t c, int scale) {
    int idx = -1;
    if (ch >= ' ' && ch <= '_') idx = ch - ' ';
    if (idx < 0 || idx >= FONT_N) return 6 * scale;
    const uint8_t *g = FONT[idx];
    for (int col = 0; col < 5; col++)
        for (int bit = 0; bit < 7; bit++)
            if (g[col] & (1 << bit)) fill_rect(x + col * scale, y + bit * scale, scale, scale, c);
    return 6 * scale;
}
/* 12x12 中文点阵：codepoint 查表，缺字画方框（不静默） */
static int cjk_glyph(uint16_t cp, int x, int y, uint16_t c, int scale) {
    for (int i = 0; i < CJK_N; i++) {
        if (CJK_GLYPHS[i].cp == cp) {
            const uint8_t *rows = CJK_GLYPHS[i].rows;
            for (int r = 0; r < 12; r++) {
                uint8_t hi = rows[r * 2], lo = rows[r * 2 + 1];
                for (int col = 0; col < 8; col++)
                    if (hi & (1 << (7 - col))) fill_rect(x + col * scale, y + r * scale, scale, scale, c);
                for (int col = 0; col < 4; col++)
                    if (lo & (1 << (7 - col))) fill_rect(x + (8 + col) * scale, y + r * scale, scale, scale, c);
            }
            return 13 * scale;
        }
    }
    fill_rect(x, y, 12 * scale, 12 * scale, c);   /* 缺字实心块，一眼可见 */
    return 13 * scale;
}
/* UTF-8 解码一个字符；返回字节数，cp 输出 codepoint */
static int u8_next(const char *p, uint16_t *cp) {
    unsigned char b = (unsigned char)p[0];
    if (b < 0x80) { *cp = b; return 1; }
    if ((b & 0xE0) == 0xC0) { *cp = ((uint16_t)(b & 0x1F) << 6) | ((unsigned char)p[1] & 0x3F); return 2; }
    if ((b & 0xF0) == 0xE0) { *cp = ((uint16_t)(b & 0x0F) << 12) | ((uint16_t)((unsigned char)p[1] & 0x3F) << 6) | ((unsigned char)p[2] & 0x3F); return 3; }
    *cp = b; return 1;
}
static void text(const char *s, int x, int y, uint16_t c, int scale) {
    int cx = x;
    for (const char *p = s; *p; ) {
        if (*p == '\n') { cx = x; y += 12 * scale; p++; continue; }
        uint16_t cp; int n = u8_next(p, &cp);
        if (cp < 128) cx += glyph((char)cp, cx, y, c, scale);
        else cx += cjk_glyph(cp, cx, y, c, scale);
        p += n;
    }
}
static int text_w(const char *s, int scale) {
    int w = 0;
    for (const char *p = s; *p; ) {
        uint16_t cp; int n = u8_next(p, &cp);
        w += (cp < 128) ? 6 * scale : 13 * scale;
        p += n;
    }
    return w ? w - scale : 0;
}
static void text_center(const char *s, int y, uint16_t c, int scale) {
    text(s, (SCR_W - text_w(s, scale)) / 2, y, c, scale);
}
static void itoa_s(int v, char *out) {
    if (v < 0) { out[0] = '-'; out++; v = -v; }
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    char tmp[12]; int n = 0;
    while (v > 0) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}
/* 时间显示：xx.x 秒 */
static void time_s(float t, char *out) {
    if (t < 0) t = 0;
    int sec = (int)t;
    int dec = (int)((t - sec) * 10);
    if (dec > 9) dec = 9;
    itoa_s(sec, out);
    char *p = out; while (*p) p++;
    *p++ = '.'; *p++ = (char)('0' + dec); *p = 0;
}

/* ---------- 关卡 / 难度配置 ---------- */
typedef enum { GOAL_CORE = 0, GOAL_ANCHOR, GOAL_KILL, GOAL_BOSS } GoalType;
typedef struct {
    GoalType goal; int need; int time; float rate;
    int sh, dr, we, an;   /* 生成权重(整数份) */
    const char *code; const char *name;
} LevelCfg;
static const LevelCfg LV[5] = {
    {GOAL_CORE,    8, 60, 1.25f, 80, 20,  0,  0, "L01", "碎片带"},
    {GOAL_ANCHOR,  3, 55, 1.15f,  0, 42, 24, 34, "L02", "引力区"},
    {GOAL_KILL,   20, 50, 1.75f, 20, 50, 30,  0, "L03", "残骸带"},
    {GOAL_CORE,   14, 50, 2.00f, 70, 20, 10,  0, "L04", "流星雨"},
    {GOAL_BOSS,    1, 75, 0.75f,  0, 70, 30,  0, "L05", "核心风暴"},
};
typedef struct {
    const char *name; float timeMul, spdMul, fireMul, scoreMul; int hp;
} DiffCfg;
static const DiffCfg DF[3] = {
    {"巡航", 1.25f, 0.78f, 0.72f, 0.8f, 4},
    {"风暴",  1.00f, 1.00f, 1.00f, 1.0f, 3},
    {"绝境",  0.85f, 1.28f, 1.45f, 1.5f, 2},
};
typedef enum { UP_FIRE = 0, UP_ENERGY, UP_ARMOR, UP_TIME } UpType;
static const char *UP_NAME[4] = {"火力+18%", "脉冲+25%", "护甲+1", "时间+8秒"};

/* ---------- 实体 ---------- */
typedef enum { SCR_DIRTEST = 0, SCR_TITLE, SCR_LVLSEL, SCR_PLAY, SCR_UPGRADE, SCR_OVER, SCR_RESULT } Screen;
typedef struct { float x, y, vx, vy, life, max, s; uint16_t c; } Part;
typedef struct {
    float x, y, vx, baseY, wob, t, fire;
    int kind, hp, max, r, sc, boss;
    uint16_t c;
} Enemy;
typedef struct { float x, y, vx; int dmg; uint16_t c; } Bullet;
typedef struct { float x, y, vx, vy; uint16_t c; } EBullet;
typedef struct { float x, y, vx; uint16_t c; } Core;

#define MAX_PART 180
#define MAX_ENEMY 20
#define MAX_BULLET 90
#define MAX_EBULLET 150
#define MAX_CORE 40
#define NSTAR 60

static Part parts[MAX_PART];       static int npart;
static Enemy enemies[MAX_ENEMY];   static int nenemy;
static Bullet bullets[MAX_BULLET]; static int nbullet;
static EBullet ebul[MAX_EBULLET];  static int nebul;
static Core cores[MAX_CORE];       static int ncore;

typedef struct {
    Screen screen;
    int diff, level, unlocked;
    int score, hi;
    float time, timeMax;
    int goal, kills, cores, anchorKilled, bossKilled;
    int combo, maxCombo; float comboT;
    int hp, maxHp;
    float px, py, inv, fireCD, energy, pulseCD, pulseFx;
    float rateBonus, energyBonus;
    int armor, extraTime;
    float shake, flash;
    char banner[24]; float bannerT;
    float spawnT;
    int upA, upB, upSel;    /* 关间二选一 */
    int menuSel;            /* 菜单选中项 */
    int rankNum;
    char fail[16];
} Game;
static Game G;

typedef struct { float x, y, s, v; } Star;
static Star stars[NSTAR];

/* ---------- NVS ---------- */
static void load_rec(void) {
    nvs_handle_t h; G.hi = 0; G.unlocked = 1; G_dir = 1;
    if (nvs_open("starfall", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "hi", &v) == ESP_OK && v > 0) G.hi = (int)v;
        v = 0;
        if (nvs_get_i32(h, "unlocked", &v) == ESP_OK && v > 0) G.unlocked = (int)v;
        if (G.unlocked < 1) G.unlocked = 1;
        if (G.unlocked > 5) G.unlocked = 5;
        v = 1;
        if (nvs_get_i32(h, "dir", &v) == ESP_OK && v >= 0 && v <= 3) G_dir = (int)v;
        v = 0;
        if (nvs_get_i32(h, "dirlock", &v) == ESP_OK && v == 1) G_dirlock = 1;
        nvs_close(h);
    }
}
static void save_rec(void) {
    nvs_handle_t h;
    if (nvs_open("starfall", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "hi", (int32_t)G.hi);
        nvs_set_i32(h, "unlocked", (int32_t)G.unlocked);
        nvs_set_i32(h, "dir", (int32_t)G_dir);
        nvs_set_i32(h, "dirlock", (int32_t)G_dirlock);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* 应用横屏方向（MADCTL）。自检页切换时实时调用。 */
static void set_dir(int d) {
    if (d < 0 || d > 3) d = 0;
    G_dir = d;
    esp_lcd_panel_handle_t panel = bsp_display_panel();
    esp_lcd_panel_swap_xy(panel, DIRS[d].swap_xy);
    esp_lcd_panel_mirror(panel, DIRS[d].mirror_x, DIRS[d].mirror_y);
    ESP_LOGI(TAG, "orientation dir=%d %s (swap=%d mx=%d my=%d)", d, DIRS[d].label,
             (int)DIRS[d].swap_xy, (int)DIRS[d].mirror_x, (int)DIRS[d].mirror_y);
}

static void burst(float x, float y, uint16_t c, int n, float spd) {
    for (int i = 0; i < n && npart < MAX_PART; i++) {
        float a = (float)rand() / RAND_MAX * 6.28318f;
        float v = (float)rand() / RAND_MAX * spd + 20;
        Part *p = &parts[npart++];
        p->x = x; p->y = y; p->vx = cosf(a) * v; p->vy = sinf(a) * v;
        p->life = (float)rand() / RAND_MAX * 0.4f + 0.3f; p->max = 0.7f;
        p->s = (float)rand() / RAND_MAX * 2 + 1; p->c = c;
    }
}

/* ---------- 关卡流程 ---------- */
static void spawn_banner(const char *s, float t) {
    snprintf(G.banner, sizeof(G.banner), "%s", s);
    G.bannerT = t;
}
static void spawn_enemy(int kind, float y) {
    if (nenemy >= MAX_ENEMY) return;
    Enemy *e = &enemies[nenemy++];
    float spd = DF[G.diff].spdMul;
    e->x = SCR_W + 18; e->baseY = y; e->y = y; e->vx = -40 * spd;
    e->wob = 0; e->t = (float)rand() / RAND_MAX * 6; e->fire = 1.2f; e->boss = 0;
    e->kind = kind;
    if (kind == 0) { e->hp = 1; e->vx = -46 * spd; e->sc = 10; e->c = GD; e->r = 10; }
    else if (kind == 1) { e->hp = 2; e->vx = -62 * spd; e->sc = 18; e->c = CY; e->r = 9; }
    else if (kind == 2) { e->hp = 2; e->vx = -54 * spd; e->sc = 22; e->c = MG; e->r = 9; e->wob = 30; }
    else if (kind == 3) { e->hp = 5; e->vx = -28 * spd; e->sc = 45; e->c = VT; e->r = 14; e->wob = 22; }
    else { e->hp = spd > 1.2f ? 48 : 42; e->vx = -13 * spd; e->sc = 320; e->c = RD; e->r = 24; e->boss = 1; e->fire = 0.7f; }
    e->max = e->hp;
}
static int choose_kind(void) {
    const LevelCfg *L = &LV[G.level];
    int total = L->sh + L->dr + L->we + L->an;
    int r = (int)((float)rand() / RAND_MAX * total);
    r -= L->sh; if (r < 0) return 0;
    r -= L->dr; if (r < 0) return 1;
    r -= L->we; if (r < 0) return 2;
    return 3;
}
static void start_level(int idx) {
    G.level = idx; G.screen = SCR_PLAY;
    G.goal = 0; G.kills = 0; G.cores = 0; G.anchorKilled = 0; G.bossKilled = 0;
    G.combo = 0; G.maxCombo = 0; G.comboT = 0;
    G.hp = DF[G.diff].hp + G.armor; G.maxHp = G.hp;
    G.timeMax = (float)LV[idx].time * DF[G.diff].timeMul + (float)G.extraTime;
    G.time = G.timeMax; G.extraTime = 0;
    G.px = 44; G.py = SCR_H / 2; G.inv = 0; G.fireCD = 0;
    G.energy = 100; G.pulseCD = 0; G.pulseFx = 0;
    G.shake = 0; G.flash = 0; G.spawnT = 0; G.bannerT = 0;
    npart = nenemy = nbullet = nebul = ncore = 0;
    char b[24];
    snprintf(b, sizeof(b), "%s %s", LV[idx].code, LV[idx].name);
    spawn_banner(b, 1.5f);
    if (LV[idx].goal == GOAL_BOSS) spawn_enemy(4, SCR_H / 2);
}
static void roll_upgrades(void) {
    G.upA = (int)((float)rand() / RAND_MAX * 4);
    G.upB = (G.upA + 1 + (int)((float)rand() / RAND_MAX * 3)) % 4;
    if (G.upB == G.upA) G.upB = (G.upA + 1) % 4;
    G.upSel = 0;
}
static void apply_upgrade(void) {
    int u = (G.upSel == 0) ? G.upA : G.upB;
    if (u == UP_FIRE) G.rateBonus += 0.18f;
    else if (u == UP_ENERGY) G.energyBonus += 0.25f;
    else if (u == UP_ARMOR) { G.armor++; G.maxHp++; G.hp = G.maxHp; }
    else G.extraTime += 8;
    start_level(G.level + 1);
}
/* 只结算评级与最高分；解锁只在通关时单独处理，避免失败也解锁下一关 */
static void save_score(void) {
    int t = (int)((float)G.score * DF[G.diff].scoreMul);
    G.rankNum = t >= 5200 ? 0 : t >= 3200 ? 1 : t >= 1800 ? 2 : 3;
    if (G.score > G.hi) G.hi = G.score;
    save_rec();
}
static void kill_enemy(int idx);   /* do_pulse / update 提前引用 */
static void complete_level(void) {
    if (G.screen != SCR_PLAY) return;
    G.score += (int)(G.time * 15.0f * DF[G.diff].scoreMul);
    int un = G.level + 2; if (un > G.unlocked) G.unlocked = un > 5 ? 5 : un;
    save_score();
    if (G.level >= 4) { G.screen = SCR_RESULT; return; }
    roll_upgrades();
    G.screen = SCR_UPGRADE;
}
static void fire(void) {
    if (G.fireCD > 0) return;
    float sp = 270 * (1 + G.rateBonus);
    if (nbullet < MAX_BULLET)
        /* Bullet 只有 5 个字段 {x,y,vx,dmg,c}；此前多写了一个 0，导致 dmg=0、c=1，
         * 子弹命中敌人减 0 血且几乎全黑 —— 真机"打不死敌人"的根因。 */
        bullets[nbullet++] = (Bullet){G.px + 9, G.py, sp, 1, CY};
    G.fireCD = 0.19f / (1 + G.rateBonus);
}
static void do_pulse(void) {
    if (PULSE_TIME > G.time || G.energy < 100 || G.pulseCD > 0) return;
    G.energy = 0; G.pulseCD = 1.1f; G.pulseFx = 0.42f;
    G.time -= PULSE_TIME; G.shake = 5;
    for (int i = nenemy - 1; i >= 0; i--) {
        Enemy *e = &enemies[i];
        float dx = e->x - G.px, dy = e->y - G.py;
        if (dx * dx + dy * dy < 96 * 96) {
            e->hp -= 3; e->x -= 14;
            if (e->hp <= 0) kill_enemy(i);   /* 倒序删除，索引不串位 */
        }
    }
    for (int i = 0; i < nebul; i++) {
        float dx = ebul[i].x - G.px, dy = ebul[i].y - G.py;
        if (dx * dx + dy * dy < 96 * 96) { ebul[i] = ebul[--nebul]; i--; }
    }
    burst(G.px, G.py, CY, 22, 110);
}
static void hit_player(void) {
    if (G.inv > 0) return;
    G.hp--; G.inv = 1.25f; G.shake = 7; G.flash = 0.22f; G.combo = 0;
    burst(G.px, G.py, MG, 18, 90);
    if (G.hp <= 0) { snprintf(G.fail, sizeof(G.fail), "飞船损毁"); save_score(); G.screen = SCR_OVER; }
}
/* ---------- 输入 ---------- */
static int cur_key(void) {
    int mv = bsp_button_read_mv();
    if (mv < 0 || mv >= 1900) return -1;
    if (mv < 150) return 0;
    if (mv < 447) return 1;
    return 2;
}
static int prev_key = -1;
static int ok_hold_ticks = 0;
static void dir_lock(void) {
    G_dirlock = 1;
    save_rec();
    G.screen = SCR_TITLE;
}
/* 标题页可随时重进方向自检：误锁方向后不必重新烧录 */
static void reopen_dirtest(void) {
    G_dirlock = 0;
    save_rec();
    G.screen = SCR_DIRTEST;
    ok_hold_ticks = 0;
}
static void poll_input(void) {
    int k = cur_key();
    int just = (k != prev_key && k >= 0) ? 1 : 0;
    /* 方向自检：按住 OK 累加，松开时判长短。短按切换方向，长按(≈1s)锁定。 */
    if (G.screen == SCR_DIRTEST) {
        if (k == 2) ok_hold_ticks++;
        if (just && k == 0) { set_dir((G_dir + 1) % 4); ok_hold_ticks = 0; }
        if (prev_key == 2 && k != 2) {   /* OK 松开 */
            if (ok_hold_ticks >= 30) dir_lock();
            else if (ok_hold_ticks > 0) set_dir((G_dir + 1) % 4);
            ok_hold_ticks = 0;
        }
        prev_key = k;
        return;
    }
    if (G.screen == SCR_TITLE) {
        if (just && k == 0) { G.menuSel--; if (G.menuSel < 0) G.menuSel = 3; }
        else if (just && k == 1) { G.menuSel++; if (G.menuSel > 3) G.menuSel = 0; }
        else if (just && k == 2) {
            if (G.menuSel == 3) reopen_dirtest();
            else { G.diff = G.menuSel; G.menuSel = 0; G.screen = SCR_LVLSEL; }
        }
    } else if (G.screen == SCR_LVLSEL) {
        if (just && k == 0) { G.menuSel--; if (G.menuSel < 0) G.menuSel = G.unlocked - 1; }
        else if (just && k == 1) { G.menuSel++; if (G.menuSel >= G.unlocked) G.menuSel = 0; }
        else if (just && k == 2) { start_level(G.menuSel); }
    } else if (G.screen == SCR_UPGRADE) {
        if (just && k == 0) G.upSel = 0;
        else if (just && k == 1) G.upSel = 1;
        else if (just && k == 2) apply_upgrade();
    } else if (G.screen == SCR_OVER) {
        if (just && k == 0) G.screen = SCR_TITLE;
        else if (just && k == 2) start_level(G.level);
    } else if (G.screen == SCR_RESULT) {
        if (just && k == 2) G.screen = SCR_TITLE;
    } else { /* PLAY */
        float step = 142.0f / 30.0f;
        if (k == 0) G.py -= step;
        if (k == 1) G.py += step;
        if (G.py < 22) G.py = 22;
        if (G.py > SCR_H - 25) G.py = SCR_H - 25;
        if (just && k == 2) do_pulse();
    }
    prev_key = k;
}

/* ---------- 更新 ---------- */
static void kill_enemy(int idx) {
    Enemy *e = &enemies[idx];
    G.kills++; G.combo++; G.comboT = 2.6f;
    if (G.combo > G.maxCombo) G.maxCombo = G.combo;
    float mult = 1 + (G.combo < 25 ? G.combo * 0.08f : 2.0f);
    G.score += (int)(e->sc * mult * DF[G.diff].scoreMul);
    burst(e->x, e->y, e->c, e->boss ? 36 : 12, e->boss ? 110 : 70);
    if (e->kind == 0 || e->kind == 2) {
        if (ncore < MAX_CORE) cores[ncore++] = (Core){e->x, e->y, -32, GD};
    }
    if (e->kind == 3) G.anchorKilled++;
    if (e->boss) G.bossKilled = 1;
    G.shake = e->boss ? 10 : 2;
    enemies[idx] = enemies[--nenemy];
}
static void update(float dt) {
    for (int i = 0; i < NSTAR; i++) {
        stars[i].x -= stars[i].v * dt;
        if (stars[i].x < -3) { stars[i].x = SCR_W + 3; stars[i].y = (float)rand() / RAND_MAX * SCR_H; }
    }
    if (G.shake > 0) G.shake -= dt * 18;
    if (G.flash > 0) G.flash -= dt;
    if (G.bannerT > 0) G.bannerT -= dt;
    if (G.screen != SCR_PLAY) return;

    if (G.inv > 0) G.inv -= dt;
    if (G.fireCD > 0) G.fireCD -= dt;
    if (G.pulseCD > 0) G.pulseCD -= dt;
    if (G.pulseFx > 0) G.pulseFx -= dt;
    G.energy += 24 * (1 + G.energyBonus) * dt;
    if (G.energy > 100) G.energy = 100;
    if (G.combo > 0) { G.comboT -= dt; if (G.comboT <= 0) G.combo = 0; }
    G.time -= dt;
    if (G.time <= 0) { G.time = 0; snprintf(G.fail, sizeof(G.fail), "时间耗尽"); save_score(); G.screen = SCR_OVER; return; }

    fire();
    const LevelCfg *L = &LV[G.level];
    const DiffCfg *D = &DF[G.diff];
    G.spawnT += dt;
    float interval = 1.0f / (L->rate * D->spdMul);
    if (G.spawnT >= interval) {
        G.spawnT = 0;
        if (!(L->goal == GOAL_BOSS && nenemy >= 5)) spawn_enemy(choose_kind(), 18 + (float)rand() / RAND_MAX * (SCR_H - 36));
    }

    for (int i = 0; i < nbullet; i++) bullets[i].x += bullets[i].vx * dt;
    for (int i = nbullet - 1; i >= 0; i--) if (bullets[i].x > SCR_W + 12) bullets[i] = bullets[--nbullet];

    for (int i = 0; i < nenemy; i++) {
        Enemy *e = &enemies[i];
        e->t += dt; e->x += e->vx * dt;
        if (e->wob) e->y = e->baseY + sinf(e->t * 1.7f) * e->wob;
        if (e->boss && e->x > 250) e->x = 250;
        e->fire -= dt;
        if (e->fire <= 0 && e->x < SCR_W - 10 && e->x > 60) {
            if (e->boss && e->hp < e->max * 0.35f) {
                for (int k = -2; k <= 2; k++) if (nebul < MAX_EBULLET)
                    ebul[nebul++] = (EBullet){e->x, e->y, -95, k * 36, RD};
                e->fire = 0.45f;
            } else if (e->boss) {
                for (int m = -1; m <= 1; m++) if (nebul < MAX_EBULLET)
                    ebul[nebul++] = (EBullet){e->x, e->y, -80, m * 48, MG};
                e->fire = 0.8f;
            } else if (e->kind == 3) {
                if (nebul < MAX_EBULLET) ebul[nebul++] = (EBullet){e->x, e->y, -92, (G.py - e->y) * 0.28f, VT};
                e->fire = 1.5f * D->fireMul;
            } else if (e->kind == 2) {
                if (nebul < MAX_EBULLET) ebul[nebul++] = (EBullet){e->x, e->y, -115, (G.py - e->y) * 0.32f, MG};
                e->fire = 1.8f * D->fireMul;
            } else if (e->kind == 1) {
                if (nebul < MAX_EBULLET) ebul[nebul++] = (EBullet){e->x, e->y, -100, 0, CY};
                e->fire = 2.1f * D->fireMul;
            } else e->fire = 3;
        }
    }
    for (int i = nenemy - 1; i >= 0; i--) if (enemies[i].x < -26) enemies[i] = enemies[--nenemy];

    for (int i = 0; i < nebul; i++) { ebul[i].x += ebul[i].vx * dt; ebul[i].y += ebul[i].vy * dt; }
    for (int i = nebul - 1; i >= 0; i--)
        if (ebul[i].x < -10 || ebul[i].y < 0 || ebul[i].y > SCR_H) ebul[i] = ebul[--nebul];

    for (int i = nbullet - 1; i >= 0; i--) {
        Bullet *b = &bullets[i];
        int hit = 0;
        for (int j = 0; j < nenemy; j++) {
            Enemy *e = &enemies[j];
            float dx = b->x - e->x, dy = b->y - e->y;
            if (dx * dx + dy * dy < (e->r + 3) * (e->r + 3)) {
                e->hp -= b->dmg; burst(b->x, b->y, e->c, 4, 45);
                if (e->hp <= 0) kill_enemy(j);
                hit = 1; break;
            }
        }
        if (hit) bullets[i] = bullets[--nbullet];
    }

    for (int i = nebul - 1; i >= 0; i--) {
        float dx = ebul[i].x - G.px, dy = ebul[i].y - G.py;
        if (dx * dx + dy * dy < 105) { ebul[i] = ebul[--nebul]; hit_player(); }
    }
    for (int i = nenemy - 1; i >= 0; i--) {
        Enemy *e = &enemies[i];
        float dx = e->x - G.px, dy = e->y - G.py;
        if (dx * dx + dy * dy < (e->r + 7) * (e->r + 7)) {
            burst(e->x, e->y, MG, 14, 80); enemies[i] = enemies[--nenemy]; hit_player();
        }
    }

    for (int i = ncore - 1; i >= 0; i--) {
        Core *c = &cores[i]; c->x += c->vx * dt;
        float dx = c->x - G.px, dy = c->y - G.py;
        if (dx * dx + dy * dy < 230) {
            G.cores++; G.score += (int)(15 * D->scoreMul);
            burst(c->x, c->y, GD, 8, 55); cores[i] = cores[--ncore];
        } else if (c->x < -8) cores[i] = cores[--ncore];
    }

    for (int i = npart - 1; i >= 0; i--) {
        Part *p = &parts[i];
        p->x += p->vx * dt; p->y += p->vy * dt; p->vx *= 0.96f; p->vy *= 0.96f; p->life -= dt;
        if (p->life <= 0) parts[i] = parts[--npart];
    }

    if (L->goal == GOAL_CORE) G.goal = G.cores;
    else if (L->goal == GOAL_ANCHOR) G.goal = G.anchorKilled;
    else if (L->goal == GOAL_KILL) G.goal = G.kills;
    else G.goal = G.bossKilled;
    if (G.goal >= L->need) complete_level();
}

/* ---------- 绘制 ---------- */
static void draw_ship(void) {
    if (G.inv > 0 && ((int)(G.inv * 12) % 2 == 0)) return;
    int x = (int)G.px, y = (int)G.py;
    for (int yy = -9; yy <= 9; yy++) {
        int w = 9 - abs(yy);
        if (w < 0) w = 0;
        hline(x - w, y + yy, w * 2 + 1, CY);
    }
    fill_rect(x - 1, y - 2, 7, 4, WH);
    fill_rect(x - 12, y - 3, 4, 2, ((int)(esp_timer_get_time() / 100000) % 2) ? MG : GD);
    fill_rect(x - 12, y + 1, 4, 2, ((int)(esp_timer_get_time() / 100000) % 2) ? GD : MG);
}
static void draw_enemy_shape(const Enemy *e) {
    int x = (int)e->x, y = (int)e->y;
    if (e->kind == 0) { /* 陨石：不规则五边形 */
        hline(x - 4, y - 7, 8, e->c); hline(x - 8, y - 3, 16, e->c);
        hline(x - 10, y + 2, 20, e->c); hline(x - 6, y + 7, 12, e->c);
        fill_rect(x - 2, y - 2, 4, 4, GD);
    } else if (e->kind == 1) { /* 侦察机：朝左箭 */
        for (int r = -8; r <= 8; r++) { int w = 8 - abs(r); hline(x - w, y + r, w * 2 + 1, e->c); }
        fill_rect(x + 2, y - 2, 4, 4, WH);
    } else if (e->kind == 2) { /* 蛇形机：菱形 */
        for (int r = -9; r <= 9; r++) { int w = 9 - abs(r); hline(x - w, y + r, w * 2 + 1, e->c); }
        fill_rect(x - 2, y - 2, 4, 4, WH);
    } else if (e->kind == 3) { /* 引力锚：大菱形 */
        for (int r = -13; r <= 13; r++) { int w = 13 - abs(r); hline(x - w, y + r, w * 2 + 1, e->c); }
        fill_rect(x - 3, y - 3, 6, 6, WH);
    } else { /* Boss */
        for (int r = -18; r <= 18; r++) { px(x - 24, y + r, e->c); px(x + 24, y + r, e->c); }
        fill_rect(x - 24, y - 18, 48, 2, e->c); fill_rect(x - 24, y + 18, 48, 2, e->c);
        fill_rect(x - 11, y - 7, 22, 14, e->c); fill_rect(x - 3, y - 3, 6, 6, GD);
        fill_rect(x - 24, y - 26, 48, 4, C565(64, 16, 32));
        fill_rect(x - 24, y - 26, (int)(48 * (float)e->hp / e->max), 4, e->c);
        /* 阶段提示：血低于 35% 内芯变红 */
        if (e->hp < e->max * 0.35f) fill_rect(x - 5, y - 5, 10, 10, RD);
    }
}
static void draw_hud(void) {
    const LevelCfg *L = &LV[G.level];
    fill_rect(0, 0, SCR_W, 28, C565(7, 11, 26));
    char b[24];
    text(L->code, 6, 5, L->goal == GOAL_BOSS ? RD : CY, 1);
    text(L->name, 6, 16, WH, 1);
    text("时间 ", 118, 5, G.time < 10 ? RD : WH, 1);
    time_s(G.time, b); text(b, 154, 5, G.time < 10 ? RD : GD, 1);
    fill_rect(118, 17, 90, 6, C565(26, 36, 68));
    fill_rect(118, 17, (int)(90 * G.time / G.timeMax), 6, G.time < 10 ? RD : CY);
    const char *gn = L->goal == GOAL_CORE ? "星核" : L->goal == GOAL_ANCHOR ? "锚" :
                     L->goal == GOAL_KILL ? "击落" : "首领";
    text(gn, 218, 5, GD, 1); itoa_s(G.goal, b); text(b, 254, 5, GD, 1);
    text("/", 268, 5, DIM, 1); itoa_s(L->need, b); text(b, 276, 5, GD, 1);
    text("分数 ", 218, 17, WH, 1); itoa_s(G.score, b); text(b, 254, 17, WH, 1);
    if (G.combo > 1) {
        text("x", 118, 30, MG, 2); itoa_s(G.combo, b); text(b, 130, 30, MG, 2);
    }
    fill_rect(0, SCR_H - 24, SCR_W, 24, C565(7, 11, 26));
    for (int i = 0; i < G.maxHp; i++) fill_rect(8 + i * 12, SCR_H - 17, 9, 8, i < G.hp ? GR : C565(40, 48, 74));
    text("脉冲", 72, SCR_H - 17, G.energy >= 100 ? MG : DIM, 1);
    fill_rect(110, SCR_H - 17, 100, 7, C565(26, 36, 68));
    fill_rect(110, SCR_H - 17, (int)(100 * G.energy / 100), 7, G.energy >= 100 ? MG : CY);
    text(G.energy >= 100 ? "就绪 -2.5秒" : "充能中", 220, SCR_H - 17, G.energy >= 100 ? MG : DIM, 1);
    /* 难度已在标题页选定，底栏留给脉冲状态，不再放难度名（中文12px会出界） */
}
static void draw_menu_bg(void) {
    fill_screen(C565(7, 11, 26));
    for (int i = 0; i < NSTAR; i++) px((int)stars[i].x, (int)stars[i].y, C565(160, 200, 255));
}
/* 方向自检页：角标 + 大字，用户按 OK 在 4 种方向间切换，
 * 看到"TOP"在上、字样正立即为正确方向，停在那个数字上。 */
static void draw_dirtest(void) {
    draw_menu_bg();
    /* 四角标记：左上青、右上红、左下绿、右下黄 —— 便于判断旋转/镜像 */
    fill_rect(6, 6, 18, 18, CY);
    fill_rect(SCR_W - 24, 6, 18, 18, RD);
    fill_rect(6, SCR_H - 24, 18, 18, GR);
    fill_rect(SCR_W - 24, SCR_H - 24, 18, 18, GD);
    text_center("方向自检", 30, WH, 2);
    text_center("上方", 60, CY, 3);          /* 正立时 TOP 在上且可读 */
    text_center("下方", 176, MG, 2);      /* 正立时 BOTTOM 在下 */
    char b[24];
    snprintf(b, sizeof(b), "DIR %d/3  %s", G_dir, DIRS[G_dir].label);
    text_center(b, 108, GD, 2);
    text_center("短按OK=切换方向", 138, WH, 1);
    text_center("长按OK=锁定并进入游戏", 158, GR, 1);
    text_center("看到上方二字正立即为正确方向", 206, C565(126,144,184), 1);
}

static void draw_title(void) {
    draw_menu_bg();
    text_center("星陨", 30, CY, 3);
    text_center("关卡远征", 70, MG, 1);
    text("选择", 130, 92, DIM, 1);
    /* 3 档难度 + 第 4 项「方向设置」：误锁方向可随时重进自检 */
    for (int d = 0; d < 4; d++) {
        int x = 6 + d * 79;
        uint16_t c = (d == G.menuSel) ? GD : DIM;
        fill_rect(x, 106, 76, 22, d == G.menuSel ? C565(40, 34, 10) : C565(14, 22, 48));
        for (int yy = 106; yy < 128; yy++) { px(x, yy, c); px(x + 75, yy, c); }
        hline(x, 106, 76, c); hline(x, 127, 76, c);
        const char *lb = (d == 3) ? "方向设置" : DF[d].name;
        int w = text_w(lb, 1);
        text(lb, x + (76 - w) / 2, 112, c, 1);
    }
    text_center("上下选择  OK确认", 146, WH, 1);
    char b[24]; text("最高 ", 90, 180, GD, 1); itoa_s(G.hi, b); text(b, 126, 180, GD, 1);
    text_center("五关任务  三档难度", 208, C565(126, 144, 184), 1);
}
static void draw_lvlsel(void) {
    draw_menu_bg();
    text_center("选择关卡", 20, CY, 2);
    for (int i = 0; i < 5; i++) {
        int y = 52 + i * 28;
        int locked = (i + 1) > G.unlocked;
        uint16_t c = locked ? C565(68, 80, 110) : (i == G.menuSel ? GD : WH);
        if (i == G.menuSel) {
            fill_rect(36, y - 2, 248, 24, C565(26, 24, 10));
            for (int yy = y - 2; yy < y + 22; yy++) { px(36, yy, GD); px(283, yy, GD); }
            hline(36, y - 2, 248, GD); hline(36, y + 21, 248, GD);
        }
        text(LV[i].code, 44, y + 5, c, 1);
        text(LV[i].name, 84, y + 5, c, 1);
        char b[32];
        if (locked) text("未解锁", 216, y + 5, c, 1);
        else {
            snprintf(b, sizeof(b), "T%d", LV[i].time);
            text(b, 216, y + 5, c, 1);
        }
    }
    text_center("上下选关卡  OK开始", 206, WH, 1);
}
static void draw_upgrade(void) {
    draw_menu_bg();
    text_center("关卡完成", 30, CY, 2);
    char b[24]; text("分数 ", 100, 68, WH, 1); itoa_s(G.score, b); text(b, 136, 68, WH, 1);
    int picks[2] = {G.upA, G.upB};
    for (int i = 0; i < 2; i++) {
        int x = 28 + i * 142, y = 96;
        uint16_t c = (i == G.upSel) ? GD : DIM;
        fill_rect(x, y, 126, 92, (i == G.upSel) ? C565(40, 34, 10) : C565(14, 22, 48));
        for (int yy = y; yy < y + 92; yy++) { px(x, yy, c); px(x + 125, yy, c); }
        hline(x, y, 126, c); hline(x, y + 91, 126, c);
        itoa_s(i + 1, b); text(b, x + 8, y + 10, c, 2);
        int w = text_w(UP_NAME[picks[i]], 1);
        text(UP_NAME[picks[i]], x + (126 - w) / 2, y + 46, c, 1);
    }
    text_center("上下选强化  OK确认", 212, WH, 1);
}
static void draw_over(void) {
    draw_menu_bg();
    text_center("任务失败", 34, RD, 2);
    text_center(G.fail, 66, MG, 1);
    char b[24];
    text("分数 ", 100, 100, WH, 1); itoa_s(G.score, b); text(b, 136, 100, WH, 1);
    text("击落 ", 100, 122, WH, 1); itoa_s(G.kills, b); text(b, 136, 122, WH, 1);
    text("星核 ", 100, 144, WH, 1); itoa_s(G.cores, b); text(b, 136, 144, WH, 1);
    text("最高连击 x", 88, 166, WH, 1); itoa_s(G.maxCombo, b); text(b, 160, 166, WH, 1);
    text_center("OK重试  上键返回", 208, GD, 1);
}
static void draw_result(void) {
    draw_menu_bg();
    text_center("全部通关", 28, CY, 2);
    const char *rk = G.rankNum == 0 ? "S" : G.rankNum == 1 ? "A" : G.rankNum == 2 ? "B" : "C";
    text_center(rk, 62, GD, 5);
    char b[24]; text("分数 ", 100, 132, WH, 1); itoa_s(G.score, b); text(b, 136, 132, WH, 1);
    text("最高 ", 100, 154, GD, 1); itoa_s(G.hi, b); text(b, 136, 154, GD, 1);
    text_center("OK返回", 210, GD, 1);
}
static void render(void) {
    const LevelCfg *L = (G.level >= 0 && G.level < 5) ? &LV[G.level] : &LV[0];
    uint16_t bg = (G.screen == SCR_PLAY || G.screen == SCR_OVER || G.screen == SCR_UPGRADE)
                ? C565(7, 11, 26) : C565(7, 11, 26);
    fill_screen(bg);
    for (int i = 0; i < NSTAR; i++) px((int)stars[i].x, (int)stars[i].y, C565(160, 200, 255));
    /* 关卡配色：右侧淡色竖条（真实不透明色块，不做整屏半透明） */
    if (G.screen == SCR_PLAY) {
        for (int y = 0; y < SCR_H; y += 4)
            fill_rect(SCR_W - 6, y, 6, 1, L->goal == GOAL_BOSS ? RD : CY);
    }
    if (G.screen == SCR_PLAY || G.screen == SCR_OVER) {
        for (int i = 0; i < ncore; i++) {
            Core *c = &cores[i];
            fill_rect((int)c->x - 3, (int)c->y - 3, 6, 6, c->c);
        }
        for (int i = 0; i < nebul; i++) fill_rect((int)ebul[i].x - 2, (int)ebul[i].y - 2, 5, 5, ebul[i].c);
        for (int i = 0; i < nbullet; i++) fill_rect((int)bullets[i].x - 6, (int)bullets[i].y - 1, 12, 3, bullets[i].c);
        for (int i = 0; i < nenemy; i++) draw_enemy_shape(&enemies[i]);
        for (int i = 0; i < npart; i++) { Part *p = &parts[i]; if (p->life > 0) px((int)p->x, (int)p->y, p->c); }
        if (G.pulseFx > 0) {
            int r = (int)(96 * (1 - G.pulseFx / 0.42f));
            for (int a = 0; a < 48; a++) {
                float rad = (float)a / 48 * 6.28318f;
                px((int)G.px + (int)(cosf(rad) * r), (int)G.py + (int)(sinf(rad) * r), CY);
            }
        }
        if (G.screen == SCR_PLAY) draw_ship();
        if (G.screen == SCR_PLAY) draw_hud();
        if (G.bannerT > 0 && G.screen == SCR_PLAY) text_center(G.banner, 60, L->goal == GOAL_BOSS ? RD : CY, 2);
    }
    if (G.flash > 0) {
        uint16_t fl = C565(255, 46, 136);
        for (int y = 0; y < SCR_H; y += 4) fill_rect(0, y, SCR_W, 1, fl);
    }
    if (G.screen == SCR_DIRTEST) draw_dirtest();
    else if (G.screen == SCR_TITLE) draw_title();
    else if (G.screen == SCR_LVLSEL) draw_lvlsel();
    else if (G.screen == SCR_UPGRADE) draw_upgrade();
    else if (G.screen == SCR_OVER) draw_over();
    else if (G.screen == SCR_RESULT) draw_result();
}

/* ---------- 主任务 ---------- */
static void starfall_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "STARFALL LEVEL RUN start, fb=%p, %dx%d", fb, SCR_W, SCR_H);
    TickType_t last = xTaskGetTickCount();
    while (1) {
        poll_input();
        TickType_t now = xTaskGetTickCount();
        float dt = (float)(now - last) / configTICK_RATE_HZ;
        last = now;
        if (dt > 0.1f) dt = 0.1f;
        update(dt);
        esp_lcd_panel_handle_t panel = bsp_display_panel();
        for (int y0 = 0; y0 < SCR_H; y0 += WIN_H) {
            int rows = (y0 + WIN_H <= SCR_H) ? WIN_H : (SCR_H - y0);
            fb_y0 = y0;
            render();
            esp_lcd_panel_draw_bitmap(panel, 0, y0, SCR_W, y0 + rows, fb);
            if (s_xfer_done) xSemaphoreTake(s_xfer_done, pdMS_TO_TICKS(50));
        }
        vTaskDelay(pdMS_TO_TICKS(33));
    }
}

void starfall_start(void) {
    CY = C565(0, 229, 255);  MG = C565(255, 46, 136);
    GD = C565(255, 210, 63); GR = C565(57, 255, 136);
    WH = C565(234, 246, 255); DIM = C565(7, 11, 26);
    VT = C565(176, 107, 255); RD = C565(255, 90, 90);

    /* 先读 NVS（含 dir / dirlock），再按已选方向配 MADCTL */
    load_rec();
    set_dir(G_dir);

    s_xfer_done = xSemaphoreCreateBinary();
    if (!s_xfer_done) { ESP_LOGE(TAG, "xfer semaphore alloc failed"); return; }
    esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = on_xfer_done };
    esp_err_t e = esp_lcd_panel_io_register_event_callbacks(bsp_display_io(), &cbs, NULL);
    if (e != ESP_OK) { ESP_LOGE(TAG, "register callback failed: %s", esp_err_to_name(e)); return; }

    fb = (uint16_t *)heap_caps_malloc(SCR_W * WIN_H * 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!fb) { ESP_LOGE(TAG, "framebuffer(320x80) alloc failed"); return; }
    memset(fb, 0, SCR_W * WIN_H * 2);
    for (int i = 0; i < NSTAR; i++) {
        stars[i].x = (float)rand() / RAND_MAX * SCR_W;
        stars[i].y = (float)rand() / RAND_MAX * SCR_H;
        stars[i].s = (float)rand() / RAND_MAX * 1.8f + 0.4f;
        stars[i].v = (float)rand() / RAND_MAX * 20 + 7;
    }
    G.screen = G_dirlock ? SCR_TITLE : SCR_DIRTEST;
    G.menuSel = 0; G.diff = 1; G.level = 0;
    ESP_LOGI(TAG, "start screen=%s dirlock=%d dir=%d",
             G_dirlock ? "TITLE" : "DIRTEST", G_dirlock, G_dir);
    xTaskCreate(starfall_task, "starfall", 4608, NULL, 5, NULL);
}
