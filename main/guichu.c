/*
 * guichu.c - 鬼厨擂台 应用层（AI Passport / ESP32-C3 / LVGL v9, 240x320, 三键）
 *
 * 玩法完全对齐「鬼厨擂台_试玩版V9.html」（同步成长版）：
 *   4 档对手（憨兜60/旺火80/老汤100/滑头120）；每回合：看意图 → 只选 1 张牌
 *   → 三选一吃菜（3/6/9/11 分）→ 揭晓 → 每3回合挑食事件 → 24回合强制判定
 *   你极限 45，吃满即负；对手靠甩锅 + 自吃撑。赢一局双方一起升星：
 *   你极限 +5、对手血 +5、猛吃每星 +2、甩锅比例每星 +5%（封顶 90%），意图池护肚换甩锅。
 *
 * 三键操作：UP/DOWN 挪光标，OK 确认。列表统一"高亮胶囊 + OK 确认"。
 * 存档：NVS 只存星级（1 字节），与宠物/钓鱼线 NVS 命名空间隔离。
 *
 * LVGL 铁律（本工程血泪教训，务必遵守）：
 *   1) 所有 lv_obj_* 只在 bsp_lvgl_lock 内调用（本文件统一在 guichu_task 的锁内分发）。
 *   2) 周期刷新绝不无条件重绘：文字用 set_text_cached 比对后再 set；选中态用影子变量比对。
 *   3) 隐藏图切 1x1 且绝不 lv_obj_set_size（lv_img 默认 LV_SIZE_CONTENT）。
 *   4) 每个 panel 显式 pad_all=0（否则整体右下偏 13px）。
 *   5) 全屏底图先建、move_to_index(0) 沉底；其上只改 pos，不改样式。
 *   6) 中文一律用 fishing_cjk_16 子集字库，改文案后重跑 gen_font + coverage。
 *   7) 素材为 RGB565 / RGB565A8，运行期不缩放（烘焙期已按显示尺寸缩好）。
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "lvgl.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "guichu_audio.h"
#include "../assets/guichu_assets.h"

/* ===================== 基础常量 ===================== */
#define SCR_W 240
#define SCR_H 320

static uint32_t now_ms(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/* 调色板（lv_color_make 是内联函数，只用于函数内，不做静态初始化器） */
#define C_GOLD   lv_color_make(240, 196, 106)
#define C_CREAM  lv_color_make(246, 232, 208)
#define C_WHITE  lv_color_make(255, 245, 226)
#define C_DARK   lv_color_make(28, 18, 12)
#define C_PANEL  lv_color_make(30, 19, 12)
#define C_RED    lv_color_make(214, 74, 62)
#define C_GREEN  lv_color_make(120, 200, 130)
#define C_ORANGE lv_color_make(240, 168, 70)
#define C_GRAY   lv_color_make(150, 130, 110)
#define C_BROWN  lv_color_make(120, 84, 48)

/* 中文字体：16px 用于标题/名字，12px 用于正文长文案（硬性防出框） */
LV_FONT_DECLARE(fishing_cjk_16);
LV_FONT_DECLARE(fishing_cjk_12);
static void use_cjk(lv_obj_t *o) {
    lv_obj_set_style_text_font(o, &fishing_cjk_16, LV_PART_MAIN | LV_STATE_DEFAULT);
}

/* 按框宽硬性截断中文行：超长文案宁可省略也不出框（用户硬性要求：严禁出框）。
   max_chars = 允许的【字符数】(1汉字=1字符, 1ASCII=1字符)，不是字节数！
   真机血泪：旧版按字节截断，17字节≈5汉字，把"建议用醉吻反击猛吃"砍成"建议用醉吻"。
   返回静态缓冲，调用后立刻 set_text 复制。 */
static const char *fit_line(const char *s, int max_chars) {
    static char fb[4][72];           /* 4 路轮转（配 &3），供同一帧多行 snprintf 使用 */
    static int slot = 0;
    char *dst = fb[slot++ & 3];      /* &3 结果 0..3，与 fb[4] 对应，绝不越界 */
    int n = 0;                       /* 已写字节数 */
    int chars = 0;                   /* 已写字符数 */
    const unsigned char *p = (const unsigned char *)s;
    while (*p && chars < max_chars && n < (int)sizeof(fb[0]) - 4) {
        int clen = (*p >= 0xF0) ? 4 : (*p >= 0xE0) ? 3 : ((*p & 0xE0) == 0xC0) ? 2 : 1;
        /* 只拷贝完整的多字节字符，避免截断半个汉字出乱码 */
        if (clen > 1) {
            int k;
            for (k = 0; k < clen && p[k]; k++) { /* 探测剩余字节是否够 */ }
            if (k < clen) break;
            for (int j = 0; j < clen; j++) dst[n++] = (char)*p++;
        } else {
            dst[n++] = (char)*p++;
        }
        chars++;
    }
    dst[n] = 0;
    return dst;
}

/* ===================== V9 玩法常量（逐项对齐试玩版） ===================== */
#define HUMAN_BASE   45
#define DIGEST       2
#define MAX_ROUND    24

/* 对手：血上限 / 全称 / 卡片短名 / 难度（妖怪×JK少女命名）
   V14 第5位=暴食女神（隐藏Boss，通关狐咲后解锁，150血终局战） */
typedef struct { int max; const char *name; const char *sname; const char *diff; } foe_t;
static const foe_t FOES[5] = {
    { 60, "貔貅·小满", "小满", "入门" },
    { 80, "饭团·辣姬", "辣姬", "进阶" },
    {100, "河童·汤音", "汤音", "高级" },
    {120, "九尾·狐咲", "狐咲", "大师" },
    {150, "暴食女神", "女神", "终局" },   /* 隐藏Boss：150血 */
};
#define FOE_NORMAL_N 4     /* 常规对手数；第5位女神需解锁 */
#define FOE_BOSS     4     /* 女神在FOES中的下标 */

/* 菜：分数 / 名字 / 卖相线索 / 图标 / 类别（V16连击：0辣炸 1清淡 2肉） */
typedef struct { int pt; const char *name; const char *look; const lv_image_dsc_t *ico; int kind; } dish_t;
static const dish_t DISHES[4] = {
    { 3, "魔鬼椒炒饭", "通红吓人",     &gc_ico_chili_dsc,   0 },
    { 6, "黄金炸鸡",   "正常金黄",     &gc_ico_chicken_dsc, 0 },  /* 专属炸鸡图标，不再与肉山重复 */
    { 9, "清汤寡水面", "清清淡淡",     &gc_ico_soup_dsc,    1 },
    {11, "巨无霸肉山", "堆得老高",     &gc_ico_meat_dsc,    2 },
};

/* V16 调料：名字 / 一句话说明（12px 内显示）/ 专属图标，收益绑定代价 */
typedef struct { const char *name; const char *desc; const lv_image_dsc_t *ico; } cond_t;
static const cond_t CONDS[5] = {
    { "不加", "原味，无得无失",       &gc_ico_cond_plain_dsc  },
    { "麻辣", "对手多涨，自己也多涨", &gc_ico_cond_spicy_dsc  },
    { "蜂蜜", "自己-8，对手也回5",    &gc_ico_cond_honey_dsc  },
    { "青柠", "封对手甩锅，自己不甩", &gc_ico_cond_lime_dsc   },
    { "苦胆", "得分翻倍，下回合对手猛吃", &gc_ico_cond_bitter_dsc },
};
#define COND_N 5

/* 牌：名字 / 说明 / 图标 */
typedef struct { const char *name; const char *desc; const lv_image_dsc_t *ico; } card_t;
static const card_t CARDS[4] = {
    { "看穿", "看三盘真实分数", &gc_ico_mirror_dsc },
    { "砸杯", "不吃·挡甩回一半", &gc_ico_dump_dsc   },
    { "醉吻", "×2整份甩对手",   &gc_ico_kiss_dsc   },
    { "清口", "自己 −6 分",      &gc_ico_heal_dsc   },
};
/* 三选一线索：每回合轮换一条，都是"卖相骗人"的提示（17字内） */
static const char *const HINTS[] = {
    "线索：清汤看着寡淡，其实最撑肚",
    "线索：红彤彤的不一定辣，可能虚张",
    "线索：肉山看着吓人，倒未必最撑",
    "线索：金黄的卖相好，分量却一般",
    "线索：越是清淡的越管饱，别贪红",
};
#define HINT_N ((int)(sizeof(HINTS)/sizeof(HINTS[0])))

/* 抽牌权重池：mirror1 dump2 kiss2 heal2（对齐试玩 randCard） */
static const uint8_t CARD_POOL[7] = { 0, 1, 1, 2, 2, 3, 3 };

/* 意图：0猛吃 1甩锅 2护肚 */
typedef struct { const char *name; const char *hint; } intent_t;
static const intent_t INTENTS[3] = {
    { "猛吃", "敞开肚皮猛吃，自己涨很多" },
    { "甩锅", "准备把这盘的分甩回你身上" },
    { "护肚", "护着肚子慢慢吃，稳住不涨" },
};

/* 对手立绘/表情索引：0站着 1吃撑 2得意 */
static const lv_image_dsc_t *const FOE_ART[5][3] = {
    { &gc_hero_stand_dsc,  &gc_hero_puff_dsc,  &gc_hero_smug_dsc  }, /* 憨兜用 JK 系 */
    { &gc_huo_stand_dsc,   &gc_huo_puff_dsc,   &gc_huo_smug_dsc   },
    { &gc_tang_stand_dsc,  &gc_tang_puff_dsc,  &gc_tang_smug_dsc  },
    { &gc_hua_stand_dsc,   &gc_hua_puff_dsc,   &gc_hua_smug_dsc   },
    { &gc_goddess_stand_dsc, &gc_goddess_puff_dsc, &gc_goddess_smug_dsc }, /* V14 隐藏Boss女神三态 */
};
static const lv_image_dsc_t *const FOE_FACE[5] = {
    &gc_face_huan_dsc, &gc_face_huo_dsc, &gc_face_tang_dsc, &gc_face_hua_dsc,
    &gc_face_goddess_dsc,   /* V14 女神头像 */
};

/* ===================== 存档（NVS：星级 + 设置） ===================== */
#define NVS_NS "guichu"
#define NVS_K_STAR "star"
#define NVS_K_BOSS "boss"        // 隐藏Boss解锁标志 0/1（打赢狐咲后置1）
#define NVS_K_SCREEN "screen"    // 自动黑屏开关 0/1
#define NVS_K_VOL    "vol"       // 音量 0..100
#define NVS_K_BL     "bl"        // 亮度 0..100
#define NVS_K_VOLMIG "volmig"    // 音量默认值迁移标记（老设备烧录后强制降到10%一次）
static int load_star(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0;
    uint8_t v = 0;
    if (nvs_get_u8(h, NVS_K_STAR, &v) != ESP_OK) v = 0;
    nvs_close(h);
    return (int)v;
}
static void save_star(int star) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NVS_K_STAR, (uint8_t)star);
    nvs_commit(h);
    nvs_close(h);
}
/* 隐藏Boss解锁：打赢狐咲(G.foe==3)后置1，永久保存 */
static int load_boss(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0;
    uint8_t v = 0;
    if (nvs_get_u8(h, NVS_K_BOSS, &v) != ESP_OK) v = 0;
    nvs_close(h);
    return v ? 1 : 0;
}
static void save_boss(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NVS_K_BOSS, 1);
    nvs_commit(h);
    nvs_close(h);
}

