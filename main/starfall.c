/*
 * starfall.c —— 《星陨 STARFALL》全新独立霓虹街机游戏
 *
 * 与之前项目完全无关：不依赖 LVGL / 中文字库 / 兔子猫钓鱼任何素材。
 * 渲染：裸 framebuffer（uint16 RGB565，屏幕序）→ esp_lcd_panel_draw_bitmap。
 *   ST7789 走 SPI 要"大端"字节序：这里用 C565 直接产出屏幕序像素，
 *   不经 LVGL 的 swap_bytes，故颜色常量按字节交换后存储。
 * 输入：bsp_button_read_mv() 轮询电压，三键 = 上(左移)/下(右移)/OK(射击)。
 * 玩法：波次生存 + 弹幕躲避 + 连击 + 道具 + 每5波Boss + 刷分，1:1 对应试玩。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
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

static const char *TAG = "starfall";

#define SCR_W 240
#define SCR_H 320
/* 分段渲染窗口：C3 普通 RAM 仅约169KB，整屏 150KB 连续 DMA 块分配失败。
 * 改为 80 行窗口(37.5KB)，逐段渲染+刷屏，上层逻辑完全不变。 */
#define WIN_H 80

/* ---------- 颜色：直接产出屏幕序(uint16 写成 SPI 大端) ----------
 * 自然 RGB565 = (r>>3)<<11 | (g>>2)<<5 | (b>>3)
 * ST7789(SPI) 要先收高字节 → 内存里需交换高低字节。
 * 交换 16 位数：((v&0xFF)<<8)|(v>>8)。下面 C565 已含交换。 */
static inline uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v << 8) | (v >> 8));
}

/* 霓虹配色（对应试玩的 CY/MG/GD/GR/WH）*/
static uint16_t CY, MG, GD, GR, WH, DIM;

/* ---------- framebuffer（80 行分段窗口）---------- */
static uint16_t *fb;             /* 240*80*2 = 37.5KB，DMA 内部 RAM */
static int fb_y0 = 0;            /* 当前窗口对应的屏幕起始行 */

/* DMA 传输同步：单缓冲必须等上一次 SPI DMA 读完 fb，才能渲染下一段。
 * 否则异步 DMA 还在读旧 fb，新的 render() 已覆盖 → 段间串位(画面重复/雪花)。
 * 用传输完成回调 + 二值信号量精确等待，不增加内存。 */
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
/* 填满当前窗口（渲染每段前调用）*/
static void fill_screen(uint16_t c) {
    for (int i = 0; i < SCR_W * WIN_H; i++) fb[i] = c;
}

/* ---------- 5x7 点阵字库（英文/数字/符号），不依赖中文字体 ---------- */
/* 字符从空格(0x20)到下划线(0x5F)连续，只存 5 列，每列 1 字节(bit0..bit6 自上而下)。
 * 索引 = ch - ' '。注意：每个子数组必须正好 5 个元素。 */