/* 设置项：默认 黑屏开/音量70/亮度80。带影子，写在改动时。 */
typedef struct {
    int screen_off;   // 1=10秒自动黑屏
    int volume;       // 0..100
    int brightness;   // 0..100
} settings_t;
static settings_t G_SET = { 1, 10, 80 };   /* V15：默认音量降到10% */

static void settings_load(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v, mig = 0;
    if (nvs_get_u8(h, NVS_K_SCREEN, &v) == ESP_OK) G_SET.screen_off = v ? 1 : 0;
    if (nvs_get_u8(h, NVS_K_VOL, &v) == ESP_OK)    G_SET.volume = (int)v;
    if (nvs_get_u8(h, NVS_K_BL, &v) == ESP_OK)     G_SET.brightness = (int)v;
    /* 老设备NVS里存过旧默认音量70：本次烧录后首次开机强制降到10%，之后用户可自行调 */
    if (nvs_get_u8(h, NVS_K_VOLMIG, &mig) != ESP_OK) {
        G_SET.volume = 10;
        nvs_close(h);
        nvs_handle_t w;
        if (nvs_open(NVS_NS, NVS_READWRITE, &w) == ESP_OK) {
            nvs_set_u8(w, NVS_K_VOL, 10);
            nvs_set_u8(w, NVS_K_VOLMIG, 1);
            nvs_commit(w);
            nvs_close(w);
        }
        return;
    }
    nvs_close(h);
}
static void settings_save(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NVS_K_SCREEN, (uint8_t)G_SET.screen_off);
    nvs_set_u8(h, NVS_K_VOL, (uint8_t)G_SET.volume);
    nvs_set_u8(h, NVS_K_BL, (uint8_t)G_SET.brightness);
    nvs_commit(h);
    nvs_close(h);
}
static void settings_apply(void) {
    bsp_display_backlight((uint8_t)G_SET.brightness);
    guichu_audio_set_volume(G_SET.volume);
}

/* ===================== 随机数（xorshift，开局种子取 tick） ===================== */
static uint32_t g_rng = 0x9e3779b9u;
static int rnd(int n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return (int)(g_rng % (uint32_t)n);
}

/* ===================== 游戏状态机（对齐 V9 的 S 对象） ===================== */
typedef enum {
    PH_BOOT = 0,    /* 封面：开始游戏 / 设置 */
    PH_SETTINGS,    /* 设置：黑屏/音量/亮度 */
    PH_SETUP,       /* 选对手 */
    PH_PLAY,        /* 看意图 + 选 1 张牌 */
    PH_COND,        /* V16 调料：吃菜前选一味 */
    PH_CHOOSE,      /* 三选一吃菜 */
    PH_REVEAL,      /* 揭晓 */
    PH_DEBUFF,      /* 挑食客人：硬吃 / 花轮换点 */
    PH_DEBUFF_DONE, /* 事件结果 */
    PH_OVER,        /* 结算 */
} phase_t;
/* 设置页编辑子状态：-1=选项目，0=黑屏 1=音量 2=亮度 */
static int g_set_edit = -1;

typedef struct {
    int phase;
    int foe;           /* 0..3 */
    int star;
    int round;
    int pFull, pMax;   /* 玩家饱腹度 / 极限 */
    int aFull, aMax;   /* 对手饱腹度 / 上限 */
    int hand[6];       /* 手牌：牌种类 0..3，-1 表示空 */
    int handN;
    int dishes[3];     /* 本回合三盘菜的下标 0..3 */
    int intent;        /* 0..2 */
    int usedCard;      /* -1 未用 */
    int mirrorOn, kissOn, dumpOn;
    int sel;           /* 当前光标位置（列表通用） */
    int swap;          /* 轮换点 */
    int winner;        /* 1 赢 / 0 输 */
    int newStar;
    int settled;
    int eventMsg;      /* 事件结果文案序号 */
    /* 揭晓数据 */
    int r_pt, r_amt, r_self, r_trans, r_kiss, r_dump, r_dish;
    int fa_pt, fa_self, fa_in, fa_back, fa_dish, fa_intent;
    int fa_boss;       /* V15 女神专属反噬甩回量（含在 fa_back 内，仅用于文案区分） */
    int react;         /* 对手表情反应档 0..3 */
    /* V16 四机制 */
    int cond;                 /* 本回合调料 0..4 */
    int seal_next;            /* 青柠：下回合封对手甩锅 */
    int force_guzzle_next;    /* 苦胆：下回合强制对手猛吃 */
    int habit[3], habit_i;    /* 记仇：最近3回合玩家行为类型 0进攻1防守2看牌3跳过 */
    int habit_maj;            /* 记仇：多数习惯类型（用于"看穿了你爱XX"文案） */
    int read_hint;            /* 本回合是否显示"看穿了你的习惯" */
    int combo_kind, combo_n;  /* 连击：上次菜类别(-1无) + 连续同类计数 */
    int rage_used, rage_on, rage_dish; /* 暴走：每局一次 + 本回合标志 + 实际随机菜 */
} game_t;
static game_t G;

/* ---------- V9 规则函数（纯逻辑，逐行对应 JS） ---------- */
static int foe_guzzle_bonus(void) { return G.star * 2; }
static int foe_kiss_pct(void) { int p = 70 + G.star * 5; return p > 90 ? 90 : p; }
static bool show_advice(void) { return G.star == 0 && G.foe == 0; }

static int pick_card(void) { return CARD_POOL[rnd(7)]; }

static void pick_dishes(void) {
    /* 洗牌取前三，保证三道菜不重复（旧版三次独立rnd(4)会撞车，真机出现两张魔鬼椒炒饭） */
    int pool[4] = { 0, 1, 2, 3 };
    for (int i = 3; i > 0; i--) {
        int j = rnd(i + 1);
        int t = pool[i]; pool[i] = pool[j]; pool[j] = t;
    }
    for (int i = 0; i < 3; i++) G.dishes[i] = pool[i];
}

/* V20 对手 AI：读手牌 + 一步前瞻（对齐 tools/guichu_sim_v20.py ai_score）。
   对 猛吃(0)/甩锅(1)/护肚(2) 三种意图，预估玩家本回合的最优应对，
   打分选最高：能斩杀玩家打最高分，自己会撑爆打最低分，否则比双方饱腹比例。 */
static int ai_score(int it) {
    int aSelf, inc_pct, back;
    if (it == 0)      { aSelf = 11 + 4 + G.star * 2; inc_pct = 120; back = 0; }
    else if (it == 2) { aSelf = 0;                    inc_pct = 80;  back = 0; }
    else              { aSelf = 11;                   inc_pct = 100; back = 11 * foe_kiss_pct() / 100; }

    int has_dump = 0, has_kiss = 0, has_clean = 0;
    for (int i = 0; i < G.handN; i++) {
        if (G.hand[i] == 1) has_dump = 1;
        else if (G.hand[i] == 2) has_kiss = 1;
        else if (G.hand[i] == 3) has_clean = 1;
    }
    int dump = (it == 1 && has_dump);
    if (dump) back = back / 2;

    int p_self, transfer;
    if (dump) { p_self = 1; transfer = 0; }
    else if (has_clean && G.pFull * 100 / G.pMax >= 65) { p_self = -6; transfer = 0; }
    else if (has_kiss) { p_self = -2; transfer = 22; }
    else { p_self = 1; transfer = 3; }

    int incom = transfer * inc_pct / 100;
    int aF = G.aFull + aSelf - DIGEST + incom;
    if (aF < 0) aF = 0;
    if (aF > G.aMax) aF = G.aMax;
    int pF = G.pFull + p_self + (it == 1 ? back : 0);
    if (pF < 0) pF = 0;
    if (pF > G.pMax) pF = G.pMax;

    if (pF >= G.pMax) return 100000;
    if (aF >= G.aMax) return -100000;
    return (pF * 100 / G.pMax) * 10 - (aF * 100 / G.aMax) * 10;
}

static int ai_pick_intent(void) {
    int best_it = 0, best_sc = 0;
    for (int it = 0; it < 3; it++) {
        int sc = ai_score(it);
        if (it == 0 || sc > best_sc) { best_sc = sc; best_it = it; }
    }
    return best_it;
}

static int choose_intent(void) {
    /* V16 记仇文案数据：仍按最近 3 回合习惯给提示（女神不显示） */
    G.read_hint = 0; G.habit_maj = -1;
    int have = G.habit_i < 3 ? G.habit_i : 3;
    if (G.foe != FOE_BOSS && have >= 2) {
        int cnt[4] = {0,0,0,0};
        for (int i = 0; i < have; i++) cnt[G.habit[i]]++;
        int maj = 0;
        for (int i = 1; i < 4; i++) if (cnt[i] > cnt[maj]) maj = i;
        G.habit_maj = maj;
        if (maj < 3) G.read_hint = 1;
    }
    int it = ai_pick_intent();
    /* V16 苦胆：强制猛吃；青柠：抽到甩锅改护肚。两个标志此处无条件清零防残留。 */
    if (G.force_guzzle_next) it = 0;
    else if (G.seal_next && it == 1) it = 2;
    G.seal_next = 0; G.force_guzzle_next = 0;
    return it;
}

static void new_round(void) {
    /* 每回合随机发 1~3 张技能（对齐试玩 draw 模式）：回合开始重发、用完不补 */
    G.handN = 1 + rnd(3);
    for (int i = 0; i < G.handN; i++) G.hand[i] = pick_card();
    pick_dishes();
    G.usedCard = -1; G.mirrorOn = G.kissOn = G.dumpOn = 0;
    G.cond = 0; G.rage_dish = -1;   /* V16：每回合调料重置 */
    /* V16 绝境翻盘：回合开始判断（基于上回合结算 pFull，与仿真一致），每局一次。
       暴走=本回合得分翻倍但菜随机。提前判定以便调料页/选菜页显示提示。 */
    G.rage_on = 0;
    if (!G.rage_used && G.pFull * 100 / G.pMax >= 70) {
        G.rage_on = 1; G.rage_used = 1;
    }
    G.intent = choose_intent();
    G.sel = 0;
    G.phase = PH_PLAY;
}

static void new_game(int foe) {
    int star = load_star();
    memset(&G, 0, sizeof(G));
    G.foe = foe; G.star = star;
    G.pMax = HUMAN_BASE + star * 5;
    /* 女神固定150血终局Boss，不随星级加成（保证终局分量） */
    G.aMax = (foe == FOE_BOSS) ? FOES[foe].max : (FOES[foe].max + star * 5);
    G.swap = 2 + star;
    G.round = 1;
    /* V16 四机制整局级字段初始化 */
    G.combo_kind = -1; G.combo_n = 0;
    G.habit_i = 0; G.habit[0]=G.habit[1]=G.habit[2]=0;
    G.rage_used = 0;
    guichu_audio_voice(foe);    // 对手开场白配音
    /* 手牌由 new_round() 每回合随机发 1~3 张 */
    new_round();
}

static void use_card(int idx) {
    if (G.phase != PH_PLAY || idx < 0 || idx >= G.handN) return;
    int k = G.hand[idx];
    if (k == 0) G.mirrorOn = 1;
    else if (k == 1) G.dumpOn = 1;
    else if (k == 2) G.kissOn = 1;
    else if (k == 3) { G.pFull = G.pFull - 6; if (G.pFull < 0) G.pFull = 0; }
    G.usedCard = k;
    /* 从手牌移除（对齐 hand.splice） */
    for (int i = idx; i < G.handN - 1; i++) G.hand[i] = G.hand[i+1];
    G.handN--;
    G.sel = 0;
    G.phase = PH_COND;    /* V16：先选调料再选菜 */
}

/* 跳过：不用任何牌直接进选调料（usedCard=-1，对齐试玩 skipCards） */
static void skip_card(void) {
    if (G.phase != PH_PLAY) return;
    G.usedCard = -1;
    G.mirrorOn = G.kissOn = G.dumpOn = 0;
    G.sel = 0;
    G.phase = PH_COND;    /* V16：跳过也先选调料 */
}

static int check_win(void) {
    if (G.pFull >= G.pMax) { G.winner = 0; G.phase = PH_OVER; guichu_audio_sfx(GC_SFX_LOSE); return 1; }
    if (G.aFull >= G.aMax) { G.winner = 1; G.phase = PH_OVER; guichu_audio_sfx(GC_SFX_WIN);  return 1; }
    return 0;
}

static void foe_turn(int transfer) {
    int it = G.intent;
    /* 对手选菜：猛吃挑最大、护肚挑最小、甩锅随机 */
    int pool[4], n = 0;
    if (it == 0) { int m = 11; for (int i=0;i<4;i++) if (DISHES[i].pt==m) pool[n++]=i; }
    else if (it == 2) { int m = 3; for (int i=0;i<4;i++) if (DISHES[i].pt==m) pool[n++]=i; }
    else { for (int i=0;i<4;i++) pool[n++]=i; }
    int di = (n > 0) ? pool[rnd(n)] : 0;
    int dpt = DISHES[di].pt;

    int incoming = transfer;
    if (it == 0) incoming = incoming * 12 / 10;      /* ×1.2 */
    else if (it == 2) incoming = incoming * 8 / 10;  /* ×0.8 */

    int aSelf;
    if (it == 0) aSelf = dpt + 4 + foe_guzzle_bonus();
    else if (it == 2) { aSelf = dpt - 4; if (aSelf < 0) aSelf = 0; }
    else aSelf = dpt;

    int back = 0;
    if (it == 1) back = aSelf * foe_kiss_pct() / 100;
    if (G.dumpOn) back = back / 2;

    /* V15 隐藏Boss专属「神之反噬」：每回合 50% 概率把她本回合吃下的 2/3 甩回玩家。
       与常规「甩锅」叠加。蒙特卡洛校准：解锁时★4老手胜率约 10%。 */
    G.fa_boss = 0;
    if (G.foe == FOE_BOSS && rnd(100) < 50) {
        G.fa_boss = aSelf * 2 / 3;
        back += G.fa_boss;
    }

    G.aFull += aSelf - DIGEST + incoming;
    if (G.aFull < 0) G.aFull = 0;
    if (G.aFull > G.aMax) G.aFull = G.aMax;
    G.pFull += back;
    if (G.pFull > G.pMax) G.pFull = G.pMax;

    G.react = dpt <= 4 ? 0 : dpt <= 7 ? 1 : dpt <= 10 ? 2 : 3;
    G.fa_pt = dpt; G.fa_self = aSelf; G.fa_in = incoming; G.fa_back = back;
    G.fa_dish = di; G.fa_intent = it;
}