static const uint8_t FONT[64][5] = {
    {0x00,0x00,0x00,0x00,0x00},/* space */
    {0x00,0x00,0x5F,0x00,0x00},/* ! */
    {0x00,0x07,0x00,0x07,0x00},/* " */
    {0x14,0x7F,0x14,0x7F,0x14},/* # */
    {0x24,0x2A,0x7F,0x2A,0x12},/* $ */
    {0x23,0x13,0x08,0x64,0x62},/* % */
    {0x36,0x49,0x55,0x22,0x50},/* & */
    {0x00,0x05,0x03,0x00,0x00},/* ' */
    {0x00,0x1C,0x22,0x41,0x00},/* ( */
    {0x00,0x41,0x22,0x1C,0x00},/* ) */
    {0x14,0x08,0x3E,0x08,0x14},/* * */
    {0x08,0x08,0x3E,0x08,0x08},/* + */
    {0x00,0x50,0x30,0x00,0x00},/* , */
    {0x08,0x08,0x08,0x08,0x08},/* - */
    {0x00,0x60,0x60,0x00,0x00},/* . */
    {0x20,0x10,0x08,0x04,0x02},/* / */
    {0x3E,0x51,0x49,0x45,0x3E},/* 0 */
    {0x00,0x42,0x7F,0x40,0x00},/* 1 */
    {0x42,0x61,0x51,0x49,0x46},/* 2 */
    {0x21,0x41,0x45,0x4B,0x31},/* 3 */
    {0x18,0x14,0x12,0x7F,0x10},/* 4 */
    {0x27,0x45,0x45,0x45,0x39},/* 5 */
    {0x3C,0x4A,0x49,0x49,0x30},/* 6 */
    {0x01,0x71,0x09,0x05,0x03},/* 7 */
    {0x36,0x49,0x49,0x49,0x36},/* 8 */
    {0x06,0x49,0x49,0x29,0x1E},/* 9 */
    {0x00,0x36,0x36,0x00,0x00},/* : */
    {0x00,0x56,0x36,0x00,0x00},/* ; */
    {0x08,0x14,0x22,0x41,0x00},/* < */
    {0x14,0x14,0x14,0x14,0x14},/* = */
    {0x00,0x41,0x22,0x14,0x08},/* > */
    {0x02,0x01,0x51,0x09,0x06},/* ? */
    {0x32,0x49,0x79,0x41,0x3E},/* @ */
    {0x7E,0x11,0x11,0x11,0x7E},/* A */
    {0x7F,0x49,0x49,0x49,0x36},/* B */
    {0x3E,0x41,0x41,0x41,0x22},/* C */
    {0x7F,0x41,0x41,0x22,0x1C},/* D */
    {0x7F,0x49,0x49,0x49,0x41},/* E */
    {0x7F,0x09,0x09,0x09,0x01},/* F */
    {0x3E,0x41,0x49,0x49,0x7A},/* G */
    {0x7F,0x08,0x08,0x08,0x7F},/* H */
    {0x00,0x41,0x7F,0x41,0x00},/* I */
    {0x20,0x40,0x41,0x3F,0x01},/* J */
    {0x7F,0x08,0x14,0x22,0x41},/* K */
    {0x7F,0x40,0x40,0x40,0x40},/* L */
    {0x7F,0x02,0x0C,0x02,0x7F},/* M */
    {0x7F,0x04,0x08,0x10,0x7F},/* N */
    {0x3E,0x41,0x41,0x41,0x3E},/* O */
    {0x7F,0x09,0x09,0x09,0x06},/* P */
    {0x3E,0x41,0x51,0x21,0x5E},/* Q */
    {0x7F,0x09,0x19,0x29,0x46},/* R */
    {0x46,0x49,0x49,0x49,0x31},/* S */
    {0x01,0x01,0x7F,0x01,0x01},/* T */
    {0x3F,0x40,0x40,0x40,0x3F},/* U */
    {0x1F,0x20,0x40,0x20,0x1F},/* V */
    {0x3F,0x40,0x38,0x40,0x3F},/* W */
    {0x63,0x14,0x08,0x14,0x63},/* X */
    {0x07,0x08,0x70,0x08,0x07},/* Y */
    {0x61,0x51,0x49,0x45,0x43},/* Z */
    {0x00,0x7F,0x41,0x41,0x00},/* [ */
    {0x02,0x04,0x08,0x10,0x20},/* \ */
    {0x00,0x41,0x41,0x7F,0x00},/* ] */
    {0x04,0x02,0x01,0x02,0x04},/* ^ */
    {0x40,0x40,0x40,0x40,0x40},/* _ */
};
#define FONT_N ((int)(sizeof(FONT)/sizeof(FONT[0])))

/* 画一个字符，返回宽度 */
static int glyph(char ch, int x, int y, uint16_t c, int scale) {
    int idx = -1;
    if (ch >= ' ' && ch <= '_') idx = ch - ' ';
    if (idx < 0 || idx >= FONT_N) return 6 * scale;
    const uint8_t *g = FONT[idx];
    for (int col = 0; col < 5; col++) {
        for (int bit = 0; bit < 7; bit++) {
            if (g[col] & (1 << bit)) {
                fill_rect(x + col * scale, y + bit * scale, scale, scale, c);
            }
        }
    }
    return 6 * scale;
}
/* 画字符串 */
static void text(const char *s, int x, int y, uint16_t c, int scale) {
    int cx = x;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') { cx = x; y += 8 * scale; continue; }
        cx += glyph(*p, cx, y, c, scale);
    }
}
static void text_center(const char *s, int y, uint16_t c, int scale) {
    int w = (int)strlen(s) * 6 * scale - scale;
    text(s, (SCR_W - w) / 2, y, c, scale);
}
/* 整数转字符串（自实现，避免 snprintf 隐患）*/
static void itoa_s(int v, char *out) {
    if (v < 0) { out[0] = '-'; out++; v = -v; }
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    char tmp[12]; int n = 0;
    while (v > 0) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

/* ---------- 游戏状态 ---------- */
typedef enum { SCR_TITLE = 0, SCR_PLAY, SCR_OVER } Screen;
typedef struct { float x, y, vx, vy, life, max, s; uint16_t c; } Part;
typedef struct { float x, y, s, sc, t, fire, baseX, wob; int hp, max, type; uint16_t c; } Enemy;
typedef struct { float x, y, vx, vy; int dmg; uint16_t c; } Bullet;
typedef struct { float x, y, vx, vy; uint16_t c; } EBullet;
typedef struct { float x, y, t; int type; } Drop;

#define MAX_PART 220
#define MAX_ENEMY 16
#define MAX_BULLET 60
#define MAX_EBULLET 120
#define MAX_DROP 12

static Part parts[MAX_PART];       static int npart;
static Enemy enemies[MAX_ENEMY];   static int nenemy;
static Bullet bullets[MAX_BULLET]; static int nbullet;
static EBullet ebul[MAX_EBULLET];  static int nebul;
static Drop drops[MAX_DROP];       static int ndrop;

typedef struct {
    Screen screen;
    int score, hi, wave, kills, combo, maxCombo;
    float comboT;
    float px, py, inv, fireCD, weaponT;
    int hp, maxHp, weapon, shield;
    int rankNum;
    float shake, flash;
    char banner[24]; float bannerT;
    int spawnLeft; float spawnTimer; float spawnGap; int bossWave;
    float interT; int waveCleared;
} Game;
static Game G;

/* 星空 */
typedef struct { float x, y, s, v; } Star;
#define NSTAR 70
static Star stars[NSTAR];

/* NVS 最高分 */
static void load_hi(void) {
    nvs_handle_t h;
    G.hi = 0;
    if (nvs_open("starfall", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "hi", &v) == ESP_OK) G.hi = (int)v;
        nvs_close(h);
    }
    if (G.hi < 0) G.hi = 0;
}
static void save_hi(void) {
    nvs_handle_t h;
    if (nvs_open("starfall", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "hi", (int32_t)G.hi);
        nvs_commit(h);
        nvs_close(h);
    }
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

static void spawn_enemy(int type, float x) {
    if (nenemy >= MAX_ENEMY) return;
    Enemy *e = &enemies[nenemy++];
    e->x = x; e->baseX = x; e->y = -16; e->t = (float)rand() / RAND_MAX * 6;
    e->sc = 10; e->fire = 1.2f; e->wob = 0;
    if (type == 0) { e->hp = 1; e->s = 40; e->sc = 10; e->c = CY; }
    else if (type == 1) { e->hp = 2; e->s = 52; e->sc = 20; e->c = MG; e->wob = 46; }
    else if (type == 2) { e->hp = 5; e->s = 26; e->sc = 40; e->c = GD; }
    else { e->hp = 24; e->s = 20; e->sc = 300; e->c = MG; }
    e->max = e->hp; e->type = type;
}

static void next_wave(void) {
    G.wave++;
    G.waveCleared = 0; G.interT = 0;
    snprintf(G.banner, sizeof(G.banner), "WAVE %d", G.wave);
    G.bannerT = 1.6f;
    if (G.wave % 5 == 0) {
        G.bossWave = 1; G.spawnLeft = 1; G.spawnGap = 0.5f;
    } else {
        G.bossWave = 0;
        G.spawnLeft = 4 + (G.wave < 8 ? G.wave : 8);
        G.spawnGap = 0.45f;
    }
    G.spawnTimer = 0;
}

static void reset_game(void) {
    G.score = 0; G.wave = 0; G.kills = 0; G.combo = 0; G.maxCombo = 0; G.comboT = 0;
    G.px = 120; G.py = 282; G.hp = 3; G.maxHp = 3; G.inv = 0; G.fireCD = 0;
    G.weapon = 0; G.weaponT = 0; G.shield = 0; G.shake = 0; G.flash = 0;
    G.rankNum = 0; G.bannerT = 0;
    npart = nenemy = nbullet = nebul = ndrop = 0;
    next_wave();
    G.screen = SCR_PLAY;
}

static void fire(void) {
    if (G.fireCD > 0) return;
    float sp = 180;
    if (G.weapon == 1) {
        if (nbullet < MAX_BULLET) bullets[nbullet++] = (Bullet){G.px, G.py - 8, 0, -sp, 1, CY};
        if (nbullet < MAX_BULLET) bullets[nbullet++] = (Bullet){G.px - 6, G.py - 6, -40, -sp, 1, CY};
        if (nbullet < MAX_BULLET) bullets[nbullet++] = (Bullet){G.px + 6, G.py - 6, 40, -sp, 1, CY};
    } else if (G.weapon == 2) {
        if (nbullet < MAX_BULLET) bullets[nbullet++] = (Bullet){G.px, G.py - 8, 0, -sp * 1.3f, 1, GD};
    } else {
        if (nbullet < MAX_BULLET) bullets[nbullet++] = (Bullet){G.px, G.py - 8, 0, -sp, 1, CY};
    }
    G.fireCD = G.weapon == 2 ? 0.10f : 0.16f;
}

static void hit_player(void) {
    if (G.inv > 0) return;
    if (G.shield > 0) { G.shield--; G.inv = 1.0f; burst(G.px, G.py, CY, 14, 60); G.shake = 4; return; }
    G.hp--; G.inv = 1.4f; G.shake = 7; G.flash = 0.25f; burst(G.px, G.py, MG, 20, 90);
    G.combo = 0; G.comboT = 0;
    if (G.hp <= 0) {
        if (G.score > G.hi) { G.hi = G.score; save_hi(); }
        G.screen = SCR_OVER;
        int s = G.score;
        G.rankNum = s >= 3000 ? 0 : s >= 1800 ? 1 : s >= 900 ? 2 : 3; /* 0=S .. 3=C */
    }
}

/* ---------- 输入 ---------- */
/* 电压窗口（来自 bsp_pins.h）：{0,150}=UP, {150,447}=DOWN, {447,1900}=OK */
static int cur_key(void) {
    int mv = bsp_button_read_mv();
    if (mv < 0 || mv >= 1900) return -1;
    if (mv < 150) return 0;       /* 上 → 左移 */
    if (mv < 447) return 1;       /* 下 → 右移 */
    return 2;                     /* OK → 射击 */
}
static int prev_key = -1;
static void poll_input(void) {
    int k = cur_key();
    int just = (k != prev_key && k >= 0) ? 1 : 0;
    if (G.screen == SCR_TITLE) {
        if (k == 2) reset_game();
    } else if (G.screen == SCR_OVER) {
        if (just && k == 2) reset_game();
    } else { /* PLAY */
        if (k == 0) G.px -= 140 * (1.0f / 30);
        if (k == 1) G.px += 140 * (1.0f / 30);
        if (G.px < 12) G.px = 12;
        if (G.px > SCR_W - 12) G.px = SCR_W - 12;
        if (k == 2) fire();
    }
    prev_key = k;
}

/* ---------- 更新 ---------- */
static void update(float dt) {
    for (int i = 0; i < NSTAR; i++) {
        stars[i].y += stars[i].v * dt;
        if (stars[i].y > SCR_H) { stars[i].y = -4; stars[i].x = (float)rand() / RAND_MAX * SCR_W; }
    }
    if (G.shake > 0) G.shake -= dt * 22;
    if (G.flash > 0) G.flash -= dt;
    if (G.bannerT > 0) G.bannerT -= dt;
    if (G.screen != SCR_PLAY) return;

    if (G.inv > 0) G.inv -= dt;
    if (G.fireCD > 0) G.fireCD -= dt;
    if (G.weaponT > 0) { G.weaponT -= dt; if (G.weaponT <= 0) G.weapon = 0; }
    if (G.combo > 0) { G.comboT -= dt; if (G.comboT <= 0) G.combo = 0; }

    /* 生成 */
    if (G.spawnLeft > 0) {
        G.spawnTimer += dt;
        if (G.spawnTimer >= G.spawnGap) {
            G.spawnTimer -= G.spawnGap;
            float x;
            int type;
            if (G.bossWave) { type = 3; x = 120; }
            else {
                x = 24 + (float)rand() / RAND_MAX * 192;
                int seq = (4 + (G.wave < 8 ? G.wave : 8)) - G.spawnLeft;
                type = 0;
                if (G.wave >= 2 && seq % 3 == 0) type = 1;
                if (G.wave >= 3 && seq % 5 == 0) type = 2;
            }
            spawn_enemy(type, x);
            G.spawnLeft--;
        }
    }

    /* 子弹 */
    for (int i = 0; i < nbullet; i++) {
        bullets[i].x += bullets[i].vx * dt;
        bullets[i].y += bullets[i].vy * dt;
    }
    for (int i = nbullet - 1; i >= 0; i--) {
        Bullet *b = &bullets[i];
        if (b->y < -10 || b->x < 0 || b->x > SCR_W) bullets[i] = bullets[--nbullet];
    }

    /* 敌机 + 开火 */
    for (int i = 0; i < nenemy; i++) {
        Enemy *e = &enemies[i];
        e->t += dt;
        if (e->type == 1) { e->x = e->baseX + sinf(e->t * 2.2f) * e->wob; e->baseX += sinf(e->t * 0.5f) * 8 * dt; }
        e->y += e->s * dt;
        e->fire -= dt;
        if (e->fire <= 0 && e->y > 10 && e->y < 200) {
            if (e->type == 3) {
                for (int k = -2; k <= 2; k++) if (nebul < MAX_EBULLET)
                    ebul[nebul++] = (EBullet){e->x, e->y + 14, k * 38, 80, MG};
                e->fire = 1.1f;
            } else if (e->type == 1) {
                if (nebul < MAX_EBULLET) ebul[nebul++] = (EBullet){e->x, e->y + 8, (G.px - e->x) * 0.25f, 95, MG};
                e->fire = 1.8f;
            } else if (e->type == 2) {
                if (nebul < MAX_EBULLET) ebul[nebul++] = (EBullet){e->x, e->y + 8, 0, 80, GD};
                e->fire = 2.2f;
            } else e->fire = 3;
        }
    }
    /* 飞出屏幕底部的敌机回收：试玩版用 filter(e.y < H+20)，C 版必须补，
       否则僵尸敌机占满 MAX_ENEMY，新敌机再也生成不出来、波次卡死。 */
    for (int i = nenemy - 1; i >= 0; i--) {
        if (enemies[i].y > SCR_H + 20) enemies[i] = enemies[--nenemy];
    }
    for (int i = 0; i < nebul; i++) { ebul[i].x += ebul[i].vx * dt; ebul[i].y += ebul[i].vy * dt; }
    for (int i = nebul - 1; i >= 0; i--) {
        if (ebul[i].y > SCR_H + 10 || ebul[i].x < -10 || ebul[i].x > SCR_W + 10) ebul[i] = ebul[--nebul];
    }

    /* 子弹击中敌机 */
    for (int i = nbullet - 1; i >= 0; i--) {
        Bullet *b = &bullets[i];
        int hit = 0;
        for (int j = 0; j < nenemy; j++) {
            Enemy *e = &enemies[j];
            float rr = e->type == 3 ? 22 : 11;
            float dx = b->x - e->x, dy = b->y - e->y;
            if (dx * dx + dy * dy < rr * rr) {
                e->hp -= b->dmg; burst(b->x, b->y, e->c, 5, 50);
                if (e->hp <= 0) {
                    G.kills++; G.combo++; G.comboT = 2.5f;
                    if (G.combo > G.maxCombo) G.maxCombo = G.combo;
                    float mult = 1 + (G.combo < 20 ? G.combo * 0.1f : 2.0f);
                    G.score += (int)(e->sc * mult);
                    burst(e->x, e->y, e->c, e->type == 3 ? 40 : 14, e->type == 3 ? 120 : 70);
                    if (e->type == 3 || (float)rand() / RAND_MAX < 0.22f) {
                        if (ndrop < MAX_DROP) drops[ndrop++] = (Drop){e->x, e->y, 0, (int)((float)rand() / RAND_MAX * 4)};
                    }
                    G.shake = e->type == 3 ? 10 : 2;
                    enemies[j] = enemies[--nenemy];
                }
                hit = 1; break;
            }
        }
        if (hit) bullets[i] = bullets[--nbullet];
    }

    /* 敌弹命中玩家 */
    for (int i = nebul - 1; i >= 0; i--) {
        EBullet *b = &ebul[i];
        float dx = b->x - G.px, dy = b->y - G.py;
        if (dx * dx + dy * dy < 110) { ebul[i] = ebul[--nebul]; hit_player(); }
    }
    /* 敌机撞玩家 */
    for (int i = nenemy - 1; i >= 0; i--) {
        Enemy *e = &enemies[i];
        float dx = e->x - G.px, dy = e->y - G.py;
        if (dx * dx + dy * dy < 260) { burst(e->x, e->y, MG, 16, 80); enemies[i] = enemies[--nenemy]; hit_player(); }
    }

    /* 道具 */
    for (int i = ndrop - 1; i >= 0; i--) {
        Drop *d = &drops[i];
        d->t += dt; d->y += 42 * dt;
        if (d->y > SCR_H) { drops[i] = drops[--ndrop]; continue; }
        float dx = d->x - G.px, dy = d->y - G.py;
        if (dx * dx + dy * dy < 230) {
            if (d->type == 0) { G.weapon = 1; G.weaponT = 12; }
            else if (d->type == 1) { G.weapon = 2; G.weaponT = 12; }
            else if (d->type == 2) { if (G.shield < 2) G.shield++; }
            else if (d->type == 3) { if (G.hp < G.maxHp) G.hp++; }
            burst(d->x, d->y, GR, 12, 60);
            drops[i] = drops[--ndrop];
        }
    }

    /* 粒子 */
    for (int i = npart - 1; i >= 0; i--) {
        Part *p = &parts[i];
        p->x += p->vx * dt; p->y += p->vy * dt; p->vx *= 0.96f; p->vy *= 0.96f; p->life -= dt;
        if (p->life <= 0) parts[i] = parts[--npart];
    }

    /* 清波 */
    if (G.spawnLeft == 0 && nenemy == 0 && G.screen == SCR_PLAY) {
        if (!G.waveCleared) {
            G.waveCleared = 1; G.interT = 1.4f;
            int bonus = 100 * G.wave; G.score += bonus;
            snprintf(G.banner, sizeof(G.banner), "CLEAR +%d", bonus);
            G.bannerT = 1.4f;
        } else {
            G.interT -= dt;
            if (G.interT <= 0) next_wave();
        }
    }
}

/* ---------- 绘制 ---------- */
static void draw_ship(float x, float y) {
    if (G.inv > 0 && ((int)(G.inv * 12) % 2 == 0)) return;
    /* 霓虹描边：先暗后亮，小范围 */
    for (int yy = -11; yy <= 8; yy++) {
        int half = (int)(9.0f * (yy + 11) / 19.0f);
        if (yy > 4) half = 9 - (yy - 4) * 3;
        if (half < 0) half = 0;
        for (int xx = -half; xx <= half; xx++) px((int)x + xx, (int)y + yy, CY);
    }
    fill_rect((int)x - 1, (int)y - 6, 2, 8, WH);
    fill_rect((int)x - 3, (int)y + 8, 2, 4, ((int)(esp_timer_get_time() / 100000) % 2) ? MG : GD);
    fill_rect((int)x + 1, (int)y + 8, 2, 4, ((int)(esp_timer_get_time() / 100000) % 2) ? GD : MG);
}

static void draw_enemy_shape(const Enemy *e) {
    int x = (int)e->x, y = (int)e->y;
    if (e->type == 0) { /* 三角 */
        for (int r = 0; r < 8; r++) {
            int w = r;
            for (int xx = -w; xx <= w; xx++) px(x + xx, y + 10 - r, e->c);
        }
        fill_rect(x - 1, y - 4, 2, 2, WH);
    } else if (e->type == 1) { /* 菱形 */
        for (int r = -9; r <= 9; r++) {
            int w = 9 - abs(r);
            fill_rect(x - w, y + r, w * 2 + 1, 1, e->c);
        }
        fill_rect(x - 2, y - 2, 4, 4, WH);
    } else if (e->type == 2) { /* 六边形 */
        for (int r = -11; r <= 11; r++) {
            int w = (int)(11 - abs(r) * 0.45f);
            if (w < 2) w = 2;
            fill_rect(x - w, y + r, w * 2 + 1, 1, e->c);
        }
        fill_rect(x - 4, y - 2, 8, 4, WH);
    } else { /* Boss */
        for (int r = -16; r <= 16; r++) {
            px(x - 22, y + r, MG);
            px(x + 22, y + r, MG);
        }
        fill_rect(x - 22, y - 16, 44, 2, MG);
        fill_rect(x - 22, y + 16, 44, 2, MG);
        fill_rect(x - 8, y - 6, 16, 12, MG);
        fill_rect(x - 3, y - 2, 6, 4, GD);
        fill_rect(x - 22, y - 24, 44, 4, C565(64, 16, 32));
        fill_rect(x - 22, y - 24, (int)(44 * (float)e->hp / e->max), 4, MG);
    }
}

static void draw_hud(void) {
    fill_rect(0, 0, SCR_W, 20, C565(7, 11, 26));
    char buf[24];
    text("WAVE", 6, 7, CY, 1); itoa_s(G.wave, buf); text(buf, 6 + 24, 7, CY, 1);
    text("SCORE", 92, 7, WH, 1); itoa_s(G.score, buf); text(buf, 92 + 30, 7, WH, 1);
    text("HI", 200, 7, GD, 1); itoa_s(G.hi, buf); text(buf, 200 + 12, 7, GD, 1);
    if (G.combo > 1) {
        text("x", 100, 28, MG, 2); itoa_s(G.combo, buf); text(buf, 112, 28, MG, 2);
        text("COMBO", 100 + (int)strlen(buf) * 12 + 16, 32, MG, 1);
    }
    /* 底部状态条 */
    fill_rect(0, SCR_H - 22, SCR_W, 22, C565(7, 11, 26));
    for (int i = 0; i < G.maxHp; i++) fill_rect(7 + i * 13, SCR_H - 15, 10, 8, i < G.hp ? GR : C565(40, 48, 74));
    const char *wp = G.weapon == 1 ? "SPREAD" : G.weapon == 2 ? "RAPID" : "PULSE";
    text(wp, 52, SCR_H - 14, WH, 1);
    text("SHIELD", 168, SCR_H - 14, CY, 1); itoa_s(G.shield, buf); text(buf, 204, SCR_H - 14, CY, 1);
}

static void render(void) {
    int shx = G.shake > 0 ? (int)((float)rand() / RAND_MAX * G.shake - G.shake / 2) : 0;
    int shy = G.shake > 0 ? (int)((float)rand() / RAND_MAX * G.shake - G.shake / 2) : 0;
    (void)shx; (void)shy; /* 抖动简化：整屏位移代价高，用局部闪烁代替 */
    fill_screen(C565(7, 11, 26));
    for (int i = 0; i < NSTAR; i++) {
        uint16_t sc = C565(160, 200, 255);
        px((int)stars[i].x, (int)stars[i].y, sc);
    }

    if (G.screen == SCR_PLAY || G.screen == SCR_OVER) {
        for (int i = 0; i < ndrop; i++) {
            Drop *d = &drops[i];
            uint16_t c = d->type == 3 ? GR : d->type == 2 ? CY : d->type == 1 ? GD : MG;
            for (int r = -7; r <= 7; r++) { px((int)d->x - 7, (int)d->y + r, c); px((int)d->x + 7, (int)d->y + r, c); }
            fill_rect((int)d->x - 7, (int)d->y - 7, 14, 1, c); fill_rect((int)d->x - 7, (int)d->y + 7, 14, 1, c);
            char ch = d->type == 0 ? 'S' : d->type == 1 ? 'R' : d->type == 2 ? '+' : 'H';
            char s[2] = {ch, 0}; text(s, (int)d->x - 2, (int)d->y - 3, c, 1);
        }
        for (int i = 0; i < nebul; i++) fill_rect((int)ebul[i].x - 2, (int)ebul[i].y - 2, 5, 5, ebul[i].c);
        for (int i = 0; i < nbullet; i++) fill_rect((int)bullets[i].x - 1, (int)bullets[i].y - 6, 3, 10, bullets[i].c);
        for (int i = 0; i < nenemy; i++) draw_enemy_shape(&enemies[i]);
        for (int i = 0; i < npart; i++) {
            Part *p = &parts[i];
            if (p->life > 0) px((int)p->x, (int)p->y, p->c);
        }
        if (G.screen == SCR_PLAY) draw_ship(G.px, G.py);
        if (G.screen == SCR_PLAY) draw_hud();
        if (G.bannerT > 0 && G.screen == SCR_PLAY) text_center(G.banner, 140, CY, 2);
    }

    if (G.flash > 0) {
        uint16_t fl = C565(255, 46, 136);
        /* 用稀疏行模拟红闪，避免整屏混合发烫 */
        for (int y = 0; y < SCR_H; y += 4) fill_rect(0, y, SCR_W, 1, fl);
    }

    if (G.screen == SCR_TITLE) {
        fill_rect(0, 0, SCR_W, SCR_H, DIM);
        text_center("STARFALL", 80, CY, 3);
        text_center("PRESS OK TO START", 120, WH, 1);
        text_center("UP=LEFT DOWN=RIGHT OK=FIRE", 150, C565(159, 178, 216), 1);
        draw_ship(120, 195);
        char h[24]; text("HI ", 80, 258, GD, 1); itoa_s(G.hi, h); text(h, 98, 258, GD, 1);
        text_center("V1.0 INDEPENDENT", 292, C565(126, 144, 184), 1);
    } else if (G.screen == SCR_OVER) {
        fill_rect(0, 0, SCR_W, SCR_H, DIM);
        text_center("GAME OVER", 64, MG, 3);
        const char *rk = G.rankNum == 0 ? "S" : G.rankNum == 1 ? "A" : G.rankNum == 2 ? "B" : "C";
        text_center(rk, 116, GD, 4);
        char b[24];
        text("SCORE ", 70, 170, WH, 1); itoa_s(G.score, b); text(b, 106, 170, WH, 1);
        text("WAVE ", 70, 190, WH, 1); itoa_s(G.wave, b); text(b, 106, 190, WH, 1);
        text("KILLS ", 70, 210, WH, 1); itoa_s(G.kills, b); text(b, 106, 210, WH, 1);
        text("MAX COMBO x", 60, 230, WH, 1); itoa_s(G.maxCombo, b); text(b, 150, 230, WH, 1);
        text("HI ", 70, 250, CY, 1); itoa_s(G.hi, b); text(b, 94, 250, CY, 1);
        text_center("PRESS OK AGAIN", 285, GD, 1);
    }
}

/* ---------- 主任务 ---------- */
static void starfall_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "STARFALL task start, fb=%p", fb);
    TickType_t last = xTaskGetTickCount();
    while (1) {
        poll_input();
        TickType_t now = xTaskGetTickCount();
        float dt = (float)(now - last) / configTICK_RATE_HZ;
        last = now;
        if (dt > 0.1f) dt = 0.1f;
        update(dt);
        /* 分段渲染：每段重画可见部分（px/fill_rect 自动按 fb_y0 裁剪），再刷该段。
         * 关键：draw_bitmap 是异步 DMA，必须等回调确认 SPI 已读完 fb，才能渲染下一段，
         * 否则新 render() 覆盖 fb 造成段间串位（真机表现为画面上下重复/雪花）。 */
        esp_lcd_panel_handle_t panel = bsp_display_panel();
        for (int y0 = 0; y0 < SCR_H; y0 += WIN_H) {
            int rows = (y0 + WIN_H <= SCR_H) ? WIN_H : (SCR_H - y0);
            fb_y0 = y0;
            render();
            esp_lcd_panel_draw_bitmap(panel, 0, y0, SCR_W, y0 + rows, fb);
            /* 等本次 DMA 传输完成，确保 fb 被 SPI 读完后才进入下一段 render() */
            if (s_xfer_done) xSemaphoreTake(s_xfer_done, pdMS_TO_TICKS(50));
        }
        vTaskDelay(pdMS_TO_TICKS(33)); /* ~30fps */
    }
}