static void choose_dish(int idx) {
    if (G.phase != PH_CHOOSE || idx < 0 || idx >= 3) return;
    guichu_audio_sfx(GC_SFX_EAT);
    /* V16 暴走：rage_on 已在 new_round 判定，这里只按标志随机选菜（忽略玩家选择） */
    int di = G.rage_on ? G.dishes[rnd(3)] : G.dishes[idx];
    G.rage_dish = di;
    int dpt = DISHES[di].pt;
    int amt = G.kissOn ? dpt * 2 : dpt;
    int selfGain = 0, transfer = 0;
    if (G.dumpOn) { selfGain = 0; transfer = 0; }
    else if (G.kissOn) { selfGain = 0; transfer = amt; }
    else { selfGain = amt; transfer = 0; }

    /* ===== V16 叠加顺序（严格对齐仿真）：调料 → 连击 → 暴走翻倍 → 写 pFull ===== */
    if (G.cond == 1) {                       /* 麻辣 */
        selfGain = selfGain * 13 / 10;
        transfer = transfer * 15 / 10 + 1;
    } else if (G.cond == 2) {                /* 蜂蜜：自己-8 */
        selfGain -= 8; if (selfGain < 0) selfGain = 0;
    } else if (G.cond == 3) {                /* 青柠：自己这回合不甩 */
        transfer = 0;
    } else if (G.cond == 4) {                /* 苦胆：得分翻倍 */
        selfGain = selfGain * 2;
    }
    /* 连击：同类菜累积，×1.2 / ×1.5，第3盘起额外 +2 撑腹（暴食代价） */
    if (DISHES[di].kind == G.combo_kind) G.combo_n++;
    else { G.combo_n = 1; G.combo_kind = DISHES[di].kind; }
    if (G.combo_n == 2) selfGain = selfGain * 12 / 10;
    else if (G.combo_n >= 3) { selfGain = selfGain * 15 / 10; G.pFull += 2; }
    if (G.rage_on) selfGain = selfGain * 2;  /* 暴走：得分翻倍 */

    G.pFull += selfGain - DIGEST;
    if (G.pFull < 0) G.pFull = 0;
    if (G.pFull > G.pMax) G.pFull = G.pMax;

    G.r_pt = dpt; G.r_amt = amt; G.r_self = selfGain; G.r_trans = transfer;
    G.r_kiss = G.kissOn; G.r_dump = G.dumpOn; G.r_dish = di;

    /* 行为记录（记仇用）：2醉吻=进攻 1砸杯/3清口=防守 0看穿=看牌 -1按菜分 大菜=进攻 */
    int habit;
    if (G.usedCard == 2) habit = 0;
    else if (G.usedCard == 1 || G.usedCard == 3) habit = 1;
    else if (G.usedCard == 0) habit = 2;
    else habit = (dpt >= 9) ? 0 : 3;
    G.habit[G.habit_i % 3] = habit; G.habit_i++;

    foe_turn(transfer);

    /* 蜂蜜：对手回5，必须在 foe_turn 之后（否则被对手自涨覆盖） */
    if (G.cond == 2) { G.aFull -= 5; if (G.aFull < 0) G.aFull = 0; }

    if (!check_win()) { G.phase = PH_REVEAL; G.sel = 0; }
}

static void hard_judge(void) {
    int pr = G.pFull * 100 / G.pMax;
    int ar = G.aFull * 100 / G.aMax;
    G.winner = (ar >= pr) ? 1 : 0;
    G.phase = PH_OVER;
}

static void after_reveal(void) {
    if (G.round >= MAX_ROUND) { hard_judge(); return; }
    if (G.round % 3 == 0) { G.phase = PH_DEBUFF; G.sel = 0; return; }
    G.round++; new_round();
}

static void handle_debuff(int swap) {
    if (swap && G.swap > 0) {
        G.swap--;
        G.eventMsg = 1; /* 躲过 */
    } else {
        G.pFull += 6;
        if (G.pFull > G.pMax) G.pFull = G.pMax;
        G.eventMsg = 0; /* 硬吃 +6 */
    }
    if (!check_win()) { G.phase = PH_DEBUFF_DONE; G.sel = 0; }
}

static void after_debuff(void) {
    if (G.round >= MAX_ROUND) { hard_judge(); return; }
    G.round++; new_round();
}

static void settle_once(void) {
    if (G.settled) return;
    G.settled = 1;
    if (G.winner == 1) {
        int s = load_star() + 1;
        save_star(s);
        G.newStar = s;
        /* V14：打赢狐咲(第4位)永久解锁隐藏Boss暴食女神 */
        if (G.foe == 3 && !load_boss()) save_boss();
    }
}

/* ===================== LVGL UI ===================== */
typedef struct { bsp_btn_t btn; bsp_btn_ev_t ev; } btn_ev_t;
static QueueHandle_t s_btn_q = NULL;
static lv_obj_t *g_root = NULL;      /* 屏幕根容器 */
static lv_obj_t *g_bg = NULL;        /* 全屏底图（沉底） */
static lv_obj_t *g_art = NULL;       /* 对手立绘/表情 */
static lv_obj_t *g_kanban = NULL;    /* 选对手屏看板娘 */
static int g_art_shadow = -1;        /* 立绘当前资源影子，防止重复 set_src */
/* V11 封面：整屏封面图（最后创建=天然置顶）+ 两枚选中描边框。
   封面图显示时不透明，盖住下面所有常规控件；隐藏时游戏界面原样露出。 */
static lv_obj_t *g_cover = NULL;
static lv_obj_t *g_cover_hl[2] = { NULL, NULL };
static int g_cover_sel_shadow = -1;  /* 封面选中框影子：值不变不碰 LVGL */
/* V14 大字 logo 标题图：选对手页顶部显示（盖住 16px 文本标题），其余页隐藏 */
static lv_obj_t *g_logo = NULL;

/* 文本标签（复用，不重建） */
static lv_obj_t *g_title = NULL;
static lv_obj_t *g_round = NULL;
static lv_obj_t *g_intent = NULL;
static lv_obj_t *g_msg = NULL;
static lv_obj_t *g_hint = NULL;
static lv_obj_t *g_line1 = NULL;
static lv_obj_t *g_line2 = NULL;
static lv_obj_t *g_bar_me = NULL;
static lv_obj_t *g_bar_foe = NULL;
static lv_obj_t *g_num_me = NULL;
static lv_obj_t *g_num_foe = NULL;
/* 列表项：卡片容器 + 名字 + 说明 + 图标 */
#define MAX_ITEMS 6
static lv_obj_t *g_item[MAX_ITEMS] = {0};
static lv_obj_t *g_item_name[MAX_ITEMS] = {0};
static lv_obj_t *g_item_sub[MAX_ITEMS]  = {0};
static lv_obj_t *g_item_ico[MAX_ITEMS]  = {0};
static int g_last_sel = -1;          /* 选中态影子 */
/* 防闪烁影子：图标资源 / 布局参数 / 血条宽度，值不变就完全不碰 LVGL（铁律2） */
static const lv_image_dsc_t *g_item_ico_shadow[MAX_ITEMS] = {0};
static int g_item_name_fs_shadow[MAX_ITEMS] = {0};  /* 名字字号影子(12/16)，值不变不刷 */
static int g_item_layout_n = -1, g_item_layout_y = -1;
static bool g_item_layout_grid = false;
static int g_bar_shadow_me = -1, g_bar_shadow_foe = -1;
static lv_obj_t *g_dialog = NULL;    /* 文字对话框深底板 */
static int g_dialog_h_shadow = -1;   /* 对话框高度影子 */

/* ---------- UI 小工具 ---------- */
static lv_obj_t *mk_label(lv_obj_t *parent, const char *txt, int x, int y,
                          int w, lv_color_t color, int font_size) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt ? txt : "");
    lv_obj_set_pos(l, x, y);
    if (w > 0) lv_obj_set_width(l, w);
    use_cjk(l);
    lv_obj_set_style_text_color(l, color, 0);
    /* 字号真正生效：>=16 用大字（标题/名字），<16 用 12px 小字（正文防出框） */
    lv_obj_set_style_text_font(l, font_size >= 16 ? &fishing_cjk_16 : &fishing_cjk_12, 0);
    /* 长文本自动换行，配合 fit_line 截断，双保险绝不冲出框宽 */
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

static void set_text(lv_obj_t *lbl, const char *txt) {
    if (!lbl) return;
    const char *cur = lv_label_get_text(lbl);
    if (cur && strcmp(cur, txt) == 0) return;   /* 铁律2：相同完全不碰 LVGL */
    lv_label_set_text(lbl, txt);
}

static lv_obj_t *mk_panel(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t bg) {
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_size(p, w, h);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_style_bg_color(p, bg, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_set_style_pad_all(p, 0, 0);           /* 铁律4：必须清零 */
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static lv_obj_t *mk_img(lv_obj_t *parent, const lv_image_dsc_t *src, int x, int y) {
    lv_obj_t *img = lv_img_create(parent);
    if (src) lv_img_set_src(img, src);
    lv_obj_set_pos(img, x, y);
    return img;
}

static void set_art(const lv_image_dsc_t *src, int x, int y) {
    if (!g_art) return;
    if (g_art_shadow == (int)(uintptr_t)src) return;
    lv_image_set_src(g_art, src);
    lv_obj_set_pos(g_art, x, y);
    g_art_shadow = (int)(uintptr_t)src;
}

/* 血条宽度（整数，不浮点累积）+ 影子：宽度没变就不重绘（消闪烁） */
static void set_bar_shadow(lv_obj_t *bar, int val, int max, int *shadow) {
    if (!bar) return;
    int w = max > 0 ? (val * 132 / max) : 0;
    if (w < 0) { w = 0; }
    if (w > 132) { w = 132; }
    if (*shadow == w) return;
    *shadow = w;
    lv_obj_set_width(bar, w);
}
static void set_bar_me(int val, int max)  { set_bar_shadow(g_bar_me,  val, max, &g_bar_shadow_me); }
static void set_bar_foe(int val, int max) { set_bar_shadow(g_bar_foe, val, max, &g_bar_shadow_foe); }

/* 对话框高度：选对手屏只放 3 行文字用矮框(62)，让看板娘脸完整露出；其余屏用高框(106) */
static void set_dialog_h(int h) {
    if (!g_dialog || g_dialog_h_shadow == h) return;
    g_dialog_h_shadow = h;
    lv_obj_set_height(g_dialog, h);
}

/* 卡片图标：值没变就不 set_src（消闪烁） */
static void set_item_ico(int i, const lv_image_dsc_t *src) {
    if (i < 0 || i >= MAX_ITEMS || !g_item_ico[i]) return;
    if (g_item_ico_shadow[i] == src) return;
    g_item_ico_shadow[i] = src;
    lv_image_set_src(g_item_ico[i], src);
}

/* 名字字号：食物名5字需12px才放得全，其余屏用16px；值不变完全不碰LVGL（铁律2） */
static void set_item_name_font(int i, int font_size) {
    if (i < 0 || i >= MAX_ITEMS || !g_item_name[i]) return;
    if (g_item_name_fs_shadow[i] == font_size) return;
    g_item_name_fs_shadow[i] = font_size;
    lv_obj_set_style_text_font(g_item_name[i],
                               font_size >= 16 ? &fishing_cjk_16 : &fishing_cjk_12, 0);
}

/* ===================== 屏幕构建（只建一次，之后只改文本/图标/选中态） ===================== */
static void build_ui(void) {
    g_root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(g_root, SCR_W, SCR_H);
    lv_obj_set_pos(g_root, 0, 0);
    lv_obj_set_style_pad_all(g_root, 0, 0);
    lv_obj_set_style_border_width(g_root, 0, 0);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_SCROLLABLE);

    /* 全屏底图：RGB565 不透明，先建后沉底（铁律5） */
    g_bg = lv_img_create(g_root);
    lv_img_set_src(g_bg, &gc_bg_dsc);
    lv_obj_set_pos(g_bg, 0, 0);
    lv_obj_move_to_index(g_bg, 0);

    /* 顶部标题条：标题左对齐、回合号右对齐，不再横向重叠（真机"鬼厨擂台选择对手"挤一起） */
    mk_panel(g_root, 0, 0, 240, 24, C_DARK);
    g_title = mk_label(g_root, "暴食女神的阴谋", 8, 3, 150, C_GOLD, 16);
    g_round = mk_label(g_root, "选择对手", 156, 5, 78, C_GRAY, 12);

    /* 玩家/对手血条：底槽 + 填充（两条错开，不再叠一起） */
    mk_panel(g_root, 8, 28, 224, 11, C_DARK);
    g_bar_me = mk_panel(g_root, 9, 29, 0, 9, C_GREEN);
    mk_panel(g_root, 8, 41, 224, 11, C_DARK);
    g_bar_foe = mk_panel(g_root, 9, 42, 0, 9, C_RED);
    g_num_me = mk_label(g_root, "你 0/45", 60, 27, 120, C_WHITE, 11);
    g_num_foe = mk_label(g_root, "对手 0/60", 60, 40, 120, C_WHITE, 11);

    /* 对手立绘 / 看板娘：先建，位于对话框下层，脸从对话框上沿露出 */
    g_art = mk_img(g_root, NULL, -100, -100);
    g_kanban = mk_img(g_root, &gc_kanban_dsc, 42, 100);

    /* ===== 文字对话框深底板：把 5 行文字全部框进不透明深棕面板（真机文字裸叠亮背景看不清）===== */
    g_dialog = mk_panel(g_root, 8, 56, 224, 106, C_DARK);
    lv_obj_set_style_border_width(g_dialog, 2, 0);
    lv_obj_set_style_border_color(g_dialog, C_BROWN, 0);
    lv_obj_set_style_radius(g_dialog, 8, 0);
    /* 对话框建在立绘之上，但文字再建在对话框之上 */
    g_intent = mk_label(g_root, "", 14, 60, 212, C_ORANGE, 12);
    g_msg    = mk_label(g_root, "", 14, 79, 212, C_CREAM, 12);
    g_hint   = mk_label(g_root, "", 14, 98, 212, C_GOLD, 11);
    g_line1  = mk_label(g_root, "", 14, 117, 212, C_WHITE, 12);
    g_line2  = mk_label(g_root, "", 14, 136, 212, C_CREAM, 11);

    /* 列表项卡片：图标34在上、名字居中、副标题在下，三行分离不再压字（卡高 62） */
    for (int i = 0; i < MAX_ITEMS; i++) {
        lv_obj_t *card = mk_panel(g_root, 0, 0, 48, 78, C_PANEL);
        g_item[i] = card;
        g_item_ico[i] = mk_img(card, NULL, 4, 2);       /* 34x34 图标，水平居中 (48-34)/2=7 */
        g_item_name[i] = mk_label(card, "", 0, 44, 48, C_GOLD, 16);
        g_item_sub[i] = mk_label(card, "", 0, 62, 48, C_CREAM, 12);
        lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
    }
    g_last_sel = -1;

    /* V14 大字 logo 标题：透明底 240x24，叠在顶部标题条上（在文字之上），默认隐藏。
       选对手页显示它并隐藏文本 g_title，其余页显示文本标题。 */
    g_logo = mk_img(g_root, &gc_logo_title_dsc, 0, 0);
    lv_obj_add_flag(g_logo, LV_OBJ_FLAG_HIDDEN);

    /* ===== V11 封面层：整屏封面图 + 两枚选中描边框。必须最后创建（天然置顶）=====
       封面图不透明，显示时盖住上面所有控件；隐藏时游戏界面原样露出。
       两枚描边框叠在封面图底部两个按钮上，随 G.sel 移动，保留三键交互。 */
    g_cover = lv_img_create(g_root);
    lv_img_set_src(g_cover, &gc_cover_dsc);
    lv_obj_set_pos(g_cover, 0, 0);
    for (int i = 0; i < 2; i++) {
        g_cover_hl[i] = lv_obj_create(g_root);
        lv_obj_set_size(g_cover_hl[i], 108, 44);
        /* 左键 x=12..116 / 右键 x=124..228，框外扩 2px */
        lv_obj_set_pos(g_cover_hl[i], i == 0 ? 10 : 122, 270);
        lv_obj_set_style_bg_opa(g_cover_hl[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(g_cover_hl[i], 0, 0);
        lv_obj_set_style_radius(g_cover_hl[i], 12, 0);
        lv_obj_set_style_pad_all(g_cover_hl[i], 0, 0);
        lv_obj_clear_flag(g_cover_hl[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(g_cover_hl[i], LV_OBJ_FLAG_HIDDEN);
    }
    g_cover_sel_shadow = -1;
}

/* 封面层显隐 + 选中框（只在状态切换/选中变化时碰 LVGL） */
static void set_cover_view(bool show, int sel) {
    if (show) {
        lv_obj_clear_flag(g_cover, LV_OBJ_FLAG_HIDDEN);
        if (sel != g_cover_sel_shadow) {
            for (int i = 0; i < 2; i++) {
                if (i == sel) {
                    lv_obj_set_style_border_width(g_cover_hl[i], 3, 0);
                    lv_obj_set_style_border_color(g_cover_hl[i], C_GOLD, 0);
                    lv_obj_clear_flag(g_cover_hl[i], LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(g_cover_hl[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
            g_cover_sel_shadow = sel;
        }
    } else {
        if (g_cover_sel_shadow != -1 || !lv_obj_has_flag(g_cover, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(g_cover, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 2; i++) lv_obj_add_flag(g_cover_hl[i], LV_OBJ_FLAG_HIDDEN);
            g_cover_sel_shadow = -1;
        }
    }
}

/* ---------- 列表布局：把 N 个卡片摆成一行/网格（布局参数带影子，消闪烁）---------- */
static void layout_items(int n, int y, bool grid2row) {
    if (n == g_item_layout_n && y == g_item_layout_y && grid2row == g_item_layout_grid) return;
    g_item_layout_n = n; g_item_layout_y = y; g_item_layout_grid = grid2row;
    for (int i = 0; i < MAX_ITEMS; i++) {
        bool show = (i < n);
        lv_obj_t *card = g_item[i];
        if (show) {
            int row = grid2row ? i / 3 : 0;
            int col = grid2row ? i % 3 : i;
            int cols = grid2row ? (n > 3 ? 3 : n) : n;
            if (cols < 1) cols = 1;
            int cw = 220 / cols - 6;
            int x = 10 + col * (cw + 6);
            int ch = grid2row ? 66 : 78;
            lv_obj_set_size(card, cw, ch);
            lv_obj_set_pos(card, x, y + row * (grid2row ? 70 : 84));
            /* 图标(40px)按卡片宽度水平居中，解决头像大小不一/不对中 */
            int ico_x = (cw - 40) / 2; if (ico_x < 0) ico_x = 0;
            if (g_item_ico[i]) lv_obj_set_pos(g_item_ico[i], ico_x, 4);
            /* 名字/副标题盒宽必须=卡片宽且x=0，否则ALIGN_CENTER在旧48px盒里居中→整体偏左 */
            if (g_item_name[i]) { lv_obj_set_width(g_item_name[i], cw); lv_obj_set_x(g_item_name[i], 0); set_item_name_font(i, 16); }
            if (g_item_sub[i])  { lv_obj_set_width(g_item_sub[i], cw);  lv_obj_set_x(g_item_sub[i], 0); }
            lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* 高亮选中卡片（只比对影子变量，避免每帧刷） */
static void refresh_sel(int sel) {
    if (sel == g_last_sel) return;
    for (int i = 0; i < MAX_ITEMS; i++) {
        if (!g_item[i]) continue;
        bool on = (i == sel);
        lv_obj_set_style_border_width(g_item[i], on ? 2 : 0, 0);
        lv_obj_set_style_border_color(g_item[i], C_GOLD, 0);
        lv_obj_set_style_bg_color(g_item[i], on ? C_BROWN : C_PANEL, 0);
    }
    g_last_sel = sel;
}

/* ===================== 各屏刷新 ===================== */
/* 封面页：游戏名 + 看板娘 + 开始游戏/设置 两个卡片 */
static void refresh_boot(void) {
    set_dialog_h(96);
    g_art_shadow = -1; set_art(NULL, -100, -100);
    lv_obj_clear_flag(g_kanban, LV_OBJ_FLAG_HIDDEN);
    set_text(g_round, "按 OK 选择");
    set_text(g_title, "暴食女神的阴谋");
    set_text(g_intent, "贪吃妖怪 × JK 少女");
    set_text(g_msg, "看意图，选牌，撑死对手");
    set_text(g_hint, "越吃越开心，越撑越危险");
    set_text(g_line1, "开始游戏 → 挑战四位大胃女王");
    set_text(g_line2, "设置 → 黑屏/音量/亮度");
    set_text(g_num_me, ""); set_text(g_num_foe, "");
    set_bar_me(0, 1); set_bar_foe(0, 1);
    layout_items(2, 214, false);
    set_item_ico(0, &gc_ico_meat_dsc);
    set_text(g_item_name[0], "开始游戏");
    set_text(g_item_sub[0], "进入擂台");
    set_item_ico(1, &gc_ico_soup_dsc);
    set_text(g_item_name[1], "设置");
    set_text(g_item_sub[1], "黑屏/音量/亮度");
    refresh_sel(G.sel);
}

/* 设置页：三张卡显示项目名 + 当前值；进入编辑时 g_set_edit>=0 高亮该项 */
static void refresh_settings(void) {
    set_dialog_h(62);
    g_art_shadow = -1; set_art(NULL, -100, -100);
    lv_obj_add_flag(g_kanban, LV_OBJ_FLAG_HIDDEN);
    set_text(g_round, g_set_edit >= 0 ? "上下调节 · 长按返回" : "设置");
    set_text(g_title, "设置");
    static char buf[64];
    if (g_set_edit >= 0) {
        const char *nm = g_set_edit == 0 ? "自动黑屏" : (g_set_edit == 1 ? "音量" : "亮度");
        int val = g_set_edit == 0 ? G_SET.screen_off : (g_set_edit == 1 ? G_SET.volume : G_SET.brightness);
        snprintf(buf, sizeof(buf), "%s：%s", nm,
                 g_set_edit == 0 ? (val ? "开" : "关") : "");
        if (g_set_edit != 0) snprintf(buf, sizeof(buf), "%s：%d", nm, val);
        set_text(g_intent, fit_line(buf, 17));
        set_text(g_msg, g_set_edit == 0 ? "10秒不动自动黑屏，任意键唤醒" :
                 (g_set_edit == 1 ? "上下调音量 0-100" : "上下调亮度 0-100"));
        set_text(g_hint, "改完自动保存 · 长按 OK 返回");
    } else {
        set_text(g_intent, "上下选项目 · OK 进入");
        set_text(g_msg, "长按 OK 返回封面");
        set_text(g_hint, "");
    }
    set_text(g_line1, ""); set_text(g_line2, "");
    set_text(g_num_me, ""); set_text(g_num_foe, "");
    set_bar_me(0, 1); set_bar_foe(0, 1);
    layout_items(3, 190, false);
    /* 卡0 黑屏（V11 新图标） */
    set_item_ico(0, &gc_set_blackout_dsc);
    set_text(g_item_name[0], "黑屏");
    snprintf(buf, sizeof(buf), "%s", G_SET.screen_off ? "开" : "关");
    set_text(g_item_sub[0], buf);
    /* 卡1 音量（V11 新图标） */
    set_item_ico(1, &gc_set_volume_dsc);
    set_text(g_item_name[1], "音量");
    snprintf(buf, sizeof(buf), "%d", G_SET.volume);
    set_text(g_item_sub[1], buf);
    /* 卡2 亮度（V11 新图标） */
    set_item_ico(2, &gc_set_bright_dsc);
    set_text(g_item_name[2], "亮度");
    snprintf(buf, sizeof(buf), "%d", G_SET.brightness);
    set_text(g_item_sub[2], buf);
    refresh_sel(g_set_edit >= 0 ? g_set_edit : G.sel);
}

static void refresh_setup(void) {
    set_dialog_h(62);
    g_art_shadow = -1; set_art(NULL, -100, -100);
    lv_obj_clear_flag(g_kanban, LV_OBJ_FLAG_HIDDEN);
    set_text(g_round, "选择对手");
    /* 标题用大字 logo 图（render_current 统一切显隐），文本标题仍保留给其余屏 */
    set_text(g_title, "暴食女神的阴谋");
    int star = load_star();
    int boss = load_boss();
    int n = FOE_NORMAL_N + boss;   /* 解锁后显示第5位女神 */
    static char buf[64];
    snprintf(buf, sizeof(buf), "当前★%d 你极限%d", star, HUMAN_BASE + star * 5);
    set_text(g_intent, fit_line(buf, 17));
    set_text(g_msg, boss ? "终局女神已解锁 · 今晚挑战哪位" : "今晚挑战哪位女神？");
    set_text(g_hint, fit_line(boss ? "最右是终局女神150血" : "越往右越难惹 · 赢一局双升星", 17));
    set_text(g_line1, "");
    set_text(g_line2, "");
    set_text(g_num_me, ""); set_text(g_num_foe, "");
    set_bar_me(0, 1); set_bar_foe(0, 1);
    layout_items(n, 190, false);
    for (int i = 0; i < n; i++) {
        set_item_ico(i, FOE_FACE[i]);
        set_item_name_font(i, 16);
        set_text(g_item_name[i], FOES[i].sname);       /* 卡窄只放2字JK名：小满/辣姬/汤音/狐咲/女神 */
        /* 女神是固定150血终局Boss，不吃星级加成；其余对手随星级+5 */
        int hp = (i == FOE_BOSS) ? FOES[i].max : (FOES[i].max + star * 5);
        snprintf(buf, sizeof(buf), "%d血", hp);
        set_text(g_item_sub[i], buf);                  /* 副标题只放血量 */
    }
    refresh_sel(G.sel);
}

/* V16 调料页：吃菜前选一味，收益绑定代价 */
static void refresh_cond(void) {
    set_dialog_h(106);
    lv_obj_add_flag(g_kanban, LV_OBJ_FLAG_HIDDEN);
    set_art(FOE_ART[G.foe][0], 46, 150);
    static char buf[80];
    snprintf(buf, sizeof(buf), "回合 %d/%d", G.round, MAX_ROUND); set_text(g_title, buf);
    set_text(g_intent, "本回合加什么料");
    set_text(g_msg, "一味调料，有得有失");
    set_text(g_hint, G.rage_on ? "暴走中：得分翻倍，菜随机！" : "选一味再吃菜 · 上下选 OK 定");
    set_text(g_line1, ""); set_text(g_line2, "");
    layout_items(COND_N, 190, false);   /* 横排5项，每项约38px宽 */
    /* V17：五枚调料专属徽章，与 CONDS 一一绑定，不再凑数复用 */
    static const char *const sub[COND_N] = { "原味", "双涨", "回血", "封甩", "翻倍" };
    for (int i = 0; i < COND_N; i++) {
        set_item_ico(i, CONDS[i].ico);
        set_item_name_font(i, 12);
        set_text(g_item_name[i], CONDS[i].name);
        set_text(g_item_sub[i], sub[i]);
    }
    /* 选中调料的完整说明放对话框（窄卡放不下长句），与选牌页一致 */
    set_text(g_line2, fit_line(CONDS[G.sel >= 0 && G.sel < COND_N ? G.sel : 0].desc, 17));
    refresh_sel(G.sel);
}

static void refresh_play(void) {
    set_dialog_h(106);
    /* 看板娘隐藏到屏外（切 1x1 语义：位置移走，尺寸保持内容） */
    lv_obj_add_flag(g_kanban, LV_OBJ_FLAG_HIDDEN);
    set_art(FOE_ART[G.foe][0], 46, 150);
    static char buf[80];
    set_text(g_round, "回合");
    snprintf(buf, sizeof(buf), "%d/%d", G.round, MAX_ROUND); set_text(g_title, buf);
    set_text(g_intent, "对手这回合要：");
    snprintf(buf, sizeof(buf), "%s — %s", INTENTS[G.intent].name, INTENTS[G.intent].hint);
    set_text(g_msg, fit_line(buf, 17));
    /* V16 记仇明示：常规对手攒够习惯后，提示"它看穿了你爱XX"，促使换打法 */
    if (G.read_hint) {
        static const char *habit_txt[4] = { "猛甩", "稳守", "看牌", "闷吃" };
        snprintf(buf, sizeof(buf), "它看穿了你爱%s，换招吧", habit_txt[G.habit_maj >= 0 && G.habit_maj < 4 ? G.habit_maj : 3]);
        set_text(g_hint, fit_line(buf, 17));
    } else if (show_advice()) {
        static const char *adv[3] = { "建议用「醉吻」反击猛吃", "建议用「砸杯」挡甩锅", "建议用「清口」稳住" };
        set_text(g_hint, fit_line(adv[G.intent], 17));
    } else set_text(g_hint, "看准意图，只选 1 张牌");
    snprintf(buf, sizeof(buf), "你 %d/%d 对手 %d/%d", G.pFull, G.pMax, G.aFull, G.aMax);
    set_text(g_line1, fit_line(buf, 17));
    /* 选中牌的实时介绍放对话框，解决卡片副标题太窄放不下的问题 */
    if (G.sel == G.handN) {
        set_text(g_line2, "跳过：不用牌，直接选菜");       /* 最后一项=跳过 */
    } else if (G.handN > 0 && G.sel >= 0 && G.sel < G.handN) {
        const card_t *c = &CARDS[G.hand[G.sel]];
        snprintf(buf, sizeof(buf), "%s：%s", c->name, c->desc);
        set_text(g_line2, fit_line(buf, 17));
    } else set_text(g_line2, "① 选 1 张牌 / 跳过");
    snprintf(buf, sizeof(buf), "你 %d/%d", G.pFull, G.pMax); set_text(g_num_me, buf);
    snprintf(buf, sizeof(buf), "对手 %d/%d", G.aFull, G.aMax); set_text(g_num_foe, buf);
    set_bar_me(G.pFull, G.pMax);
    set_bar_foe(G.aFull, G.aMax);
    layout_items(G.handN + 1, 174, false);  /* 手牌 + 1张"跳过"卡，单行横排 */
    for (int i = 0; i < G.handN; i++) {
        int k = G.hand[i];
        set_item_ico(i, CARDS[k].ico);
        set_text(g_item_name[i], CARDS[k].name);
        set_text(g_item_sub[i], "");
    }
    /* 最后一张=跳过卡：清汤徽章占位，文字表达"不用牌" */
    set_item_ico(G.handN, &gc_ico_soup_dsc);
    set_text(g_item_name[G.handN], "跳过");
    set_text(g_item_sub[G.handN], "不用牌");
    refresh_sel(G.sel);
}

static void refresh_choose(void) {
    set_dialog_h(106);
    set_art(FOE_ART[G.foe][0], 46, 150);
    static char buf[80];
    snprintf(buf, sizeof(buf), "回合 %d/%d", G.round, MAX_ROUND); set_text(g_title, buf);
    set_text(g_intent, "本回合用牌：");
    set_text(g_msg, G.usedCard >= 0 ? CARDS[G.usedCard].name : "不用牌");
    set_text(g_hint, G.rage_on ? "暴走：得分翻倍，但菜随机！" : "② 三选一吃菜 · 卖相骗人");
    set_text(g_line1, fit_line(G.mirrorOn ? "看穿生效：已显示真实分数" : HINTS[(G.round - 1) % HINT_N], 17));
    set_text(g_line2, "");
    layout_items(3, 190, false);
    for (int i = 0; i < 3; i++) {
        int di = G.dishes[i];
        set_item_ico(i, DISHES[di].ico);
        /* 菜名5字必须12px才放得全（16px只放4字），字号在layout之后覆盖生效 */
        set_item_name_font(i, 12);
        set_text(g_item_name[i], fit_line(DISHES[di].name, 5));
        if (G.mirrorOn) snprintf(buf, sizeof(buf), "%d分", DISHES[di].pt);
        else snprintf(buf, sizeof(buf), "%s", fit_line(DISHES[di].look, 5));
        set_text(g_item_sub[i], buf);
    }
    refresh_sel(G.sel);
}

static void refresh_reveal(void) {
    set_dialog_h(106);
    set_art(FOE_ART[G.foe][G.react >= 2 ? 1 : 0], 46, 150);
    static char buf[80];
    snprintf(buf, sizeof(buf), "回合 %d 揭晓", G.round); set_text(g_title, buf);
    set_text(g_intent, "③ 揭晓");
    /* V16：选菜行拼机制标记（暴走/连吃/调料），精简避免 17 字出框 */
    const char *tags = "";
    if (G.rage_on) tags = "暴走!";
    else if (G.combo_n >= 2) tags = G.combo_n >= 3 ? "连吃×3" : "连吃×2";
    else if (G.cond > 0) tags = CONDS[G.cond].name;
    snprintf(buf, sizeof(buf), "%s你选「%s」%d分%s", tags,
             DISHES[G.r_dish].name, G.r_pt, G.r_kiss ? "×2" : "");
    set_text(g_msg, fit_line(buf, 17));
    snprintf(buf, sizeof(buf), "你自涨 +%d / 甩给对手 +%d", G.r_self, G.r_trans);
    set_text(g_hint, fit_line(buf, 17));
    snprintf(buf, sizeof(buf), "对手吃「%s」%d分 自涨+%d",
             DISHES[G.fa_dish].name, G.fa_pt, G.fa_self);
    set_text(g_line1, fit_line(buf, 17));
    if (G.fa_back > 0) snprintf(buf, sizeof(buf),
                               G.fa_boss > 0 ? "女神甩回给你 +%d！" : "它甩回给你 +%d！",
                               G.fa_back);
    else set_text(g_line2, "它没甩回来"), buf[0] = 0;
    if (G.fa_back > 0) set_text(g_line2, fit_line(buf, 12));
    snprintf(buf, sizeof(buf), "你 %d/%d   对手 %d/%d", G.pFull, G.pMax, G.aFull, G.aMax);
    set_text(g_num_me, buf); set_text(g_num_foe, "");
    set_bar_me(G.pFull, G.pMax);
    set_bar_foe(G.aFull, G.aMax);
    layout_items(0, 190, false);
    refresh_sel(-1);
}

static void refresh_debuff(void) {
    set_dialog_h(106);
    set_art(FOE_ART[G.foe][0], 46, 150);
    set_text(g_title, "挑食客人");
    set_text(g_intent, "每 3 回合一次");
    set_text(g_msg, "客人非要点一道超撑的菜");
    set_text(g_hint, "硬吃+6分 或花1轮换点躲");
    static char buf[48];
    int swapMax = 2 + G.star;                              /* 上限随星级增长 */
    snprintf(buf, sizeof(buf), "轮换点 %d/%d", G.swap, swapMax); set_text(g_line1, fit_line(buf, 17));
    set_text(g_line2, "");
    layout_items(2, 190, false);
    set_text(g_item_name[0], "硬吃"); set_text(g_item_sub[0], "你 +6 分");
    set_text(g_item_name[1], "躲掉");
    snprintf(buf, sizeof(buf), "用1点·剩%d", G.swap); set_text(g_item_sub[1], fit_line(buf, 5));
    set_item_ico(0, &gc_ico_meat_dsc);
    set_item_ico(1, &gc_ico_soup_dsc);
    refresh_sel(G.sel);
}

static void refresh_debuff_done(void) {
    set_dialog_h(106);
    set_text(g_title, "事件结果");
    set_text(g_msg, G.eventMsg == 1 ? "躲过，干得漂亮" : "只能硬吃 +6");
    set_text(g_hint, "OK 进入下一回合");
    set_text(g_line1, ""); set_text(g_line2, "");
    layout_items(0, 190, false);
    refresh_sel(-1);
}

static void refresh_over(void) {
    set_dialog_h(106);
    settle_once();
    bool win = (G.winner == 1);
    set_art(FOE_ART[G.foe][2], 46, 130);  /* 得意脸 */
    static char buf[96];
    set_text(g_title, win ? "你赢了！" : "你撑倒了…");
    set_text(g_intent, win ? "把妖怪撑饱了" : "再来一把");
    snprintf(buf, sizeof(buf), "你%d/%d %s%d/%d %d回合",
             G.pFull, G.pMax, FOES[G.foe].name, G.aFull, G.aMax, G.round);
    set_text(g_msg, fit_line(buf, 17));
    if (win) snprintf(buf, sizeof(buf), "★升%d星：极限+5 对手更凶", G.newStar);
    else snprintf(buf, sizeof(buf), "小口吃、多甩锅，看准破绽再下手");
    set_text(g_hint, fit_line(buf, 17));
    set_text(g_line1, "OK 换对手 / 再来");
    set_text(g_line2, "");
    set_text(g_num_me, ""); set_text(g_num_foe, "");
    set_bar_me(0, 1); set_bar_foe(0, 1);
    layout_items(0, 190, false);
    refresh_sel(-1);
}

static void render_current(void) {
    switch (G.phase) {
        case PH_BOOT:         refresh_boot();         break;
        case PH_SETTINGS:     refresh_settings();     break;
        case PH_SETUP:        refresh_setup();        break;
        case PH_PLAY:         refresh_play();         break;
        case PH_COND:         refresh_cond();         break;
        case PH_CHOOSE:       refresh_choose();       break;
        case PH_REVEAL:       refresh_reveal();       break;
        case PH_DEBUFF:       refresh_debuff();       break;
        case PH_DEBUFF_DONE:  refresh_debuff_done();  break;
        case PH_OVER:         refresh_over();         break;
        default: break;
    }
    /* V11 封面层统一显隐：只有封面页显示整屏封面图 + 选中框，其余页隐藏 */
    set_cover_view(G.phase == PH_BOOT, G.sel);
    /* V14 大字 logo：只在选对手页显示（盖住16px文本标题），其余页恢复文本标题 */
    bool show_logo = (G.phase == PH_SETUP);
    if (show_logo != !lv_obj_has_flag(g_logo, LV_OBJ_FLAG_HIDDEN)) {
        if (show_logo) {
            lv_obj_add_flag(g_title, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(g_logo, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_logo, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(g_title, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ===================== 按键分发 ===================== */
static int item_count(void) {
    switch (G.phase) {
        case PH_BOOT:  return 2;
        case PH_SETTINGS: return 3;
        case PH_SETUP: return FOE_NORMAL_N + load_boss();  /* 解锁后5位对手 */
        case PH_PLAY:  return G.handN + 1;   /* 手牌 + 跳过卡 */
        case PH_COND:  return COND_N;        /* V16 调料 5 味 */
        case PH_CHOOSE:return 3;
        case PH_DEBUFF:return 2;
        default: return 0;
    }
}

/* 按键节流：同一键 130ms 内只认一次，避免轻碰连跳、给操作过渡感 */
#define KEY_DEBOUNCE_MS 130
static uint32_t g_last_key_ms = 0;
static bsp_btn_t g_last_key_btn = (bsp_btn_t)-1;

/* 设置项数值增减：edit=0黑屏(开关) 1音量 2亮度 */
static void settings_adjust(int delta) {
    if (g_set_edit == 0) {
        G_SET.screen_off = G_SET.screen_off ? 0 : 1;   // 黑屏是开关，上下都切换
    } else if (g_set_edit == 1) {
        G_SET.volume += delta * 5;
        if (G_SET.volume < 0) G_SET.volume = 0;
        if (G_SET.volume > 100) G_SET.volume = 100;
        guichu_audio_set_volume(G_SET.volume);
    } else if (g_set_edit == 2) {
        G_SET.brightness += delta * 10;
        if (G_SET.brightness < 30) G_SET.brightness = 30; // 别调到全黑看不见
        if (G_SET.brightness > 100) G_SET.brightness = 100;
        bsp_display_backlight((uint8_t)G_SET.brightness);
    }
    settings_save();
}

static void handle_btn(bsp_btn_t btn, bsp_btn_ev_t ev) {
    /* 长按 = 返回：设置编辑中退出编辑；其余回封面 */
    if (ev == BSP_BTN_LONG) {
        if (G.phase == PH_SETTINGS && g_set_edit >= 0) {
            g_set_edit = -1; G.sel = 0;
        } else if (G.phase != PH_BOOT) {
            G.phase = PH_BOOT; G.sel = 0; g_set_edit = -1;
        }
        guichu_audio_sfx(GC_SFX_OK);
        render_current();
        return;
    }
    /* 只认单击，彻底忽略 PRESS（PRESS+CLICK 双事件曾导致点一下跳 2 格） */
    if (ev != BSP_BTN_CLICK) return;
    uint32_t t = now_ms();
    if (btn == g_last_key_btn && (uint32_t)(t - g_last_key_ms) < KEY_DEBOUNCE_MS) return;
    g_last_key_btn = btn; g_last_key_ms = t;

    int n = item_count();
    if (btn == BSP_BTN_UP) {
        if (G.phase == PH_SETTINGS && g_set_edit >= 0) {
            settings_adjust(+1);
        } else if (n > 0) { G.sel--; if (G.sel < 0) G.sel = n - 1; guichu_audio_sfx(GC_SFX_KEY); }
    } else if (btn == BSP_BTN_DOWN) {
        if (G.phase == PH_SETTINGS && g_set_edit >= 0) {
            settings_adjust(-1);
        } else if (n > 0) { G.sel++; if (G.sel >= n) G.sel = 0; guichu_audio_sfx(GC_SFX_KEY); }
    } else if (btn == BSP_BTN_OK) {
        guichu_audio_sfx(GC_SFX_OK);
        switch (G.phase) {
            case PH_BOOT:
                if (G.sel == 0) { G.phase = PH_SETUP; G.sel = 0; }        // 开始游戏 → 选对手
                else { G.phase = PH_SETTINGS; G.sel = 0; g_set_edit = -1; }
                break;
            case PH_SETTINGS:
                if (g_set_edit >= 0) g_set_edit = -1;   // 编辑中再次OK=退出编辑
                else g_set_edit = G.sel;                  // 进入该项编辑
                break;
            case PH_SETUP:       new_game(G.sel);                  break;
            case PH_PLAY:        if (G.sel == G.handN) skip_card(); else use_card(G.sel); break;
            case PH_COND:        G.cond = (G.sel >= 0 && G.sel < COND_N) ? G.sel : 0; G.sel = 0; G.phase = PH_CHOOSE; break;
            case PH_CHOOSE:      choose_dish(G.sel);                  break;
            case PH_REVEAL:      after_reveal();                      break;
            case PH_DEBUFF:      handle_debuff(G.sel == 1 ? 1 : 0);   break;
            case PH_DEBUFF_DONE: after_debuff();                      break;
            case PH_OVER:        G.phase = PH_SETUP; G.sel = 0;        break;  /* 结算后回选对手，不回封面（可直接再战/换对手） */
            default: break;
        }
    }
    render_current();
}

void guichu_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    if (!s_btn_q) return;
    btn_ev_t e = { btn, ev };
    xQueueSend(s_btn_q, &e, 0);
}

/* ===================== 主任务 ===================== */
#define LOOP_MS 25
#define SCREEN_OFF_MS 10000
static void guichu_task(void *arg) {
    (void)arg;
    uint32_t idle_ms = 0;
    bool screen_off = false;
    for (;;) {
        btn_ev_t e;
        bool has = xQueueReceive(s_btn_q, &e, 0) == pdTRUE;
        if (has) {
            if (screen_off) {
                // 黑屏中任意键：先恢复背光，吞掉这次按键(避免黑屏误操作)
                bsp_display_backlight((uint8_t)G_SET.brightness);
                if (G_SET.brightness <= 30) bsp_display_backlight(30);
                screen_off = false;
                idle_ms = 0;
            } else {
                if (bsp_lvgl_lock(200)) {
                    handle_btn(e.btn, e.ev);
                    bsp_lvgl_unlock();
                }
                idle_ms = 0;
            }
        } else {
            idle_ms += LOOP_MS;
            if (G_SET.screen_off && !screen_off && idle_ms >= SCREEN_OFF_MS) {
                bsp_display_backlight(0);   // 纯硬件背光，非 LVGL，不发烫
                screen_off = true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(LOOP_MS));
    }
}

/* ===================== 入口 ===================== */
void guichu_app_start(void) {
    s_btn_q = xQueueCreate(16, sizeof(btn_ev_t));
    g_rng = (uint32_t)now_ms() ^ 0x9e3779b9u;
    settings_load();
    settings_apply();          // 应用保存的亮度/音量
    G.phase = PH_BOOT;         // 开机先进封面
    G.sel = 0;
    g_set_edit = -1;

    if (bsp_lvgl_lock(1000)) {
        build_ui();
        render_current();
        bsp_lvgl_unlock();
    }
    guichu_audio_start();
    guichu_audio_bgm(true);    // 全程循环 BGM
    xTaskCreate(guichu_task, "guichu", 8192, NULL, 5, NULL);
}