void starfall_start(void) {
    CY = C565(0, 229, 255);
    MG = C565(255, 46, 136);
    GD = C565(255, 210, 63);
    GR = C565(57, 255, 136);
    WH = C565(234, 246, 255);
    DIM = C565(7, 11, 26);
    /* DMA 传输完成同步：注册 panel io 回调，单缓冲逐段等待。 */
    s_xfer_done = xSemaphoreCreateBinary();
    if (!s_xfer_done) { ESP_LOGE(TAG, "xfer semaphore 分配失败"); return; }
    esp_lcd_panel_io_callbacks_t cbs = {
        .on_color_trans_done = on_xfer_done,
    };
    esp_err_t e = esp_lcd_panel_io_register_event_callbacks(bsp_display_io(), &cbs, NULL);
    if (e != ESP_OK) { ESP_LOGE(TAG, "注册传输回调失败: %s", esp_err_to_name(e)); return; }

    /* 帧缓冲：内部 RAM DMA 可用。150KB，不用 LVGL 后内存充足。 */
    fb = (uint16_t *)heap_caps_malloc(SCR_W * WIN_H * 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!fb) { ESP_LOGE(TAG, "framebuffer(80行) 分配失败"); return; }
    memset(fb, 0, SCR_W * WIN_H * 2);
    for (int i = 0; i < NSTAR; i++) {
        stars[i].x = (float)rand() / RAND_MAX * SCR_W;
        stars[i].y = (float)rand() / RAND_MAX * SCR_H;
        stars[i].s = (float)rand() / RAND_MAX * 1.8f + 0.4f;
        stars[i].v = (float)rand() / RAND_MAX * 22 + 6;
    }
    load_hi();
    G.screen = SCR_TITLE;
    xTaskCreate(starfall_task, "starfall", 4096, NULL, 5, NULL);
}
