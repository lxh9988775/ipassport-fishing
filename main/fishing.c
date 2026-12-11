/*
 * fishing.c - 钓鱼 v2「竿影浮标」应用层（AI Passport / ESP32-C3, LVGL v9）
 *
 * 职责边界（遵循官方 BSP/应用分层）：
 *   - 游戏"规则与计分"全部在 fishing_logic.c（纯逻辑，可单测）
 *   - 本文件只负责：LVGL 画面、三键交互、音效触发、电量显示、NVS 存档
 *
 * v2 交互（核心玩法：星露谷式收线）：
 *   IDLE    OK 单击=抛竿 / OK 长按=开菜单
 *   BITE    OK 单击=提竿（错过窗口就跑鱼）
 *   REELING 按住 OK=捕捉区上抬，松开=下落 —— 把鱼稳在区内涨进度
 *   CODEX   上下翻鱼种 / OK 单击=看详情 / OK 长按=返回
 *
 * 按键说明：BSP 不提供"松开"事件，这里用 PRESS(按下) 开始长按、CLICK(按下并抬起)
 * 结束长按，既拿到按下瞬间的低延迟，也能可靠知道手已松开。
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_system.h"    /* [DIAG] esp_get_free_heap_size，定位完成后可删 */
#include "esp_random.h"    /* v6 设定3：随机事件检查点概率触发 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "lvgl.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_pins.h"     /* BSP_BTN_MV_TABLE：收线时直接读电压判"手指还在不在" */
#include "bsp_battery.h"
#include "bsp_audio.h"
#include "fishing_logic.h"
#include "fishing_audio.h"
#include "../assets/sprites/sprites.h"
#include "../assets/fishing/sonar_assets.h"   /* v6 鱼探换皮：构建期烘焙的 RGB565 底图 + 四拍鱼 sprite */

/* ===================== 中文字体 ===================== */
/* 屏上文案用中文。LVGL 自带字体不含本游戏用字（实测「钓 鱼 饵 蚯 蚓 竿」等缺字），
 * 故用 lv_font_conv 生成的专用子集字体 assets/fonts/fishing_cjk_16.c。
 * 改文案后同步流程：改文案 -> 跑 tools/gen_font.py -> 跑 tools/check_cjk_coverage.py。 */
LV_FONT_DECLARE(fishing_cjk_16);
LV_FONT_DECLARE(fishing_cjk_12);   /* v5 双行胶囊：16px 字高 20px 会叠字 */

static void use_cjk(lv_obj_t *o) {
    lv_obj_set_style_text_font(o, &fishing_cjk_16, LV_PART_MAIN | LV_STATE_DEFAULT);
}
static void use_cjk12(lv_obj_t *o) {
    lv_obj_set_style_text_font(o, &fishing_cjk_12, LV_PART_MAIN | LV_STATE_DEFAULT);
}

/* ===================== 屏幕布局 ===================== */
#define SCR_W 240
#define SCR_H 320
#define HUD_H 22

/* v5 像素硬边色板（效果图 tools/build_fishing_c2_concept.py 同一套） */
#define PANEL_C  lv_color_make(16, 32, 54)
#define PANEL2_C lv_color_make(24, 46, 74)
#define WHITE_C  lv_color_make(232, 240, 248)
#define MUTED_C  lv_color_make(140, 164, 190)
#define GOLD_C   lv_color_make(238, 190, 96)
#define TEAL_C   lv_color_make(108, 190, 174)
#define RED_C    lv_color_make(198, 76, 104)

/* v6 鱼探换皮（纯渲染坐标；fishing_logic.c 的 0..1000 定点口径不变）。
 * 试玩母版是 240x320 绝对坐标，g_reel 容器起点 y=HUD_H(22)，
 * 所以下面所有 y 都减掉 HUD_H —— 否则真机会整体比试玩页低 22px。 */
#define SONAR_X 8
#define SONAR_Y (38 - HUD_H)
#define SONAR_W 112
#define SONAR_H 250
#define CTRL_X  128
#define CTRL_Y  (38 - HUD_H)
#define CTRL_W  108
#define CTRL_H  250
#define ECHO_N  104          /* 历史回波：5.2 秒 @50ms，少了拱形读不出来 */
#define ECHO_STEP_MS 50

/* 收线轨道像素区域（内嵌在右侧控鱼台里） */
#define TRK_X 164
#define TRK_W 32
#define TRK_Y (136 - HUD_H)
#define TRK_H 118
/* 线轮像素区域（v5 收线进度的视觉位置） */
#define PRG_X 139
#define PRG_W 10
#define PRG_Y (136 - HUD_H)
#define PRG_H 118

/* 钓场道具（竿 / 线 / 漂 / 饵）落点。全部是"场景内相对坐标"。
 *
 * 尺寸不是美术原稿尺寸：原稿只有 12~24px，直接摆进 240×320 像一粒沙。
 * tools/gen_sprites.py 的 PROPS 表已把竿/漂/饵按 3× NEAREST 放大并整体旋转
 * （先放大再旋转，斜边是 3px 台阶，符合像素风），这里写死的是烘焙后的结果：
 *   竿 60×(51~63)、漂 24×32、饵 32×32 —— 改尺寸要连着那张表一起改。
 *
 * ROD_W 取 60：三根竿烘焙后宽度都是 60，所以竿尖可以共用一个相对偏移，
 * 换竿时鱼线起点不用重算。 */
#define ROD_X       8
#define ROD_Y       116
#define ROD_W       60
#define ROD_TIP_DX  (ROD_W - 6)   /* 竿尖 ≈ 旋转包围盒右上角 */
#define ROD_TIP_DY  6
/* 上机测试：悬浮鱼竿换成「小人坐船扬杆」贴图，船浮在水面上。
 * 贴图 76x52（工具 tools/gen_angler_boat.py 烘焙），竿尖在贴图右上 (68,6)。
 * 放在原 ROD 位置附近，让鱼线起点接到竿尖、浮漂仍在右侧水面。 */
#define ANGLER_X     30
#define ANGLER_Y     156      /* 场景内：船底贴水面（全屏 y≈218 - HUD 22 - 船高52 ≈ 144，留一点吃水） */
#define ANGLER_TIP_DX 68
#define ANGLER_TIP_DY 6

#define FLOAT_X     150
#define FLOAT_W     24
#define FLOAT_Y     146           /* 浮漂顶部贴在水平线上 */
#define FLOAT_CAST_Y (FLOAT_Y - 40)   /* 抛竿中：还在空中 */
#define FLOAT_BITE_Y (FLOAT_Y + 8)    /* 咬钩：下沉一下 */
#define BAIT_DY     29            /* 饵吊在漂下：漂高 32 - 3 */

/* ===================== 钓点氛围：时段 / 天气（纯视觉） =====================
 *
 * 为什么用"游戏内时钟"而不是真实时间：这台机器是纯离线玩法，没有 RTC 也没有 SNTP，
 * 固件里唯一能拿到的时钟是开机以来的单调毫秒（xTaskGetTickCount）。所以这里定义
 * 一条"钓鱼日"：1 个游戏小时 = 1 分钟真实时间，24 个游戏小时 = 1 个钓鱼日（现实
 * 24 分钟走完一昼夜）。重启后重新开始 —— 离线设备没有别的时间可依。
 *
 * 天气按"钓鱼日"序号做确定性整数散列：同一天永远是同一种天气，隔天轮换。
 *
 * 红线：这块只影响观感。咬钩时长、鱼种分布、得分倍率一律不动，
 * fishing_logic.c 一个字节都没改过。 */
#define ENV_HOUR_MS   60000u              /* 1 个游戏小时 = 1 分钟真实时间 */
#define ENV_DAY_MS    (24u * ENV_HOUR_MS) /* 1 个钓鱼日 = 24 分钟真实时间 */
#define ENV_RAIN_DROPS 14                 /* 雨丝条数（静态，不做动画） */

/* ===================== 时钟 / NVS ===================== */
static uint32_t now_ms(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

#define NVS_NS   "fishing"
#define NVS_KEY  "save"     /* 版本化存档 blob，见 fishing_logic.c 的说明 */
#define NVS_KEY_SND "snd"   /* 声音开关（u8：1=开 0=关）。刻意和游戏进度分开存，
                             * 这样加"设置"不用动存档结构，老存档照旧能读。 */

/* 读存档：失败就当新号，不崩 */
static void nvs_load_save(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    size_t len = 0;
    if (nvs_get_blob(h, NVS_KEY, NULL, &len) == ESP_OK && len > 0) {
        uint8_t *buf = (uint8_t *)malloc(len);
        if (buf) {
            if (nvs_get_blob(h, NVS_KEY, buf, &len) == ESP_OK) {
                fishing_save_apply(buf, (int)len);   /* 内含版本校验与迁移 */
            }
            free(buf);
        }
    }
    nvs_close(h);
}

static void nvs_save_now(void) {
    uint8_t buf[768];   /* v5 schema3 = 20 + 64*11 = 724B，v4 的 512 装不下 */
    int n = fishing_save_serialize(buf, (int)sizeof(buf));
    if (n <= 0) return;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, NVS_KEY, buf, (size_t)n);
    nvs_commit(h);
    nvs_close(h);
}

/* 赛事段位/最高分符号。必须在 nvs_load_tourney() 之前定义（C 先定义后使用）。 */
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

/* 声音开关的读写。用 READWRITE 打开（命名空间不存在时会自动建），
 * 读不到 key 就保持默认"开"——不能因为没存过就把用户的声音关掉。 */
static void nvs_load_sound(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    uint8_t v = 1;
    if (nvs_get_u8(h, NVS_KEY_SND, &v) == ESP_OK) {
        fishing_audio_set_muted(v == 0);
    }
    nvs_close(h);
}

static void nvs_save_sound(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NVS_KEY_SND, fishing_audio_is_muted() ? 0 : 1);
    nvs_commit(h);
    nvs_close(h);
}

/* ===================== sprite 查表 ===================== */
static const lv_image_dsc_t *const FISH_IMG[FISH_SPECIES_COUNT] = {
    &fish_baitiao, &fish_jiyu, &fish_luofei, &fish_lianyu, &fish_bianyu, &fish_caoyu,
    &fish_liyu, &fish_qingyu, &fish_makou, &fish_huangsang, &fish_qiaozui, &fish_luyu,
    &fish_guiyu, &fish_nianyu, &fish_junyu, &fish_ganyu, &fish_xiaohuang, &fish_daiyu,
    &fish_bayu, &fish_bimu, &fish_shiban, &fish_jinqiang, &fish_qiyu, &fish_xiaosha,
    &fish_ziyu, &fish_heidiao, &fish_haiman,
};
static const lv_image_dsc_t *const SIL_IMG[FISH_SPECIES_COUNT] = {
    &sil_baitiao, &sil_jiyu, &sil_luofei, &sil_lianyu, &sil_bianyu, &sil_caoyu,
    &sil_liyu, &sil_qingyu, &sil_makou, &sil_huangsang, &sil_qiaozui, &sil_luyu,
    &sil_guiyu, &sil_nianyu, &sil_junyu, &sil_ganyu, &sil_xiaohuang, &sil_daiyu,
    &sil_bayu, &sil_bimu, &sil_shiban, &sil_jinqiang, &sil_qiyu, &sil_xiaosha,
    &sil_ziyu, &sil_heidiao, &sil_haiman,
};
/* 图鉴列表 34x32 缩略图：NEAREST 等比居中，禁止拉伸 */
static const lv_image_dsc_t *const THUMB_FISH_IMG[FISH_SPECIES_COUNT] = {
    &thumb_fish_baitiao, &thumb_fish_jiyu, &thumb_fish_luofei, &thumb_fish_lianyu,
    &thumb_fish_bianyu, &thumb_fish_caoyu, &thumb_fish_liyu, &thumb_fish_qingyu,
    &thumb_fish_makou, &thumb_fish_huangsang, &thumb_fish_qiaozui, &thumb_fish_luyu,
    &thumb_fish_guiyu, &thumb_fish_nianyu, &thumb_fish_junyu, &thumb_fish_ganyu,
    &thumb_fish_xiaohuang, &thumb_fish_daiyu, &thumb_fish_bayu, &thumb_fish_bimu,
    &thumb_fish_shiban, &thumb_fish_jinqiang, &thumb_fish_qiyu, &thumb_fish_xiaosha,
    &thumb_fish_ziyu, &thumb_fish_heidiao, &thumb_fish_haiman,
};
static const lv_image_dsc_t *const THUMB_SIL_IMG[FISH_SPECIES_COUNT] = {
    &thumb_sil_baitiao, &thumb_sil_jiyu, &thumb_sil_luofei, &thumb_sil_lianyu,
    &thumb_sil_bianyu, &thumb_sil_caoyu, &thumb_sil_liyu, &thumb_sil_qingyu,
    &thumb_sil_makou, &thumb_sil_huangsang, &thumb_sil_qiaozui, &thumb_sil_luyu,
    &thumb_sil_guiyu, &thumb_sil_nianyu, &thumb_sil_junyu, &thumb_sil_ganyu,
    &thumb_sil_xiaohuang, &thumb_sil_daiyu, &thumb_sil_bayu, &thumb_sil_bimu,
    &thumb_sil_shiban, &thumb_sil_jinqiang, &thumb_sil_qiyu, &thumb_sil_xiaosha,
    &thumb_sil_ziyu, &thumb_sil_heidiao, &thumb_sil_haiman,
};
static const lv_image_dsc_t *const BG_IMG[FISH_SPOT_COUNT] = {
    &bg_pond, &bg_river, &bg_sea, &bg_estuary, &bg_pier,
};
static const lv_image_dsc_t *const THUMB_BG_IMG[FISH_SPOT_COUNT] = {
    &thumb_pond, &thumb_river, &thumb_sea, &thumb_estuary, &thumb_pier,
};
/* 钓场里真正会画出来的道具：手上的竿 + 挂在钩上的饵。
 * 这两组图一直在 sprites.h 里，但 v2 的界面从来没引用过 —— 换竿换饵只有
 * 菜单文字变、画面一动不动，玩家会以为没生效。 */
/* 上机测试：钓场鱼竿固定为小人坐船扬杆贴图，原 ROD_IMG 换竿数组已移除。
 * 巨物竿图标待美术确认后补 rod_heavy；恢复换竿显示时再补回数组。 */
static const lv_image_dsc_t *const BAIT_IMG[FISH_BAIT_COUNT] = { &bait_worm, &bait_dough, &bait_spinner };

/* ===================== UI 对象 ===================== */
/*
 * 屏幕布局有两条硬约束，改坐标前务必先读：
 *   1) 屏只有 240px 宽，四角还有 30px 圆角遮罩（BSP_LVGL_SCREEN_RADIUS），
 *      被遮区域一律涂黑 —— 顶部 y=4 那一行实际只剩 x∈[16,223] 可见。
 *   2) 中文 16px 一个字，四个中文标签横排就是 128px 起，塞不下。
 * 所以顶栏只放三项："得分 / 最高 / 电池图形+百分比"，钓点名改挂场景面板右上角。
 * 改完必须跑 tools/check_ui_layout.py（出屏/被圆角切/互相压住 都会报出来）。
 */
static lv_obj_t *g_bg          = NULL;   /* 背景（按钓点切换） */
static lv_obj_t *g_lbl_score   = NULL;
static lv_obj_t *g_lbl_high    = NULL;
static lv_obj_t *g_lbl_batt    = NULL;   /* 电量百分比数字（单位由电池图形表达） */
static lv_obj_t *g_batt_body   = NULL;   /* 电池外壳 */
static lv_obj_t *g_batt_fill   = NULL;   /* 电池内部电量条 */
static lv_obj_t *g_batt_nub    = NULL;   /* 电池正极凸点 */
static lv_obj_t *g_lbl_spot    = NULL;   /* 钓场名（场景左上角双行胶囊第 1 行） */
static lv_obj_t *g_lbl_subspot = NULL;   /* 标点 + 主出鱼钩子（第 2 行） */
static lv_obj_t *g_spot_cap    = NULL;   /* 双行胶囊底 */
static lv_obj_t *g_lbl_hint    = NULL;   /* 底部提示 */

/* 钓鱼场景 */
static lv_obj_t *g_scene       = NULL;
static lv_obj_t *g_rod         = NULL;   /* 手里的鱼竿（随鱼竿选择切换） */
static lv_obj_t *g_line        = NULL;   /* 鱼线：竿尖 -> 浮漂，2 个点 */
static lv_obj_t *g_floatbob    = NULL;
static lv_obj_t *g_bait        = NULL;   /* 钩上的饵（随饵料选择切换） */
static lv_obj_t *g_fish_scene  = NULL;

/* 氛围层：时段 + 天气。g_tint 盖在背景图之上、场景面板之下（z 序靠创建顺序），
 * 所以只压背景、不会盖住竿和浮漂；雨丝同理，是"落在场景前面"的雨。 */
static lv_obj_t *g_tint        = NULL;                 /* 全屏染色层 */
static lv_obj_t *g_rain[ENV_RAIN_DROPS] = { 0 };        /* 雨丝：静态短线 */
static lv_point_precise_t g_rain_pts[ENV_RAIN_DROPS][2];
static lv_obj_t *g_lbl_env     = NULL;                 /* 左上角「时段 · 天气」 */
static lv_point_precise_t g_line_pts[2];

/* 收线界面（v6：左鱼探 / 右控鱼台，全部是显示对象，玩法读的仍是 st->reel_*） */
static lv_obj_t *g_reel        = NULL;
static lv_obj_t *g_zone        = NULL;
static lv_obj_t *g_zone_fill   = NULL;
static lv_obj_t *g_fishmark    = NULL;
static lv_obj_t *g_prg_fill    = NULL;
static lv_obj_t *g_lbl_reel    = NULL;   /* 鱼名 */
static lv_obj_t *g_lbl_gear    = NULL;   /* 四拍徽章文字 */
static lv_obj_t *g_lbl_pct     = NULL;   /* 收线百分比 */
static lv_obj_t *g_sonar_depth = NULL;   /* 声呐窗右上角当前深度 */
static lv_obj_t *g_sonar_bg    = NULL;   /* 112x250 RGB565 静态底图，永不 recolor */
static lv_obj_t *g_sonar_line  = NULL;   /* 浮漂 -> 鱼的 1px 线 */
static lv_obj_t *g_sonar_fish  = NULL;   /* 15x10 像素鱼，四拍切图 */
static lv_obj_t *g_echo[ECHO_N];         /* 104 个 1x3 回波点，循环复用 */
static lv_obj_t *g_ctrl_bg     = NULL;   /* 108x250 RGB565 静态底图：像素 bevel 框架 + 静态中文，永不 recolor */
static lv_obj_t *g_seg[10];              /* 分段进度（叠在底图槽上） */
static lv_obj_t *g_phase_badge = NULL;   /* 四拍色徽章（叠在底图鱼名槽上） */
static lv_obj_t *g_gear0       = NULL;   /* 竿速按钮选中绿块（叠在底图按钮 bevel 内） */
static lv_obj_t *g_gear1       = NULL;

/* === TOURNAY_PATCH v1 === 赛事外壳（UI 层，不动 fishing_logic 的玩法/存档）
 * 赛事 = 限时计分模式：进赛事后现有钓鱼流程完全不变，每次上鱼把分累加到
 * s_tn.score，倒计时到 0 弹证书页。段位/积分存独立 NVS key，不碰存档 blob。 */
typedef struct {
    bool   on;            /* 赛事进行中 */
    bool   master;        /* v6 设定4：true=大师赛（冲数量+总重，对比幽灵），false=段位赛 */
    int    remain_ms;     /* 剩余毫秒 */
    int    score;         /* 本场累计得分 */
    int    catches;       /* 本场上鱼数 */
    int    weight_g;      /* v6 大师赛：本场累计总重（克） */
    int    species_bits;  /* 本场鱼种位图（bit i = 鱼 i），27 种放得下 */
    int    end_ms;        /* 结束时间戳（用于证书页用时） */
} tourney_t;
static tourney_t s_tn = { false, false, 0, 0, 0, 0, 0, 0 };
#define TOURNEY_DURATION_MS 90000    /* 90 秒（用户 2026-12-09 定：3 分钟太长） */
/* === TOURNEY_FEEDBACK_PATCH v1 === 赛事准备页标志：
 * true = 玩家在菜单选了「赛事」但还没按 OK 开钓，此时显示准备页。
 * 单独放，不改 tourney_t 结构（避免动 NVS/存档相关的初始化）。 */
static bool s_tn_starting = false;

/* 上鱼结算 */
static lv_obj_t *g_result      = NULL;
static lv_obj_t *g_res_img     = NULL;
static lv_obj_t *g_res_name    = NULL;
static lv_obj_t *g_res_info    = NULL;

/* 赛事证书页 */
static lv_obj_t *g_award       = NULL;
static lv_obj_t *g_award_cup   = NULL;
static lv_obj_t *g_award_title = NULL;
static lv_obj_t *g_award_rank  = NULL;
static lv_obj_t *g_award_sub   = NULL;
static lv_obj_t *g_award_pts   = NULL;
static lv_obj_t *g_award_stats = NULL;

/* 赛事准备页（进入赛事先弹，按 OK 才开钓） */
static lv_obj_t *g_tn_start = NULL;
static lv_obj_t *g_tn_title = NULL;   /* 大师赛时改文案 */
static lv_obj_t *g_tn_line1 = NULL;
static lv_obj_t *g_tn_line2 = NULL;

/* v6 牧场档位选择 / 退场结算：复用 g_tn_start 面板的三种临时状态（互斥）。
 * s_ranch_pick=选门票档位；s_ranch_show=展示退场结算；两者与 s_tn_starting 不会同时为真。 */
static bool  s_ranch_pick      = false;
static int  s_ranch_tier     = 2;    /* 默认选中 800 档 */
static bool  s_ranch_show     = false;
static int  s_ranch_seen_seq  = 0;   /* 已展示过的结算 seq，避免重复弹 */

/* v6 设定4：鱼竿属性升级页。UI 外壳标志，不进底层 fishing state machine。
 * s_rod_attr_open=true 时 show_only(10)，底层停在 STATE_MENU。 */
static lv_obj_t *g_rod_attr = NULL;
static bool s_rod_attr_open = false;
static int  s_rod_attr_rod = 0;    /* 当前查看的竿 */
static int  s_rod_attr_sel = 0;    /* 当前选中的属性行 0..3 */
static lv_obj_t *g_ra_title = NULL;
static lv_obj_t *g_ra_rows[ROD_ATTR_COUNT];        /* 属性名 label */
static lv_obj_t *g_ra_desc[ROD_ATTR_COUNT];        /* 属性说明 label */
static lv_obj_t *g_ra_price[ROD_ATTR_COUNT];       /* 金币价格 label */
static lv_obj_t *g_ra_pips[ROD_ATTR_COUNT][ROD_ATTR_MAX_LEVEL]; /* 分段等级 pip 色块 */
static lv_obj_t *g_ra_coin[ROD_ATTR_COUNT];        /* 金币图标（圆角色块） */
static lv_obj_t *g_ra_selbar = NULL;
static lv_obj_t *g_ra_coins = NULL;                /* 竿名芯片 */
static int s_ra_pip_last[ROD_ATTR_COUNT];          /* pip 缓存：只在等级变化时改色 */
static int s_ra_sel_last = -1;

/* v6 设定3：随机事件横幅。挂最外层 scr，平时隐藏；事件进行中在场景/收线页顶部显示。
 * 窄条不透明，绝不整屏半透明（发烫铁律）。 */
static lv_obj_t *g_fx_banner = NULL;
static lv_obj_t *g_fx_banner_txt = NULL;
/* 事件三段式 UI 状态：0=无 1=预警(5s) 2=持续 3=结束提示(2s) */
static int  s_fx_phase = 0;
static int  s_fx_warn_left_ms = 0;
static int  s_fx_done_left_ms = 0;
static int  s_fx_check_ms = 0;       /* 下次检查点时间戳 */
static const char *const FX_NAME[5] = { "", "山洪泄流", "鱼群洄游", "黄金时刻", "寒潮来袭" };
#define FX_WARN_MS  5000
#define FX_DONE_MS  2000
#define FX_DURATION_MS 120000        /* 持续 2 分钟（设定3：2~3分钟） */
#define FX_CHECK_INTERVAL_MS 60000   /* 每 60 秒一个检查点 */
#define FX_TRIGGER_PCT 0             /* [临时诊断] 0=关闭随机事件触发；确认后改回 45 */

/* 主循环节奏：fx_tick 与主任务共用，必须定义在 fx_tick 之前。
 * 收线期 10ms（100Hz 按键采样），其他状态 20ms 省电。 */
#define LOOP_IDLE_MS     20
#define LOOP_REELING_MS  10

/* 菜单：5 项玩法设置 + 声音 + 赛事 + 设定4两项（竿属性/大师赛）= 9 行。
 * 声音只有开/关两态，单击直接切，不进编辑态。
 * v6 设定4：行 7=鱼竿属性（进升级页）、行 8=大师赛（进幽灵挑战准备页）。 */
#define MENU_ROWS 9
static lv_obj_t *g_menu        = NULL;
static lv_obj_t *g_menu_rows[MENU_ROWS];   /* 右侧 value label（真实游戏状态） */
static lv_obj_t *g_menu_keys[MENU_ROWS];   /* 左侧 key label（固定文案） */
static lv_obj_t *g_menu_selbar = NULL;   /* 选中行左侧 3px 红竖条 */
static lv_obj_t *g_menu_cards[MENU_ROWS];  /* 卡片：选中态=切换自身底色，不用覆盖色块盖字 */
static lv_obj_t *g_menu_subtitle = NULL;
static int g_menu_idx = 0;
static int g_menu_sel_last = -1;         /* 选中态缓存：只在 idx 变化时碰 LVGL */
static int g_menu_edit = 0;   /* 是否进入编辑某项 */

/* 图鉴 */
static lv_obj_t *g_codex       = NULL;
static lv_obj_t *g_cdx_img     = NULL;
static lv_obj_t *g_cdx_name    = NULL;
static lv_obj_t *g_cdx_meta    = NULL;   /* 已收录：最大纪录 + 钓获数；未收录：稀有度 + 栖息地 */
static lv_obj_t *g_cdx_hist    = NULL;   /* ③履历：首次第 N 日 · 首捕标点（已收录才显示） */
static lv_obj_t *g_cdx_size    = NULL;   /* 体长范围 + 偏好饵料（收录与否都显示，是"怎么钓"的提示） */
static lv_obj_t *g_cdx_desc    = NULL;
static lv_obj_t *g_cdx_lore    = NULL;   /* 性格钩子：这鱼什么脾气（新增，纯文案） */
static lv_obj_t *g_cdx_mile    = NULL;   /* 收集里程碑：下一个里程碑叫什么、还差几种 */
static lv_obj_t *g_cdx_prog    = NULL;

/* v5 C+2 新页面：选钓场 / 选标点 / 图鉴列表 */
static lv_obj_t *g_spot_pick   = NULL;
static lv_obj_t *g_spot_rows[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_thumbs[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_names[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_subs[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_hooks[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_new[FISH_SPOT_COUNT + 1];  /* +1=海洋牧场行 */
static lv_obj_t *g_spot_selbar = NULL;
static int g_spot_pick_idx = 0;   /* 选钓场页光标（含未解锁场，只查看不进入） */

static lv_obj_t *g_sub_pick    = NULL;
static lv_obj_t *g_sub_title   = NULL;
static lv_obj_t *g_sub_cards[2];
static lv_obj_t *g_sub_names[2];
static lv_obj_t *g_sub_fish[2];
static lv_obj_t *g_sub_hooks[2];
static lv_obj_t *g_sub_marks[2];

#define CODEX_LIST_ROWS 4
static lv_obj_t *g_cdx_list    = NULL;
static lv_obj_t *g_cdx_l_img[CODEX_LIST_ROWS];
static lv_obj_t *g_cdx_l_name[CODEX_LIST_ROWS];
static lv_obj_t *g_cdx_l_where[CODEX_LIST_ROWS];
static lv_obj_t *g_cdx_l_when[CODEX_LIST_ROWS];
static lv_obj_t *g_cdx_l_size[CODEX_LIST_ROWS];

/* ===================== 按键队列 ===================== */
typedef struct { bsp_btn_t btn; bsp_btn_ev_t ev; } btn_ev_t;
static QueueHandle_t s_btn_q = NULL;

static int g_batt_soc = -1;
static int g_last_batt_ms = 0;
static int g_last_save_ms = 0;

/* ===================== 工具 ===================== */
static lv_obj_t *make_label(lv_obj_t *parent, const char *txt, int x, int y, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_pos(l, x, y);
    use_cjk(l);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

/* 像素硬边面板：外 1px 深色 + 内亮边，直角、零内边距。
 * lv_obj_create() 默认带约 13px padding，不清零所有子元素都会右下偏 —— 这里统一处理。 */
static lv_obj_t *make_panel(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t fill) {
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_size(p, w, h);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_style_bg_color(p, fill, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p, lv_color_make(120, 156, 190), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

/* v6 鱼探：无描边的小色块（回波点 / 分段进度 / 徽章），全部不透明 RGB565 色，
 * 不产生 alpha 混合；尺寸就是实际像素，绝不设 240x320 固定大小。 */
static lv_obj_t *make_box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t fill) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_bg_color(o, fill, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* ===================== v6 设计语言：切角/分层/pip/金币色块 =====================
 * 全部用不透明 RGB565 make_box 拼出，无新增贴图、无 alpha 混合、无字库符号。
 * 四角用底色小方块盖出"切角"观感（金框是 2px 线，角上盖 5x5 底色块）。 */
#define CLR_GOLD      lv_color_make(238, 190, 96)
#define CLR_GOLD_HI   lv_color_make(226, 178, 82)
#define CLR_GOLD_DK   lv_color_make(120, 84, 36)
#define CLR_BADGE_BG  lv_color_make(70, 52, 30)
#define CLR_PIP_OFF   lv_color_make(38, 60, 84)
#define CLR_CARD_BG   lv_color_make(8, 24, 48)

/* 分层切角外框：外金框→内暗金线，四角盖底色形成切角。x0,y0,x1,y1 为面板内坐标 */
static void make_chamfer_frame(lv_obj_t *p, int x0, int y0, int x1, int y1) {
    /* 外金框（2px） */
    make_box(p, x0, y0, x1 - x0, 2, CLR_GOLD);
    make_box(p, x0, y1 - 2, x1 - x0, 2, CLR_GOLD);
    make_box(p, x0, y0, 2, y1 - y0, CLR_GOLD);
    make_box(p, x1 - 2, y0, 2, y1 - y0, CLR_GOLD);
    /* 内暗金线（1px，缩进 5px） */
    make_box(p, x0 + 5, y0 + 5, x1 - x0 - 10, 1, CLR_GOLD_DK);
    make_box(p, x0 + 5, y1 - 6, x1 - x0 - 10, 1, CLR_GOLD_DK);
    make_box(p, x0 + 5, y0 + 5, 1, y1 - y0 - 10, CLR_GOLD_DK);
    make_box(p, x1 - 6, y0 + 5, 1, y1 - y0 - 10, CLR_GOLD_DK);
    /* 四角盖底色 → 切角观感（盖住外框角 + 内线角） */
    make_box(p, x0, y0, 5, 5, CLR_CARD_BG);
    make_box(p, x1 - 5, y0, 5, 5, CLR_CARD_BG);
    make_box(p, x0, y1 - 5, 5, 5, CLR_CARD_BG);
    make_box(p, x1 - 5, y1 - 5, 5, 5, CLR_CARD_BG);
}

/* 金色标题带：上段亮金 + 下段暗金 + 底亮线，返回标题文字应放的 y */
static void make_title_band(lv_obj_t *p, int x0, int y0, int w, int h,
                            const char *text, lv_obj_t **label_out) {
    int mid = y0 + h / 2;
    make_box(p, x0, y0, w, mid - y0, CLR_GOLD_HI);
    make_box(p, x0, mid, w, y0 + h - mid, CLR_GOLD_DK);
    make_box(p, x0 + 4, y0 + h, w - 8, 1, CLR_GOLD);
    /* 标题文字按实际字宽居中（16px 中文字库，用 strlen 估字节不可靠 → 用 label 宽度） */
    lv_obj_t *l = make_label(p, text, x0, y0 + (h - 20) / 2, CLR_CARD_BG);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    use_cjk(l);
    if (label_out) *label_out = l;
}

/* 分段 pip 条：n 格，返回数组首指针（调用方存起来，升级时只改颜色） */
static void make_pip_bar(lv_obj_t *p, int x, int y, int n, int cell_w, int cell_h,
                         lv_obj_t *pips[]) {
    for (int k = 0; k < n; ++k) {
        pips[k] = make_box(p, x + k * (cell_w + 3), y, cell_w, cell_h, CLR_PIP_OFF);
    }
}

/* ===================== 只在"真的变了"才写给 LVGL =====================
 * 主循环 20ms/帧，原来各 refresh_* 是无条件写的，代价很大：
 *   - lv_label_set_text() 每次都会重新排字形（16px 中文子集，最贵的一项）；
 *   - lv_image_set_src() 没有"src 相同就返回"的短路（LVGL 9.5 的
 *     lv_image_set_src 首尾各一次无条件 invalidate），240x320 背景图
 *     每帧就是 153,600 字节的重绘 —— 场景页因此一直在整屏重画。
 * 用控件现值比较而不是影子变量：g_lbl_score 会被场景/收线/结算三处写，
 * 影子变量容易失同步，跟 LVGL 自己的值比一定不会漏画。 */
static bool set_text_cached(lv_obj_t *lbl, const char *txt) {
    if (!lbl || !txt) return false;
    const char *cur = lv_label_get_text(lbl);
    if (cur && strcmp(cur, txt) == 0) return false;   /* 没变：一个 LVGL API 都不调 */
    lv_label_set_text(lbl, txt);
    return true;
}

/* 图片按【业务键】缓存（钓点/鱼种/是否已收录），不依赖 lv_img_get_src()。
 * 每个 key 配一个 static int 影子（-99 = 还没画过）。 */
static bool set_img_by_key(lv_obj_t *img, int *cache, int key, const lv_image_dsc_t *dsc) {
    if (!img || !dsc || !cache || *cache == key) return false;
    *cache = key;
    lv_img_set_src(img, dsc);
    return true;
}

/* 标点主出鱼提示：从 gold_a 里取前两条鱼名，拼「泥滩 · 鲈鱼/鲻鱼」。
 * 鱼种数、标点鱼掩码都从逻辑层接口取，不在 UI 写死 24/27/10。 */
static void subspot_hint(int ss, char *buf, int cap) {
    buf[0] = '\0';
    const subspot_cfg_t *info = fishing_subspot_info(ss);
    if (!info || cap <= 0) return;
    const char *names[2] = { NULL, NULL };
    int n = 0;
    for (int i = 0; i < FISH_SPECIES_COUNT && n < 2; ++i) {
        if ((info->gold_a & (1u << (unsigned)i)) == 0) continue;
        const fish_species_t *f = fishing_species_info(i);
        if (f) names[n++] = f->name;
    }
    if (n == 0) snprintf(buf, (size_t)cap, "普通水域");
    else if (n == 1) snprintf(buf, (size_t)cap, "%s", names[0]);
    else snprintf(buf, (size_t)cap, "%s/%s", names[0], names[1]);
}

/* ===================== UI 构造 ===================== */
static void build_ui(void) {
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    /* 背景图（像素场景，随钓点切换） */
    g_bg = lv_img_create(scr);
    lv_img_set_src(g_bg, BG_IMG[0]);
    lv_obj_set_pos(g_bg, 0, 0);

    /* ---- 氛围层（时段/天气） ----
     * 顺序就是 z 序：g_bg → g_tint → 雨丝 → …… → g_scene。
     * 所以染色层和雨丝都压在背景上、又在场景面板之下，竿/浮漂/鱼不会被染到。
     * 雨丝是静态短线（不做下落动画）：一帧一帧挪位置就是每帧 invalidate，
     * 那是这套代码里最不能碰的性能命门。 */
    g_tint = lv_obj_create(scr);
    lv_obj_set_size(g_tint, SCR_W, SCR_H);
    lv_obj_set_pos(g_tint, 0, 0);
    lv_obj_set_style_bg_color(g_tint, lv_color_make(0, 0, 0), 0);
    lv_obj_set_style_bg_opa(g_tint, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_tint, 0, 0);
    lv_obj_set_style_radius(g_tint, 0, 0);
    lv_obj_set_style_pad_all(g_tint, 0, 0);
    lv_obj_clear_flag(g_tint, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < ENV_RAIN_DROPS; ++i) {
        int rx = 12 + (i * 17) % 228;      /* 横向铺开 */
        int ry = 28 + (i * 61) % 268;      /* 高度错开，避免排成整齐的栅栏 */
        g_rain_pts[i][0].x = rx;
        g_rain_pts[i][0].y = ry;
        g_rain_pts[i][1].x = rx - 6;       /* 斜向左下，像正在落的雨 */
        g_rain_pts[i][1].y = ry + 16;
        g_rain[i] = lv_line_create(scr);
        lv_obj_set_pos(g_rain[i], 0, 0);
        lv_obj_set_style_line_width(g_rain[i], 1, 0);
        lv_obj_set_style_line_color(g_rain[i], lv_color_make(205, 222, 245), 0);
        lv_obj_set_style_line_opa(g_rain[i], 120, 0);
        lv_line_set_points(g_rain[i], g_rain_pts[i], 2);
        lv_obj_add_flag(g_rain[i], LV_OBJ_FLAG_HIDDEN);   /* 默认不下雨 */
    }

    /* ---- 顶栏 HUD ----
     * 屏只有 240px 宽、左右还被圆角各吃掉约 16px，所以刻意只放三项：
     *   左「得分」 · 中「最高」 · 右「电池图形 + 百分比」
     * 电量不再写「电量」二字 —— 电池图形本身就是单位，省下的宽度留给分数。
     * 三项最坏（得分/最高各四位、电量 100）合计约 181px，落在可见区 x∈[17,223] 内。 */
    lv_obj_t *hud = lv_obj_create(scr);
    lv_obj_set_size(hud, SCR_W, HUD_H + 2);   /* 文字底边在 y=24，底板盖到 24 */
    lv_obj_set_pos(hud, 0, 0);
    lv_obj_set_style_bg_color(hud, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(hud, 150, 0);
    lv_obj_set_style_border_width(hud, 0, 0);
    lv_obj_set_style_radius(hud, 0, 0);
    lv_obj_set_style_pad_all(hud, 0, 0);
    lv_obj_clear_flag(hud, LV_OBJ_FLAG_SCROLLABLE);
    (void)hud;

    g_lbl_score = make_label(scr, "得分 0", 17, 4, lv_color_white());
    /* 顶栏中间项：平时显示金币余额（卖鱼进账/牧场门票/竿升级都花它）。
     * 赛事/牧场进行中由 refresh_ui 末尾改写为倒计时，结束后自动恢复金币。 */
    g_lbl_high  = make_label(scr, "金币 0", 96, 4, lv_color_white());

    /* 电池：壳 + 内部电量条 + 正极凸点。
     * 不用 LV_SYMBOL_BATTERY_* —— 本应用把文字字体换成了 fishing_cjk_16（.fallback
     * 为 NULL），内置符号字形取不到，画出来是空的。 */
    g_batt_body = lv_obj_create(scr);
    lv_obj_set_size(g_batt_body, 12, 8);
    lv_obj_set_pos(g_batt_body, 176, 9);
    lv_obj_set_style_bg_opa(g_batt_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(g_batt_body, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_batt_body, 1, 0);
    lv_obj_set_style_radius(g_batt_body, 1, 0);
    lv_obj_set_style_pad_all(g_batt_body, 0, 0);
    lv_obj_clear_flag(g_batt_body, LV_OBJ_FLAG_SCROLLABLE);

    g_batt_fill = lv_obj_create(g_batt_body);
    lv_obj_set_size(g_batt_fill, 10, 6);
    lv_obj_set_pos(g_batt_fill, 0, 0);        /* 相对内容区，正好贴在边框内侧 */
    lv_obj_set_style_bg_color(g_batt_fill, lv_color_make(90, 220, 120), 0);
    lv_obj_set_style_bg_opa(g_batt_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_batt_fill, 0, 0);
    lv_obj_set_style_radius(g_batt_fill, 0, 0);
    lv_obj_clear_flag(g_batt_fill, LV_OBJ_FLAG_SCROLLABLE);

    g_batt_nub = lv_obj_create(scr);
    lv_obj_set_size(g_batt_nub, 2, 4);
    lv_obj_set_pos(g_batt_nub, 188, 11);
    lv_obj_set_style_bg_color(g_batt_nub, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(g_batt_nub, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_batt_nub, 0, 0);
    lv_obj_set_style_radius(g_batt_nub, 0, 0);
    lv_obj_clear_flag(g_batt_nub, LV_OBJ_FLAG_SCROLLABLE);

    g_lbl_batt = make_label(scr, "--", 193, 4, lv_color_white());

    /* X-02 底栏：总监令 P0-5。真机原先是浅蓝圆角条 —— 根因是只给 label 设了
     * 黑底 170 透明，radius / 边框交给主题默认样式，实机呈现浅底圆角。
     * 改法：显式建一块 #08101E 不透明、radius=0、1px 双描边的硬边底板，
     * label 放进底板内、自身透明，文本仍由 set_text_cached 更新。 */
    lv_obj_t *hint_bar = lv_obj_create(scr);
    /* 底栏贴屏幕最底（与旧 g_lbl_hint 的 BOTTOM_MID -5 同一位置）。
     * 它会盖住各页面最底部一行，这是设计如此，非缺陷。 */
    lv_obj_set_size(hint_bar, SCR_W - 4, 22);
    lv_obj_align(hint_bar, LV_ALIGN_BOTTOM_MID, 0, -3);
    lv_obj_set_style_bg_color(hint_bar, lv_color_make(8, 16, 30), 0);
    lv_obj_set_style_bg_opa(hint_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(hint_bar, lv_color_make(120, 156, 190), 0);
    lv_obj_set_style_border_width(hint_bar, 1, 0);
    lv_obj_set_style_radius(hint_bar, 0, 0);
    lv_obj_set_style_pad_all(hint_bar, 0, 0);
    lv_obj_clear_flag(hint_bar, LV_OBJ_FLAG_SCROLLABLE);

    g_lbl_hint = make_label(hint_bar, "", 0, 0, lv_color_white());
    use_cjk12(g_lbl_hint);
    lv_obj_set_style_bg_opa(g_lbl_hint, LV_OPA_TRANSP, 0);  /* 底板负责底色，label 透明 */
    lv_obj_align(g_lbl_hint, LV_ALIGN_CENTER, 0, 0);

    /* ---------- 钓鱼场景 ---------- */
    g_scene = lv_obj_create(scr);
    lv_obj_set_size(g_scene, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_scene, 0, HUD_H);
    lv_obj_set_style_bg_opa(g_scene, LV_OPA_TRANSP, 0);
    /* 显式清零内边距：lv_obj_create() 的默认样式带约 13px 内边距，
     * 子元素坐标是相对【内容区】的，不清零的话所有子元素都比源码里写的
     * 往右下偏 13px —— 实测证据：菜单选中条比预期低 12~13px、
     * 右上角「静水塘」胶囊被屏幕右缘切掉、图鉴最后一行被底部提示条压住。
     * 清零后坐标才名副其实，布局检查器（只加父级 x/y、不计父级内边距）
     * 也才和实机对得上。 */
    /* 显式清零内边距：lv_obj_create() 的默认样式带约 13px 内边距，而子元素
     * 坐标是相对【内容区】的。不清零的话所有子元素都比源码里写的往右下偏
     * 13px —— 实测证据：菜单选中条比预期低 12~13px、右上角「静水塘」胶囊被
     * 屏幕右缘切掉、图鉴最后一行被底部提示条压住。清零后坐标才名副其实，
     * 布局检查器（只加父级 x/y、不计父级内边距）也才和实机对得上。 */
    lv_obj_set_style_border_width(g_scene, 0, 0);
    lv_obj_set_style_pad_all(g_scene, 0, 0);
    lv_obj_clear_flag(g_scene, LV_OBJ_FLAG_SCROLLABLE);

    /* v5 主界面双行胶囊：绝对 (10,34)~(150,72)，相对场景面板 (10,12)。
     * 第 1 行钓场，第 2 行「标点 · 主出鱼」，分隔线 y=68（相对 46）。
     * 环境标签下移到 y=74，避免压住胶囊 —— v4 的鱼讯一条都不能丢。 */
    g_spot_cap = make_panel(g_scene, 10, 12, 140, 38, lv_color_make(16, 32, 54));
    g_lbl_spot = make_label(g_spot_cap, "静水塘", 8, 3, lv_color_white());
    g_lbl_subspot = make_label(g_spot_cap, "芦苇荡 · 白条/鲫鱼", 8, 19,
                               lv_color_make(108, 190, 174));
    use_cjk12(g_lbl_spot);
    use_cjk12(g_lbl_subspot);
    lv_obj_set_width(g_lbl_subspot, 128);
    lv_label_set_long_mode(g_lbl_subspot, LV_LABEL_LONG_DOT);
    {
        lv_obj_t *sep = lv_obj_create(g_spot_cap);
        lv_obj_set_size(sep, 124, 1);
        lv_obj_set_pos(sep, 8, 34);
        lv_obj_set_style_bg_color(sep, lv_color_make(46, 72, 100), 0);
        lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sep, 0, 0);
        lv_obj_set_style_pad_all(sep, 0, 0);
        lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
    }

    /* 环境标签：胶囊下方「时段 · 天气 / 当日鱼讯」两行，宽 140 不与右侧道具冲突。 */
    g_lbl_env = make_label(g_scene, "", 10, 52, lv_color_white());
    lv_obj_set_width(g_lbl_env, 140);
    lv_label_set_long_mode(g_lbl_env, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(g_lbl_env, 2, 0);
    lv_obj_set_style_bg_color(g_lbl_env, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_lbl_env, 110, 0);
    lv_obj_set_style_pad_all(g_lbl_env, 3, 0);

    /* 鱼线先建：它要压在竿和漂下面。
     * lv_line 的点是"相对自身坐标"的，所以对象固定在 (0,0)、点直接用场景坐标，
     * 省掉一层换算。线宽 1px、半透明白 —— 和像素背景叠得住，又不抢戏。 */
    g_line = lv_line_create(g_scene);
    lv_obj_set_pos(g_line, 0, 0);
    lv_obj_set_style_line_width(g_line, 1, 0);
    lv_obj_set_style_line_color(g_line, lv_color_make(244, 248, 255), 0);
    lv_obj_set_style_line_opa(g_line, 190, 0);
    lv_line_set_points(g_line, g_line_pts, 2);

    g_rod = lv_img_create(g_scene);
    /* 上机测试：悬浮鱼竿 -> 小人坐船扬杆（见 tools/gen_angler_boat.py） */
    lv_img_set_src(g_rod, &angler_boat);
    lv_obj_set_pos(g_rod, ANGLER_X, ANGLER_Y);

    g_floatbob = lv_img_create(g_scene);
    lv_img_set_src(g_floatbob, &prop_float);
    lv_obj_set_pos(g_floatbob, FLOAT_X, FLOAT_Y);

    g_bait = lv_img_create(g_scene);
    lv_img_set_src(g_bait, BAIT_IMG[0]);
    lv_obj_set_pos(g_bait, FLOAT_X + FLOAT_W / 2 - 16, FLOAT_Y + BAIT_DY);

    g_fish_scene = lv_img_create(g_scene);
    lv_img_set_src(g_fish_scene, FISH_IMG[0]);
    lv_obj_set_pos(g_fish_scene, 20, 176);
    lv_obj_add_flag(g_fish_scene, LV_OBJ_FLAG_HIDDEN);

    /* ---------- 收线界面 ---------- */
    g_reel = lv_obj_create(scr);
    lv_obj_set_size(g_reel, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_reel, 0, HUD_H);
    lv_obj_set_style_bg_color(g_reel, lv_color_black(), 0);   /* v6：面板之外纯黑，和试玩母版一致 */
    lv_obj_set_style_bg_opa(g_reel, LV_OPA_COVER, 0);
    /* 显式清零内边距：lv_obj_create() 的默认样式带约 13px 内边距，
     * 子元素坐标是相对【内容区】的，不清零的话所有子元素都比源码里写的
     * 往右下偏 13px —— 实测证据：菜单选中条比预期低 12~13px、
     * 右上角「静水塘」胶囊被屏幕右缘切掉、图鉴最后一行被底部提示条压住。
     * 清零后坐标才名副其实，布局检查器（只加父级 x/y、不计父级内边距）
     * 也才和实机对得上。 */
    /* 清零内边距：面板子元素坐标相对内容区，默认内边距会让整体偏 13px */
    lv_obj_set_style_border_width(g_reel, 0, 0);
    lv_obj_set_style_pad_all(g_reel, 0, 0);
    lv_obj_clear_flag(g_reel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_reel, LV_OBJ_FLAG_HIDDEN);

    /* ===== v6 左侧：鱼探声呐窗（静态 RGB565 底图 + 104 回波 + 鱼线 + 鱼） ===== */
    g_sonar_bg = lv_img_create(g_reel);
    lv_img_set_src(g_sonar_bg, &sonar_bg);
    lv_obj_set_pos(g_sonar_bg, SONAR_X, SONAR_Y);
    /* 不给 lv_img 设 size：LV_SIZE_CONTENT 会按图片自身尺寸走，隐藏/切图不挪位 */

    for (int i = 0; i < ECHO_N; i++) {
        /* 固定 x 的“瀑布列”，每 50ms 只刷新最老的一列；颜色按新旧分四档，
         * 靠列位置就能读出由右往左渐暗的历史轨迹，不用每帧搬 104 个对象。 */
        g_echo[i] = make_box(g_reel, 16 + i, 20, 2, 3, lv_color_make(5, 16, 26));
    }
    g_sonar_line = make_box(g_reel, 106, (56 + 3 - HUD_H), 1, 1,
                            lv_color_make(184, 213, 228));
    g_sonar_fish = lv_img_create(g_reel);
    lv_img_set_src(g_sonar_fish, &sonar_fish_cruise);
    lv_obj_set_pos(g_sonar_fish, 90, 30);
    g_sonar_depth = make_label(g_reel, "0.0m", 94, 14, WHITE_C);
    use_cjk12(g_sonar_depth);

    /* ===== v6 右侧：像素硬边控鱼台（底图烘 bevel，动态元素叠加） =====
     * 整块 108x250 的 bevel 框架 + 静态中文烘进 RGB565 贴图，与试玩母版逐像素一致。
     * 之前用 make_panel() 的纯色 1px 边框 = 一堆大直角块，被用户打回，改用贴图。
     * lv_img 默认 LV_SIZE_CONTENT，不设固定尺寸，底图永远在最底（先建）。 */
    g_ctrl_bg = lv_img_create(g_reel);
    lv_img_set_src(g_ctrl_bg, &ctrl_bg);
    lv_obj_set_pos(g_ctrl_bg, CTRL_X, CTRL_Y);

    /* 底图局部坐标 = 屏幕 - (128,38)；g_reel 内坐标 = 屏幕 - (0,HUD_H)。
     * 因此贴图内 (bx,by) 的叠加对象在 g_reel 里的位置 = (128+bx, 38-HUD_H+by)。 */
    #define CTRL_GX 128
    #define CTRL_GY (38 - HUD_H)

    /* 分段进度格：叠在底图 (6,42,98,11) 的槽上；10 格各 8x7，起点 (8,44) */
    for (int k = 0; k < 10; k++) {
        g_seg[k] = make_box(g_reel, CTRL_GX + 8 + k * 9, CTRL_GY + 44, 8, 7,
                            lv_color_make(23, 44, 64));
    }
    /* 收线百分比：底图“收线”在 (6,27)，百分比靠右 (66,24) */
    g_lbl_pct = make_label(g_reel, "0%", CTRL_GX + 66, CTRL_GY + 24, GOLD_C);

    /* 鱼名 + 四拍徽章：叠在底图鱼名槽 (6,58,98,18) 上 */
    g_lbl_reel = make_label(g_reel, "", CTRL_GX + 10, CTRL_GY + 60, WHITE_C);
    use_cjk12(g_lbl_reel);
    g_phase_badge = make_box(g_reel, CTRL_GX + 70, CTRL_GY + 62, 30, 10,
                             lv_color_make(255, 200, 70));
    g_lbl_gear = make_label(g_phase_badge, "巡游", 2, 0, lv_color_make(10, 24, 40));
    use_cjk12(g_lbl_gear);

    /* 线轮填充：底图线轮槽在 (11,98,10,118)，屏幕 x=139 = PRG_X */
    g_prg_fill = make_box(g_reel, PRG_X, PRG_Y + PRG_H, PRG_W, 0,
                          lv_color_make(45, 143, 120));

    /* 轨道窗：底图已画 bevel 框 (36,98,32,118) + 10 道刻度；
     * 这里只叠绿区与鱼标，不再建纯色轨道板。 */
    g_zone = make_box(g_reel, TRK_X + 1, TRK_Y, TRK_W - 2, 8,
                      lv_color_make(141, 255, 184));
    g_zone_fill = make_box(g_reel, TRK_X + 1, TRK_Y + 1, TRK_W - 2, 6,
                           lv_color_make(42, 150, 96));
    g_fishmark = lv_img_create(g_reel);
    lv_img_set_src(g_fishmark, &sonar_fish_cruise);
    lv_obj_set_pos(g_fishmark, TRK_X + 8, TRK_Y + 50);

    /* 竿速按钮：底图已画两个 bevel 框；只叠选中态绿块（内缩 2px 留边）
     * 和“↑慢/↓快”文字。底图按钮在 (38,225,32,17) / (74,225,32,17)。 */
    g_gear0 = make_box(g_reel, CTRL_GX + 40, CTRL_GY + 227, 28, 13,
                       lv_color_make(12, 30, 50));
    g_gear1 = make_box(g_reel, CTRL_GX + 76, CTRL_GY + 227, 28, 13,
                       lv_color_make(12, 30, 50));
    lv_obj_t *lbl_gear0 = make_label(g_reel, "↑慢", CTRL_GX + 44, CTRL_GY + 228, WHITE_C);
    use_cjk12(lbl_gear0);
    lv_obj_t *lbl_gear1 = make_label(g_reel, "↓快", CTRL_GX + 80, CTRL_GY + 228, WHITE_C);
    use_cjk12(lbl_gear1);

    /* ---------- 结算 ---------- */
    g_result = lv_obj_create(scr);
    lv_obj_set_size(g_result, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_result, 0, HUD_H);
    lv_obj_set_style_bg_color(g_result, lv_color_make(8, 24, 48), 0);
    lv_obj_set_style_bg_opa(g_result, LV_OPA_COVER, 0);
    /* 显式清零内边距：lv_obj_create() 的默认样式带约 13px 内边距，
     * 子元素坐标是相对【内容区】的，不清零的话所有子元素都比源码里写的
     * 往右下偏 13px —— 实测证据：菜单选中条比预期低 12~13px、
     * 右上角「静水塘」胶囊被屏幕右缘切掉、图鉴最后一行被底部提示条压住。
     * 清零后坐标才名副其实，布局检查器（只加父级 x/y、不计父级内边距）
     * 也才和实机对得上。 */
    /* 清零内边距：面板子元素坐标相对内容区，默认内边距会让整体偏 13px */
    lv_obj_set_style_border_width(g_result, 0, 0);
    lv_obj_set_style_pad_all(g_result, 0, 0);
    lv_obj_clear_flag(g_result, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_result, LV_OBJ_FLAG_HIDDEN);

    g_res_img = lv_img_create(g_result);
    lv_obj_set_pos(g_res_img, 84, 40);
    g_res_name = make_label(g_result, "", 8, 84, lv_color_white());
    g_res_info = make_label(g_result, "", 8, 106, lv_color_white());
    lv_obj_set_width(g_res_info, SCR_W - 16);
    lv_obj_set_style_text_line_space(g_res_info, 4, 0);
    lv_label_set_long_mode(g_res_info, LV_LABEL_LONG_WRAP);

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
    /* v6 设计语言：切角分层金框（替代直角双线框），金色标题带包住标题文字。 */
    make_chamfer_frame(g_award, 12, 10, 228, 264);
    make_box(g_award, 16, 16, 208, 22, CLR_GOLD_HI);   /* 标题带上段亮金 */
    make_box(g_award, 16, 38, 208, 6, CLR_GOLD_DK);    /* 下段暗金 */
    make_box(g_award, 20, 44, 200, 1, CLR_GOLD);       /* 底亮线 */
    g_award_title = make_label(g_award, "晋 级 证 书", 16, 20, CLR_CARD_BG);
    lv_obj_set_width(g_award_title, 208);              /* 整带宽度 → 文字真正居中 */
    lv_obj_set_style_text_align(g_award_title, LV_TEXT_ALIGN_CENTER, 0);
    use_cjk(g_award_title);
    /* 奖杯：屏幕中心(120,104)，贴图 44x48 → 面板内左上 (98, 82) */
    g_award_cup = lv_img_create(g_award);
    lv_img_set_src(g_award_cup, &award_trophy);
    lv_obj_set_pos(g_award_cup, 98, 82);
    /* 段位徽章：切角金框 + 深棕底，包住段位字（居中） */
    make_box(g_award, 58, 124, 124, 30, CLR_GOLD_DK);
    make_box(g_award, 61, 127, 118, 24, CLR_BADGE_BG);
    make_box(g_award, 58, 124, 5, 5, CLR_CARD_BG);
    make_box(g_award, 177, 124, 5, 5, CLR_CARD_BG);
    make_box(g_award, 58, 149, 5, 5, CLR_CARD_BG);
    make_box(g_award, 177, 149, 5, 5, CLR_CARD_BG);
    g_award_rank = make_label(g_award, "正式钓手", 61, 128, CLR_GOLD_HI);
    lv_obj_set_width(g_award_rank, 118);
    lv_obj_set_style_text_align(g_award_rank, LV_TEXT_ALIGN_CENTER, 0);
    use_cjk(g_award_rank);
    g_award_sub = make_label(g_award, "从 见习钓手 晋级", 30, 156, lv_color_make(108, 190, 174));
    lv_obj_set_width(g_award_sub, 180);            /* 整带居中：你 X条/X.Xkg */
    lv_obj_set_style_text_align(g_award_sub, LV_TEXT_ALIGN_CENTER, 0);
    use_cjk12(g_award_sub);
    g_award_pts = make_label(g_award, "+0", 66, 172, lv_color_make(255, 224, 140));
    g_award_stats = make_label(g_award, "鱼种 0 · 用时 0:00 · 评级 A", 24, 232, lv_color_make(147, 167, 189));
    lv_obj_set_width(g_award_stats, 200);          /* 整带居中：对手 X条/X.Xkg */
    lv_obj_set_style_text_align(g_award_stats, LV_TEXT_ALIGN_CENTER, 0);
    use_cjk12(g_award_stats);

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
    g_tn_title = make_label(g_tn_start, "赛事开始", 56, 26, lv_color_make(255, 224, 140));
    use_cjk(g_tn_title);
    make_box(g_tn_start, 30, 52, 180, 1, lv_color_make(238, 190, 96));
    {
        /* 奖杯：屏幕中心(120,104) → 面板内 (98, 60)，44x48 */
        lv_obj_t *cup = lv_img_create(g_tn_start);
        lv_img_set_src(cup, &award_trophy);
        lv_obj_set_pos(cup, 98, 60);
    }
    g_tn_line1 = make_label(g_tn_start, "限时 90 秒", 62, 126, lv_color_make(108, 190, 174));
    use_cjk(g_tn_line1);
    g_tn_line2 = make_label(g_tn_start, "按得分晋级", 66, 156, lv_color_make(232, 240, 248));
    use_cjk(g_tn_line2);

    /* ---------- v6 设定4：鱼竿属性升级页 ----------
     * 深蓝底金字，复用赛事页视觉语言。4 条属性行，上下选行、OK 升级花金币。
     * 面板起点 (0,HUD_H=22)，pad_all=0，子元素坐标即面板内坐标。 */
    g_rod_attr = lv_obj_create(scr);
    lv_obj_set_size(g_rod_attr, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_rod_attr, 0, HUD_H);
    lv_obj_set_style_bg_color(g_rod_attr, lv_color_make(8, 24, 48), 0);
    lv_obj_set_style_bg_opa(g_rod_attr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_rod_attr, 0, 0);
    lv_obj_set_style_pad_all(g_rod_attr, 0, 0);
    lv_obj_clear_flag(g_rod_attr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rod_attr, LV_OBJ_FLAG_HIDDEN);
    /* v6 设计语言：切角分层金框 + 金色标题带 + 竿名芯片 + 菱形分隔线 */
    make_chamfer_frame(g_rod_attr, 12, 10, 228, 264);
    make_title_band(g_rod_attr, 16, 16, 208, 28, "鱼竿属性", &g_ra_title);
    /* 竿名芯片（切角小牌，右上） */
    make_box(g_rod_attr, 176, 52, 48, 18, lv_color_make(22, 46, 76));
    make_box(g_rod_attr, 176, 52, 5, 5, CLR_CARD_BG);
    make_box(g_rod_attr, 219, 52, 5, 5, CLR_CARD_BG);
    g_ra_coins = make_label(g_rod_attr, "手竿", 184, 55, CLR_GOLD);
    use_cjk12(g_ra_coins);
    /* 菱形分隔线：中横线 + 两端菱形（纯色块，不靠字库符号） */
    make_box(g_rod_attr, 24, 79, 192, 1, CLR_GOLD_DK);
    make_box(g_rod_attr, 23, 77, 3, 3, CLR_GOLD);
    make_box(g_rod_attr, 214, 77, 3, 3, CLR_GOLD);
    /* 4 属性行：面板内 y=84+i*40，行高38。
     * 每行：选中高亮底 + 属性名(20) + 说明(72) + 5格pip(76) + 金币图标(186)+价格(200)。 */
    for (int i = 0; i < ROD_ATTR_COUNT; ++i) {
        int ry = 84 + i * 40;
        /* 选中高亮底（切角）— 常驻创建，选中态靠切底色，不新建对象 */
        g_ra_rows[i] = make_label(g_rod_attr, "", 20, ry, lv_color_make(232, 240, 248));
        use_cjk12(g_ra_rows[i]);
        g_ra_desc[i] = make_label(g_rod_attr, "", 84, ry + 2, lv_color_make(140, 164, 190));
        use_cjk12(g_ra_desc[i]);
        make_pip_bar(g_rod_attr, 84, ry + 19, ROD_ATTR_MAX_LEVEL, 11, 7, g_ra_pips[i]);
        g_ra_coin[i] = make_box(g_rod_attr, 176, ry + 14, 10, 10, CLR_GOLD_DK);
        make_box(g_ra_coin[i], 2, 2, 6, 6, CLR_GOLD);      /* 金币内圈高光 */
        g_ra_price[i] = make_label(g_rod_attr, "", 190, ry + 12, CLR_GOLD);
        use_cjk12(g_ra_price[i]);
        s_ra_pip_last[i] = -1;
    }
    g_ra_selbar = make_box(g_rod_attr, 14, 82, 3, 36, lv_color_make(198, 76, 104));
    {
        make_box(g_rod_attr, 18, 244, 204, 20, lv_color_make(18, 40, 66));  /* 底部提示条 */
        lv_obj_t *t = make_label(g_rod_attr, "上下选 · 双击换竿 · OK升级", 28, 247, lv_color_make(140, 164, 190));
        use_cjk12(t);
    }

    /* ---------- v6 设定3：随机事件横幅（窄条，场景/收线页顶部） ----------
     * 挂最外层 scr（不受 show_only 的面板 HIDDEN 影响），平时隐藏。
     * 只有一条深蓝窄底 + 一行金字，绝不整屏半透明（防发烫）。 */
    g_fx_banner = lv_obj_create(scr);
    lv_obj_set_size(g_fx_banner, 200, 20);
    lv_obj_set_pos(g_fx_banner, 20, HUD_H + 2);
    lv_obj_set_style_bg_color(g_fx_banner, lv_color_make(60, 30, 20), 0);
    lv_obj_set_style_bg_opa(g_fx_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_fx_banner, lv_color_make(238, 190, 96), 0);
    lv_obj_set_style_border_width(g_fx_banner, 1, 0);
    lv_obj_set_style_pad_all(g_fx_banner, 0, 0);
    lv_obj_clear_flag(g_fx_banner, LV_OBJ_FLAG_SCROLLABLE);
    /* 设计语言：四角切角 + 金色警示圆点图标（圆点内深底 ! 由文字占位改为色块） */
    make_box(g_fx_banner, 0, 0, 4, 4, lv_color_make(8, 24, 48));
    make_box(g_fx_banner, 196, 0, 4, 4, lv_color_make(8, 24, 48));
    make_box(g_fx_banner, 0, 16, 4, 4, lv_color_make(8, 24, 48));
    make_box(g_fx_banner, 196, 16, 4, 4, lv_color_make(8, 24, 48));
    make_box(g_fx_banner, 6, 5, 10, 10, CLR_GOLD);          /* 警示图标外圈 */
    make_box(g_fx_banner, 8, 7, 6, 6, lv_color_make(60, 30, 20)); /* 内底 */
    g_fx_banner_txt = make_label(g_fx_banner, "", 22, 3, lv_color_make(255, 224, 140));
    /* 死机根治：事件倒计时每秒变化，若 label 用默认 WRAP 自动换行，
     * LVGL 每次 set_text 都要重新分配「行描述符」数组（从 96KB 的 LV_MEM 池）。
     * 2 分钟事件反复分配/回收，池一旦耗尽 → lv_malloc 返回 NULL →
     * LVGL 断言 while(1) 卡死 taskLVGL → WDT + 按键无响应（有滴声但界面不动）。
     * 改 DOT 单行模式：只占一行快照缓冲、不建行描述符数组，彻底消除该分配路径。
     * 同时保留不透明底色覆盖旧字形，防止文字变短时的残影。 */
    lv_label_set_long_mode(g_fx_banner_txt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(g_fx_banner_txt, 168);
    lv_obj_set_style_bg_color(g_fx_banner_txt, lv_color_make(60, 30, 20), 0);
    lv_obj_set_style_bg_opa(g_fx_banner_txt, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_fx_banner_txt, 0, 0);
    use_cjk12(g_fx_banner_txt);
    lv_obj_add_flag(g_fx_banner, LV_OBJ_FLAG_HIDDEN);

    /* ---------- 菜单：概念图 screen_menu_after() 五条规范复刻 ----------
     * ①深色硬边底 ②6 行 bevel 卡片（上/左亮、下/右暗）③选中态=整行浅底
     * +左侧 3px 红竖条 ④标题/副标题 ⑤每行右侧灰色说明（真实游戏状态）。
     * 只改主菜单渲染；场景/收线/fishing_logic.c 一律不动。
     * 面板内坐标：g_menu 起点 (0,HUD_H=22)，pad_all=0，子元素坐标即内容区坐标。 */
    g_menu = lv_obj_create(scr);
    lv_obj_set_size(g_menu, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_menu, 0, HUD_H);
    lv_obj_set_style_bg_color(g_menu, lv_color_make(8, 16, 30), 0);  /* INK */
    lv_obj_set_style_bg_opa(g_menu, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_menu, 0, 0);
    /* 面板子元素坐标相对内容区，默认约 13px 内边距会让整体右下的坑必须清零 */
    lv_obj_set_style_pad_all(g_menu, 0, 0);
    lv_obj_clear_flag(g_menu, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_menu, LV_OBJ_FLAG_HIDDEN);

    /* 标题 + 副标题（概念图 14,32 / 14,51 屏幕坐标 → 面板内减 HUD_H=22） */
    lv_obj_t *menu_title = make_label(g_menu, "钓鱼准备", 14, 10, lv_color_make(232, 240, 248));
    (void)menu_title;
    /* 副标题 y=30：标题 16px 字高20（y10..30），副标题 12px 字高15（y30..45），
     * 卡片从 y=46 起 —— 两段行距都恰好等于/大于字高，不叠字也不压卡片。 */
    g_menu_subtitle = make_label(g_menu, "选对竿，才知道去哪下钩", 14, 30,
                                 lv_color_make(140, 164, 190));
    use_cjk12(g_menu_subtitle);

    /* 9 行压紧（v6 设定4 加「竿·属性」「大师赛」两行）：面板内 y = 40 + i*26，行高25；
     * 末行底 40+8*26+25=273 < 面板高274。12px 字高15 < 行高25，不叠字。
     * 用字面量逐行创建：布局检查器靠 `变量=make_panel(...)` 正则还原坐标。
     * make_panel 提供上/左亮边，下/右暗边用 1px 色块叠（匿名，不进检查器）。 */
    g_menu_cards[0] = make_panel(g_menu, 10, 40, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[1] = make_panel(g_menu, 10, 66, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[2] = make_panel(g_menu, 10, 92, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[3] = make_panel(g_menu, 10, 118, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[4] = make_panel(g_menu, 10, 144, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[5] = make_panel(g_menu, 10, 170, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[6] = make_panel(g_menu, 10, 196, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[7] = make_panel(g_menu, 10, 222, 220, 25, lv_color_make(16, 32, 54));
    g_menu_cards[8] = make_panel(g_menu, 10, 248, 220, 25, lv_color_make(16, 32, 54));
    for (int i = 0; i < MENU_ROWS; ++i) {
        make_box(g_menu_cards[i], 1, 24, 218, 1, lv_color_make(27, 46, 66));  /* 下暗边 */
        make_box(g_menu_cards[i], 219, 1, 1, 23, lv_color_make(27, 46, 66));  /* 右暗边 */
    }

    /* 选中态：只留左侧 3px 红竖条；整行浅底改为切换卡片自身底色（见 refresh_menu）。
     * 之前用一块 g_menu 级的覆盖色块，与文字的父级不同、创建在卡片之后，
     * 结果盖住选中行整行文字 —— 真机两张图证实。现改为卡片自己变色，永不压字。
     * 只在 g_menu_idx 变化时动，周期刷新不碰重绘 API。 */
    g_menu_selbar = make_box(g_menu, 10, 40, 3, 25, lv_color_make(198, 76, 104));

    /* 每行 key（固定）+ value（动态真实状态），相对卡片内坐标。
     * 行高25、12px字高15 → key/value 统一 y=5，垂直居中且不叠。
     * 用字面量逐行创建（不用循环）：布局检查器靠正则逐行还原坐标，字面量才查得住。
     * 设定4 两行（7=竿·属性 8=大师赛）用金色 key 区分。 */
    #define MENU_KC0 lv_color_make(232, 240, 248)
    #define MENU_KC1 lv_color_make(206, 220, 234)
    #define MENU_KC2 lv_color_make(238, 190, 96)
    g_menu_keys[0] = make_label(g_menu_cards[0], "开始钓鱼", 10, 5, MENU_KC0);
    g_menu_keys[1] = make_label(g_menu_cards[1], "鱼竿", 10, 5, MENU_KC1);
    g_menu_keys[2] = make_label(g_menu_cards[2], "饵料", 10, 5, MENU_KC1);
    g_menu_keys[3] = make_label(g_menu_cards[3], "钓点", 10, 5, MENU_KC1);
    g_menu_keys[4] = make_label(g_menu_cards[4], "图鉴", 10, 5, MENU_KC1);
    g_menu_keys[5] = make_label(g_menu_cards[5], "声音", 10, 5, MENU_KC1);
    g_menu_keys[6] = make_label(g_menu_cards[6], "赛事", 10, 5, MENU_KC2);
    g_menu_keys[7] = make_label(g_menu_cards[7], "竿·属性", 10, 5, MENU_KC2);
    g_menu_keys[8] = make_label(g_menu_cards[8], "大师赛", 10, 5, MENU_KC2);
    g_menu_rows[0] = make_label(g_menu_cards[0], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[1] = make_label(g_menu_cards[1], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[2] = make_label(g_menu_cards[2], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[3] = make_label(g_menu_cards[3], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[4] = make_label(g_menu_cards[4], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[5] = make_label(g_menu_cards[5], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[6] = make_label(g_menu_cards[6], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[7] = make_label(g_menu_cards[7], "", 72, 5, lv_color_make(140, 164, 190));
    g_menu_rows[8] = make_label(g_menu_cards[8], "", 72, 5, lv_color_make(140, 164, 190));
    for (int i = 0; i < MENU_ROWS; ++i) { use_cjk12(g_menu_keys[i]); use_cjk12(g_menu_rows[i]); }

    /* ---------- 图鉴 ---------- */
    g_codex = lv_obj_create(scr);
    lv_obj_set_size(g_codex, SCR_W, SCR_H - HUD_H - 24);
    lv_obj_set_pos(g_codex, 0, HUD_H);
    lv_obj_set_style_bg_color(g_codex, lv_color_make(6, 18, 36), 0);
    lv_obj_set_style_bg_opa(g_codex, LV_OPA_COVER, 0);
    /* 显式清零内边距：lv_obj_create() 的默认样式带约 13px 内边距，
     * 子元素坐标是相对【内容区】的，不清零的话所有子元素都比源码里写的
     * 往右下偏 13px —— 实测证据：菜单选中条比预期低 12~13px、
     * 右上角「静水塘」胶囊被屏幕右缘切掉、图鉴最后一行被底部提示条压住。
     * 清零后坐标才名副其实，布局检查器（只加父级 x/y、不计父级内边距）
     * 也才和实机对得上。 */
    /* 清零内边距：面板子元素坐标相对内容区，默认内边距会让整体偏 13px */
    lv_obj_set_style_border_width(g_codex, 0, 0);
    lv_obj_set_style_pad_all(g_codex, 0, 0);
    lv_obj_clear_flag(g_codex, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_codex, LV_OBJ_FLAG_HIDDEN);

    /* v4 图鉴详情页重排：新增一行「钓鱼履历」，同时压缩行距，保证末行不溢出。
     * 面板高 = 320-22-24 = 274；末行 prog @242 + 行高 20 = 262 < 274，留 12px 安全边距。
     * desc/lore 行距从 4 压到 2：最坏 2 行各占 20+2+20=42px，正好前后相接不叠字。 */
    g_cdx_img  = lv_img_create(g_codex);
    lv_obj_set_pos(g_cdx_img, 92, 6);
    g_cdx_name = make_label(g_codex, "", 8, 44, lv_color_white());
    /* 稀有度/完美标记上移到名称行，meta 只留体长+钓数：
     * 原来「传说 · 最大 888.8 厘米 · 已钓 8888 条 · 完美✓」要 345px，屏只有 240px。
     * DOT 模式兜底 —— 万一以后文案又变长，末尾显示省略号，绝不出屏、绝不折行。 */
    g_cdx_meta = make_label(g_codex, "", 8, 66, lv_color_make(255, 208, 90));  /* 金色：突出"最大纪录" */
    lv_obj_set_width(g_cdx_meta, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_meta, LV_LABEL_LONG_DOT);
    /* ③钓鱼履历：已收录才显示"首次第 N 日 · 首捕标点"；金色沿用最大纪录行。 */
    g_cdx_hist = make_label(g_codex, "", 8, 88, lv_color_make(255, 208, 90));
    lv_obj_set_width(g_cdx_hist, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_hist, LV_LABEL_LONG_DOT);
    /* 体型范围 + 偏好饵料：这是"这条鱼能长多大、爱吃什么"的攻略信息，
     * 收录与否都显示 —— 没钓到之前它正好告诉玩家该去哪、用什么饵。 */
    g_cdx_size = make_label(g_codex, "", 8, 110, lv_color_make(150, 215, 255));
    lv_obj_set_width(g_cdx_size, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_size, LV_LABEL_LONG_DOT);
    g_cdx_desc = make_label(g_codex, "", 8, 132, lv_color_white());
    lv_obj_set_width(g_cdx_desc, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_desc, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(g_cdx_desc, 2, 0);
    /* 性格钩子（lore）：这鱼什么脾气、有没有什么故事。
     * 最坏 2 行 20+2+20=42px，132+42=174 起排不压 176 的 lore。 */
    g_cdx_lore = make_label(g_codex, "", 8, 176, lv_color_make(255, 236, 205));
    lv_obj_set_width(g_cdx_lore, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_lore, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(g_cdx_lore, 2, 0);
    /* 里程碑：纯提示，不奖励任何数值。只说"下一个里程碑叫什么、还差几种"。 */
    g_cdx_mile = make_label(g_codex, "", 8, 220, lv_color_make(150, 230, 175));
    lv_obj_set_width(g_cdx_mile, SCR_W - 16);
    lv_label_set_long_mode(g_cdx_mile, LV_LABEL_LONG_DOT);
    g_cdx_prog = make_label(g_codex, "", 8, 242, lv_color_make(190, 210, 240));

    /* ================= v5 C+2：选钓场（5 行） ================= */
    g_spot_pick = make_panel(scr, 0, HUD_H, SCR_W, SCR_H - HUD_H,
                             lv_color_make(8, 16, 30));
    lv_obj_set_style_pad_all(g_spot_pick, 0, 0);
    lv_obj_add_flag(g_spot_pick, LV_OBJ_FLAG_HIDDEN);
    make_label(g_spot_pick, "选钓场", 14, 10, lv_color_white());
    make_label(g_spot_pick, "天色为首，去哪下竿", 14, 30, lv_color_make(140, 164, 190));
    /* 六行逐条展开（不用循环）：布局检查器按源码常量还原坐标。
     * v6 设定2：前 5 行真实钓场，第 6 行「海洋牧场」入场券。
     * 6 行压紧：面板内 y=40+i*38，行高 35 → 末行底 40+5*38+35=265 < 面板 274。 */
    {
        lv_obj_t *spot_row0 = make_panel(g_spot_pick, 10, 52, 220, 34, PANEL_C);
        g_spot_rows[0] = spot_row0;
        g_spot_thumbs[0] = lv_img_create(spot_row0); lv_img_set_src(g_spot_thumbs[0], THUMB_BG_IMG[0]); lv_obj_set_pos(g_spot_thumbs[0], 6, 2);
        g_spot_names[0] = make_label(spot_row0, "", 48, 2, WHITE_C); use_cjk12(g_spot_names[0]);
        g_spot_subs[0]  = make_label(spot_row0, "2处标点", 48, 18, TEAL_C); use_cjk12(g_spot_subs[0]);
        g_spot_hooks[0] = make_label(spot_row0, "", 104, 18, MUTED_C); use_cjk12(g_spot_hooks[0]);
        g_spot_new[0]   = make_label(spot_row0, "", 196, 2, GOLD_C); use_cjk12(g_spot_new[0]);
        lv_obj_t *spot_row1 = make_panel(g_spot_pick, 10, 88, 220, 34, PANEL_C);
        g_spot_rows[1] = spot_row1;
        g_spot_thumbs[1] = lv_img_create(spot_row1); lv_img_set_src(g_spot_thumbs[1], THUMB_BG_IMG[1]); lv_obj_set_pos(g_spot_thumbs[1], 6, 3);
        g_spot_names[1] = make_label(spot_row1, "", 48, 2, WHITE_C); use_cjk12(g_spot_names[1]);
        g_spot_subs[1]  = make_label(spot_row1, "2处标点", 48, 18, TEAL_C); use_cjk12(g_spot_subs[1]);
        g_spot_hooks[1] = make_label(spot_row1, "", 104, 18, MUTED_C); use_cjk12(g_spot_hooks[1]);
        g_spot_new[1]   = make_label(spot_row1, "", 196, 2, GOLD_C); use_cjk12(g_spot_new[1]);
        lv_obj_t *spot_row2 = make_panel(g_spot_pick, 10, 124, 220, 34, PANEL_C);
        g_spot_rows[2] = spot_row2;
        g_spot_thumbs[2] = lv_img_create(spot_row2); lv_img_set_src(g_spot_thumbs[2], THUMB_BG_IMG[2]); lv_obj_set_pos(g_spot_thumbs[2], 6, 3);
        g_spot_names[2] = make_label(spot_row2, "", 48, 2, WHITE_C); use_cjk12(g_spot_names[2]);
        g_spot_subs[2]  = make_label(spot_row2, "2处标点", 48, 18, TEAL_C); use_cjk12(g_spot_subs[2]);
        g_spot_hooks[2] = make_label(spot_row2, "", 104, 18, MUTED_C); use_cjk12(g_spot_hooks[2]);
        g_spot_new[2]   = make_label(spot_row2, "", 196, 2, GOLD_C); use_cjk12(g_spot_new[2]);
        lv_obj_t *spot_row3 = make_panel(g_spot_pick, 10, 160, 220, 34, PANEL_C);
        g_spot_rows[3] = spot_row3;
        g_spot_thumbs[3] = lv_img_create(spot_row3); lv_img_set_src(g_spot_thumbs[3], THUMB_BG_IMG[3]); lv_obj_set_pos(g_spot_thumbs[3], 6, 3);
        g_spot_names[3] = make_label(spot_row3, "", 48, 2, WHITE_C); use_cjk12(g_spot_names[3]);
        g_spot_subs[3]  = make_label(spot_row3, "2处标点", 48, 18, TEAL_C); use_cjk12(g_spot_subs[3]);
        g_spot_hooks[3] = make_label(spot_row3, "", 104, 18, MUTED_C); use_cjk12(g_spot_hooks[3]);
        g_spot_new[3]   = make_label(spot_row3, "", 196, 2, GOLD_C); use_cjk12(g_spot_new[3]);
        lv_obj_t *spot_row4 = make_panel(g_spot_pick, 10, 196, 220, 34, PANEL_C);
        g_spot_rows[4] = spot_row4;
        g_spot_thumbs[4] = lv_img_create(spot_row4); lv_img_set_src(g_spot_thumbs[4], THUMB_BG_IMG[4]); lv_obj_set_pos(g_spot_thumbs[4], 6, 3);
        g_spot_names[4] = make_label(spot_row4, "", 48, 2, WHITE_C); use_cjk12(g_spot_names[4]);
        g_spot_subs[4]  = make_label(spot_row4, "2处标点", 48, 18, TEAL_C); use_cjk12(g_spot_subs[4]);
        g_spot_hooks[4] = make_label(spot_row4, "", 104, 18, MUTED_C); use_cjk12(g_spot_hooks[4]);
        g_spot_new[4]   = make_label(spot_row4, "", 196, 2, GOLD_C); use_cjk12(g_spot_new[4]);
        /* 第6行：海洋牧场（v6 设定2）。缩略图用真实奖杯贴图（缩到 29x29）。 */
        lv_obj_t *spot_row5 = make_panel(g_spot_pick, 10, 232, 220, 34, PANEL_C);
        g_spot_rows[5] = spot_row5;
        g_spot_thumbs[5] = lv_img_create(spot_row5); lv_img_set_src(g_spot_thumbs[5], &award_trophy); lv_obj_set_pos(g_spot_thumbs[5], 6, 3);
        g_spot_names[5] = make_label(spot_row5, "海洋牧场", 48, 2, GOLD_C); use_cjk12(g_spot_names[5]);
        g_spot_subs[5]  = make_label(spot_row5, "800分入场 · 5分钟", 48, 18, lv_color_make(214, 158, 92)); use_cjk12(g_spot_subs[5]);
        g_spot_hooks[5] = make_label(spot_row5, "", 176, 18, MUTED_C); use_cjk12(g_spot_hooks[5]);
        g_spot_new[5]   = make_label(spot_row5, "新", 196, 2, GOLD_C); use_cjk12(g_spot_new[5]);
    }
    g_spot_selbar = lv_obj_create(g_spot_pick);
    lv_obj_set_size(g_spot_selbar, 3, 34);
    lv_obj_set_pos(g_spot_selbar, 10, 52);
    lv_obj_set_style_bg_color(g_spot_selbar, lv_color_make(198, 76, 104), 0);
    lv_obj_set_style_bg_opa(g_spot_selbar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_spot_selbar, 0, 0);
    lv_obj_set_style_pad_all(g_spot_selbar, 0, 0);
    lv_obj_clear_flag(g_spot_selbar, LV_OBJ_FLAG_SCROLLABLE);

    /* ================= v5 C+2：选标点（2 张大卡 + 提示卡） ================= */
    g_sub_pick = make_panel(scr, 0, HUD_H, SCR_W, SCR_H - HUD_H,
                            lv_color_make(6, 14, 28));
    lv_obj_set_style_pad_all(g_sub_pick, 0, 0);
    lv_obj_add_flag(g_sub_pick, LV_OBJ_FLAG_HIDDEN);
    {
        /* 预压暗背景图：RGB565 不透明，绝不用运行时半透明全屏层 */
        lv_obj_t *dark = lv_img_create(g_sub_pick);
        lv_img_set_src(dark, &bg_estuary_dark);
        lv_obj_set_pos(dark, 0, 0);   /* 先建图片沉底，后建文字自然盖在上面 */
    }
    g_sub_title = make_label(g_sub_pick, "选标点", 14, 10, lv_color_white());
    make_label(g_sub_pick, "同一片水，不同位置不一样的鱼", 14, 30,
               lv_color_make(108, 190, 174));
    {
        lv_obj_t *sub_card0 = make_panel(g_sub_pick, 14, 50, 212, 74, PANEL_C);
        g_sub_cards[0] = sub_card0;
        g_sub_names[0] = make_label(sub_card0, "", 12, 8, WHITE_C);
        g_sub_fish[0]  = make_label(sub_card0, "", 12, 30, GOLD_C);
        g_sub_hooks[0] = make_label(sub_card0, "", 12, 50, MUTED_C);
        g_sub_marks[0] = make_label(sub_card0, "", 172, 8, RED_C);
        lv_obj_t *sub_card1 = make_panel(g_sub_pick, 14, 134, 212, 74, PANEL_C);
        g_sub_cards[1] = sub_card1;
        g_sub_names[1] = make_label(sub_card1, "", 12, 8, WHITE_C);
        g_sub_fish[1]  = make_label(sub_card1, "", 12, 30, GOLD_C);
        g_sub_hooks[1] = make_label(sub_card1, "", 12, 50, MUTED_C);
        g_sub_marks[1] = make_label(sub_card1, "", 172, 8, RED_C);
    }
    {
        lv_obj_t *note = make_panel(g_sub_pick, 14, 224, 212, 40,
                                    lv_color_make(16, 32, 54));
        make_label(note, "标点只是提高概率，不锁死", 8, 4, lv_color_make(108, 190, 174));
        make_label(note, "换个位置，稀客也会来，只是少", 8, 22, lv_color_make(140, 164, 190));
    }

    /* ================= v5 C+2：图鉴列表（4 行） ================= */
    g_cdx_list = make_panel(scr, 0, HUD_H, SCR_W, SCR_H - HUD_H,
                            lv_color_make(8, 16, 30));
    lv_obj_set_style_pad_all(g_cdx_list, 0, 0);
    lv_obj_add_flag(g_cdx_list, LV_OBJ_FLAG_HIDDEN);
    make_label(g_cdx_list, "图鉴 · 钓获", 14, 10, lv_color_white());
    make_label(g_cdx_list, "每一条都记着是在哪钓的", 14, 30, lv_color_make(140, 164, 190));
    {
        lv_obj_t *cdx_row0 = make_panel(g_cdx_list, 12, 46, 216, 52, PANEL_C);
        g_cdx_l_img[0] = lv_img_create(cdx_row0); lv_img_set_src(g_cdx_l_img[0], &thumb_fish_baitiao); lv_obj_set_pos(g_cdx_l_img[0], 6, 8);
        g_cdx_l_name[0]  = make_label(cdx_row0, "", 48, 4, WHITE_C);
        g_cdx_l_where[0] = make_label(cdx_row0, "", 48, 21, GOLD_C);
        g_cdx_l_when[0]  = make_label(cdx_row0, "", 48, 37, MUTED_C);
        g_cdx_l_size[0]  = make_label(cdx_row0, "", 184, 21, TEAL_C);
        lv_obj_t *cdx_row1 = make_panel(g_cdx_list, 12, 104, 216, 52, PANEL_C);
        g_cdx_l_img[1] = lv_img_create(cdx_row1); lv_img_set_src(g_cdx_l_img[1], &thumb_fish_baitiao); lv_obj_set_pos(g_cdx_l_img[1], 6, 8);
        g_cdx_l_name[1]  = make_label(cdx_row1, "", 48, 4, WHITE_C);
        g_cdx_l_where[1] = make_label(cdx_row1, "", 48, 21, GOLD_C);
        g_cdx_l_when[1]  = make_label(cdx_row1, "", 48, 37, MUTED_C);
        g_cdx_l_size[1]  = make_label(cdx_row1, "", 184, 21, TEAL_C);
        lv_obj_t *cdx_row2 = make_panel(g_cdx_list, 12, 162, 216, 52, PANEL_C);
        g_cdx_l_img[2] = lv_img_create(cdx_row2); lv_img_set_src(g_cdx_l_img[2], &thumb_fish_baitiao); lv_obj_set_pos(g_cdx_l_img[2], 6, 8);
        g_cdx_l_name[2]  = make_label(cdx_row2, "", 48, 4, WHITE_C);
        g_cdx_l_where[2] = make_label(cdx_row2, "", 48, 21, GOLD_C);
        g_cdx_l_when[2]  = make_label(cdx_row2, "", 48, 37, MUTED_C);
        g_cdx_l_size[2]  = make_label(cdx_row2, "", 184, 21, TEAL_C);
        lv_obj_t *cdx_row3 = make_panel(g_cdx_list, 12, 220, 216, 52, PANEL_C);
        g_cdx_l_img[3] = lv_img_create(cdx_row3); lv_img_set_src(g_cdx_l_img[3], &thumb_fish_baitiao); lv_obj_set_pos(g_cdx_l_img[3], 6, 8);
        g_cdx_l_name[3]  = make_label(cdx_row3, "", 48, 4, WHITE_C);
        g_cdx_l_where[3] = make_label(cdx_row3, "", 48, 21, GOLD_C);
        g_cdx_l_when[3]  = make_label(cdx_row3, "", 48, 37, MUTED_C);
        g_cdx_l_size[3]  = make_label(cdx_row3, "", 184, 21, TEAL_C);
    }
}

/* 面板互斥显示。
 * 加门闸 + 把面板级【固定】提示放在这里：这两句跟帧数据无关，切面板时写一次就够，
 * 原先塞在每帧的 refresh_reel / refresh_codex 里，等于每帧重排一次中文字形。 */
static int s_cur_panel = -1;   /* 当前显示的面板编号；-1 = 还没显示过 */

static void show_only(int which) {
    if (s_cur_panel == which) return;   /* 面板没变：连 5 次 flag 操作都省掉 */
    s_cur_panel = which;

    lv_obj_add_flag(g_scene,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_reel,   LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_result, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_menu,   LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_codex,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_spot_pick, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_sub_pick,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_award,     LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_tn_start,  LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_rod_attr,  LV_OBJ_FLAG_HIDDEN);
    if (which == 0) lv_obj_clear_flag(g_scene,     LV_OBJ_FLAG_HIDDEN);
    if (which == 1) lv_obj_clear_flag(g_reel,      LV_OBJ_FLAG_HIDDEN);
    if (which == 2) lv_obj_clear_flag(g_result,    LV_OBJ_FLAG_HIDDEN);
    if (which == 3) lv_obj_clear_flag(g_menu,      LV_OBJ_FLAG_HIDDEN);
    if (which == 4) lv_obj_clear_flag(g_codex,     LV_OBJ_FLAG_HIDDEN);
    if (which == 5) lv_obj_clear_flag(g_spot_pick, LV_OBJ_FLAG_HIDDEN);
    if (which == 6) lv_obj_clear_flag(g_sub_pick,  LV_OBJ_FLAG_HIDDEN);
    if (which == 7) lv_obj_clear_flag(g_cdx_list,  LV_OBJ_FLAG_HIDDEN);
    if (which == 8) lv_obj_clear_flag(g_award,      LV_OBJ_FLAG_HIDDEN);
    if (which == 9) lv_obj_clear_flag(g_tn_start,   LV_OBJ_FLAG_HIDDEN);
    if (which == 10) lv_obj_clear_flag(g_rod_attr,  LV_OBJ_FLAG_HIDDEN);

    const char *hint = NULL;
    switch (which) {
        case 1: hint = "慢竿涨更快 · 快竿追冲刺"; break;  /* 收线：慢竿有稳线加成，快竿用于追冲刺 */
        case 4: hint = "上下翻·OK详情·长按返回";  break;   /* 图鉴详情 */
        case 5: hint = "上下选钓场 · OK进标点"; break;
        case 6: hint = "左右选标点 · OK下竿"; break;
        case 7: hint = "上下翻·OK详情·长按返回"; break;
        case 8: hint = "OK 继续 · 长按返回"; break;
        case 9: hint = "OK 开钓 · 长按返回菜单"; break;
        case 10: hint = "上下选·双击换竿·OK升级"; break;
        default: break;   /* 场景/结算/菜单的提示随状态或选中项变化，仍留在各自 refresh（已带缓存） */
    }
    if (hint) set_text_cached(g_lbl_hint, hint);
}

/* ===================== 各面板刷新 ===================== */

/* 电量：图形 + 数字。
 * 刻意不写在 refresh_scene 里 —— 它是常驻顶栏的一部分，收线/菜单/图鉴页也得刷新，
 * 否则在那些页面里电量会冻在上一次的值。
 * 门闸：SoC 本来就只有 500ms 才更新一次，值没变时一个 LVGL API 都别调
 * （原来每帧无条件写 2 次样式 + 1 次中文标签重排）。 */
static int s_batt_drawn = -2;      /* 上一次真正画到屏上的 SoC；-2 = 从来没画过 */

static void hud_batt_refresh(void) {
    if (s_batt_drawn == g_batt_soc) return;
    s_batt_drawn = g_batt_soc;

    if (g_batt_soc < 0) {                      /* 电量计不应答就优雅降级 */
        lv_label_set_text(g_lbl_batt, "--");
        lv_obj_add_flag(g_batt_fill, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_border_color(g_batt_body, lv_color_make(130, 130, 130), 0);
        return;
    }
    lv_obj_clear_flag(g_batt_fill, LV_OBJ_FLAG_HIDDEN);
    /* 低电量连外壳一起变红 —— 只填 2px 红条在 8px 高的电池上根本看不出来 */
    lv_obj_set_style_border_color(g_batt_body,
                                  g_batt_soc < 20 ? lv_color_make(230, 60, 50)
                                                  : lv_color_white(), 0);
    lv_obj_set_width(g_batt_fill, 1 + g_batt_soc * 9 / 100);   /* 1..10 px */
    lv_obj_set_style_bg_color(g_batt_fill,
                              g_batt_soc < 20 ? lv_color_make(230, 60, 50)
                                              : lv_color_make(90, 220, 120), 0);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", g_batt_soc);
    lv_label_set_text(g_lbl_batt, buf);
}

/* 已画到控件上的"业务键"，用来跳过重复写入（-98 是取不到的哨兵值，避免撞上真实键 0/1） */
static int s_bg_spot    = -98;
static int s_fish_scene = -98;
static int s_bait_img   = -98;
static int s_tackle     = -99;   /* 上一次摆好的浮漂 y */

/* 浮漂 / 鱼饵 / 鱼线是一套跟着 bob_y 走的道具，一次摆好。
 * 只在 bob_y 真的变了才动 LVGL —— 主循环 20ms 一帧，无条件摆会让整条线
 * 每帧失效重绘（收线页那份"已画值门闸"就是为这个加的）。 */
static void place_tackle(int bob_y) {
    if (bob_y == s_tackle) return;
    s_tackle = bob_y;
    lv_obj_set_pos(g_floatbob, FLOAT_X, bob_y);
    lv_obj_set_pos(g_bait, FLOAT_X + FLOAT_W / 2 - 16, bob_y + BAIT_DY);
    g_line_pts[0].x = ANGLER_X + ANGLER_TIP_DX;   /* 小人竿尖（上机测试） */
    g_line_pts[0].y = ANGLER_Y + ANGLER_TIP_DY;
    g_line_pts[1].x = FLOAT_X + FLOAT_W / 2;   /* 漂顶 */
    g_line_pts[1].y = bob_y;
    lv_line_set_points(g_line, g_line_pts, 2);
}

/* ===================== 钓点氛围：时段 / 天气 =====================
 * 全部是纯计算 + 纯视觉，不碰 fishing_logic.c 的任何平衡数值。 */

typedef enum {
    ENV_MORNING = 0,   /* 清晨 5..9 点 */
    ENV_NOON,          /* 正午 10..16 点 */
    ENV_DUSK,          /* 黄昏 17..19 点 */
    ENV_NIGHT,         /* 深夜 20..4 点 */
    ENV_PERIOD_COUNT
} env_period_t;

typedef enum {
    ENV_CLEAR = 0,     /* 晴 */
    ENV_CLOUDY,        /* 阴 */
    ENV_RAIN,          /* 雨 */
    ENV_WEATHER_COUNT
} env_weather_t;

static int env_hour(uint32_t now) { return (int)((now / ENV_HOUR_MS) % 24u); }
static int env_day(uint32_t now)  { return (int)(now / ENV_DAY_MS); }

/* v4 每日鱼讯：给玩家一个"今天下竿"的由头，不逼完成、不惩罚、不加菜单、不碰存档。
 * 按钓鱼日序号做整数散列选一句 —— 同一天恒定，跨天轮换，无随机状态、不会每帧跳。 */
static const char *const FISH_NEWS[] = {
    "塘里白条成群，今天好开口",
    "水下有大家伙翻花，线放长些",
    "风往东吹，鱼靠西岸",
    "夜猫子们要出来了",
    "水清鱼也精，别急着提竿",
    "细雨落水面，鱼口正旺",
    "日头毒，鱼都躲深水了",
    "岸边虫多，上层鱼在等着",
    "闷了一夜，天亮准有动静",
    "水色微浑，正是钓底的好时候",
};
#define FISH_NEWS_COUNT ((int)(sizeof(FISH_NEWS) / sizeof(FISH_NEWS[0])))

static const char *fish_news_of(int day) {
    uint32_t h = (uint32_t)day * 2246822519u;
    h ^= h >> 13;
    h *= 3266489917u;
    h ^= h >> 16;
    return FISH_NEWS[(unsigned)h % FISH_NEWS_COUNT];
}

static env_period_t env_period_of(int hour) {
    if (hour >= 5 && hour < 10) return ENV_MORNING;
    if (hour >= 10 && hour < 17) return ENV_NOON;
    if (hour >= 17 && hour < 20) return ENV_DUSK;
    return ENV_NIGHT;
}

/* 天气：按"钓鱼日"序号做整数散列（不是随机数，没有状态，也不会每帧跳）。
 * 同一天永远是同一种天气，隔天轮换；晴 60% / 阴 25% / 雨 15%。 */
static env_weather_t env_weather_of(int day) {
    uint32_t h = (uint32_t)day * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    unsigned r = (unsigned)(h % 20u);
    if (r < 12u) return ENV_CLEAR;
    if (r < 17u) return ENV_CLOUDY;
    return ENV_RAIN;
}

static const char *env_period_name(env_period_t p) {
    switch (p) {
        case ENV_MORNING: return "清晨";
        case ENV_NOON:    return "正午";
        case ENV_DUSK:    return "黄昏";
        default:          return "深夜";
    }
}

static const char *env_weather_name(env_weather_t w) {
    switch (w) {
        case ENV_CLEAR:  return "晴";
        case ENV_CLOUDY: return "阴";
        default:         return "雨";
    }
}

/* 时段底色 + 天气覆盖，合成一层盖在背景上的半透明色块。
 * 纯整数运算（不用浮点），LVGL 的 opacity 取 0..255。 */
static void env_visual(env_period_t p, env_weather_t w, lv_color_t *out, int *opa) {
    int r, g, b, o;
    switch (p) {
        case ENV_MORNING: r = 255; g = 178; b =  96; o =  44; break;  /* 暖橙 */
        case ENV_NOON:    r = 255; g = 250; b = 225; o =   0; break;  /* 晴天不染色 */
        case ENV_DUSK:    r = 255; g = 124; b =  62; o =  72; break;  /* 橙红 */
        default:          r =  24; g =  44; b = 108; o = 120; break;  /* 冷蓝夜色 */
    }
    if (w == ENV_CLOUDY) {
        r = (r * 45 + 130 * 55) / 100;      /* 往灰蓝靠 */
        g = (g * 45 + 138 * 55) / 100;
        b = (b * 45 + 148 * 55) / 100;
        if (o < 66) o = 66;
    } else if (w == ENV_RAIN) {
        r = (r * 35 +  92 * 65) / 100;      /* 更冷更暗 */
        g = (g * 35 + 110 * 65) / 100;
        b = (b * 35 + 150 * 65) / 100;
        if (o < 96) o = 96;
    }
    *out = lv_color_make(r, g, b);
    *opa = o;
}

/* 已画值门闸：时段/天气没变就一个 LVGL 调用都不做。
 * 主循环 20ms 一帧，无条件重设样式 = 每帧让整屏失效重绘。 */
static int s_env_key = -1;

static void refresh_env(void) {
    const uint32_t now = (uint32_t)now_ms();
    const env_period_t  p = env_period_of(env_hour(now));
    const env_weather_t w = env_weather_of(env_day(now));
    /* v4：把时段/天气/钓鱼日喂给逻辑层。时段天气影响抽鱼概率，钓鱼日用于
     * ③钓鱼履历记首捕日。每帧都调是安全的——logic 只存三个整数，不碰任何 LVGL 对象。 */
    fishing_set_env((int)p, (int)w);
    fishing_set_day(env_day(now));
    const int key = (int)p * ENV_WEATHER_COUNT + (int)w;

    if (key != s_env_key) {
        s_env_key = key;
        lv_color_t c;
        int opa;
        env_visual(p, w, &c, &opa);
        lv_obj_set_style_bg_color(g_tint, c, 0);
        lv_obj_set_style_bg_opa(g_tint, opa, 0);
        for (int i = 0; i < ENV_RAIN_DROPS; ++i) {
            if (w == ENV_RAIN) lv_obj_clear_flag(g_rain[i], LV_OBJ_FLAG_HIDDEN);
            else              lv_obj_add_flag(g_rain[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    /* 两行：第 1 行时段·天气，第 2 行当日鱼讯。鱼讯按 env_day 选句，同一钓鱼日恒定。
     * 文本整体交给 set_text_cached 门闸：同一天内 buf 完全一致 → 一个 LVGL 调用都不做；
     * 时段切换（每小时）或跨天时 buf 才变 → 各重绘一次，符合预期，不逐帧重绘。 */
    char buf[80];
    snprintf(buf, sizeof(buf), "%s · %s\n%s", env_period_name(p), env_weather_name(w),
             fish_news_of(env_day(now)));
    set_text_cached(g_lbl_env, buf);
}

static void refresh_scene(const fishing_status_t *st) {
    /* 背景图只在钓点真的换了才重设 —— 这是原来的头号开销源：
     * lv_image_set_src 没有"同源短路"，每帧都会 invalidate 整张 240x320（153,600 字节）。 */
    set_img_by_key(g_bg, &s_bg_spot, (int)st->spot, BG_IMG[st->spot]);

    /* 氛围（时段/天气）：自己带已画值门闸，时段没变就一个 LVGL 调用都不做。 */
    refresh_env();

    /* 换竿 / 换饵要看得见：菜单里选完，钓场上的竿和钩上的饵当场就换。
     * 这两组 sprite 早就编进了固件，但 v2 的界面从没引用过 ——
     * 所以"选完鱼竿/鱼饵画面没变化"不是错觉，是真没画。 */
    /* 上机测试：竿贴图固定为小人坐船扬杆，不再随选竿切换（ROD_IMG/s_rod_img 已清理） */
    set_img_by_key(g_bait, &s_bait_img, (int)st->bait, BAIT_IMG[st->bait]);

    /* 双行胶囊：钓场 + 标点/主出鱼。两者都走文本缓存，标点没变时零 LVGL 调用。 */
    set_text_cached(g_lbl_spot, st->ranch_on ? "海洋牧场" : fishing_spot_name(st->spot));
    {
        char hint[64];
        char cap[128];
        subspot_hint(fishing_subspot(), hint, (int)sizeof(hint));
        if (st->ranch_on)
            snprintf(cap, sizeof(cap), "仅深海海鱼 · 得分×2");
        else if (fishing_subspot() >= 0)
            snprintf(cap, sizeof(cap), "%s · %s", fishing_subspot_name(fishing_subspot()), hint);
        else
            snprintf(cap, sizeof(cap), "%s", hint);
        set_text_cached(g_lbl_subspot, cap);
    }

    char buf[160];
    snprintf(buf, sizeof(buf), "得分 %d", st->score);
    set_text_cached(g_lbl_score, buf);
    /* 「最高」永远是摆设（得分只增不减），此处不再刷 g_lbl_high。
     * 金币余额统一在 refresh_ui 末尾刷新，赛事/牧场倒计时再覆盖它。 */

    lv_obj_add_flag(g_fish_scene, LV_OBJ_FLAG_HIDDEN);
    int bob_y = FLOAT_Y;
    const char *hint = "";
    switch (st->state) {
        case STATE_IDLE:    hint = "OK 抛竿 · 长按菜单"; break;
        case STATE_CASTING: hint = "抛竿中…"; bob_y = FLOAT_CAST_Y; break;
        case STATE_WAITING: hint = "等鱼上钩…"; bob_y = FLOAT_Y; break;
        case STATE_BITE:
            hint = "咬钩了！按 OK 提竿";
            bob_y = FLOAT_BITE_Y;
            lv_obj_clear_flag(g_fish_scene, LV_OBJ_FLAG_HIDDEN);
            if (st->cur_species >= 0) {
                set_img_by_key(g_fish_scene, &s_fish_scene, st->cur_species, SIL_IMG[st->cur_species]);
            }
            break;
        default: hint = ""; break;
    }
    place_tackle(bob_y);
    set_text_cached(g_lbl_hint, hint);
}

/* 收线页控件的"已画值"门闸：像素坐标没变就不调 set_size/set_pos，
 * 少一次失效区就少一次重绘（v6 又把对象数加到 100+，门闸更不能省）。 */
static int s_zone_h = -1;
static int s_zone_y = -1;
static int s_mark_y = -1;
static int s_mark_color = -1;
static int s_prg_h  = -1;
static int s_seg[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static int s_echo_tick = -1;
static int s_echo_wrap = 0;
static int s_echo_y[ECHO_N];
static int s_fish_y = -1;
static int s_line_h = -1;
static int s_sonar_fish = -1;
static int s_phase = -1;
static int s_gear = -1;
static int s_pct = -1;
static int s_depth = -1;

static const lv_image_dsc_t *const SONAR_FISH[4] = {
    &sonar_fish_cruise, &sonar_fish_warn, &sonar_fish_burst, &sonar_fish_rest,
};
static const char *const PHASE_TEXT[4] = {"巡游", "蓄力", "冲刺", "歇息"};
/* 四拍色（和试玩页 COL.phase 一致）；回波列按新旧乘不同亮度系数 */
static const uint8_t PHASE_RGB[4][3] = {
    {255, 200, 70}, {255, 96, 96}, {255, 168, 56}, {150, 170, 190},
};
static const uint8_t ECHO_SHADE[4] = {60, 110, 170, 255};

static void refresh_reel(const fishing_status_t *st) {
    char buf[160];
    snprintf(buf, sizeof(buf), "得分 %d", st->score);
    set_text_cached(g_lbl_score, buf);

    int color_key = st->reel_phase;
    if (color_key < 0 || color_key > 3) color_key = 0;

    /* 鱼的节奏只在翻转时切图：黄=巡游，红=蓄力预警，橙=冲刺，灰=歇息。
     * 四张小图都是构建期烘好的，运行时绝不逐像素改色。 */
    set_img_by_key(g_fishmark, &s_mark_color, color_key, SONAR_FISH[color_key]);
    set_img_by_key(g_sonar_fish, &s_sonar_fish, color_key, SONAR_FISH[color_key]);

    /* ===== 左侧声呐：鱼位置只做视觉映射，不回写任何逻辑状态 ===== */
    /* dep 用毫米整数：1m + fishPos/1000*10m + 轻微摆动（试玩页 sin 的整数近似） */
    uint32_t tick = lv_tick_get();
    int wig = (int)((tick / 90U) % 17U);
    int wig_abs = wig > 8 ? 16 - wig : wig;
    int dep = 1000 + st->reel_fish_pos * 10 + wig_abs * 40;
    int fish_y = 56 + dep * (282 - 56) / (12 * 1000) - HUD_H - 5;
    if (fish_y != s_fish_y) {
        s_fish_y = fish_y;
        lv_obj_set_pos(g_sonar_fish, 90, fish_y);
    }
    int line_h = fish_y + 10 - (56 + 3 - HUD_H);
    if (line_h < 1) line_h = 1;
    if (line_h != s_line_h) {
        s_line_h = line_h;
        lv_obj_set_size(g_sonar_line, 1, line_h);
    }
    if (dep != s_depth) {
        s_depth = dep;
        snprintf(buf, sizeof(buf), "%d.%dm", dep / 1000, (dep % 1000) / 100);
        set_text_cached(g_sonar_depth, buf);
    }

    /* 历史回波：每 50ms 只动最老的一列。列 x 固定 -> 不用搬 104 个对象，
     * 亮度按列号分四档 -> 右新左旧一眼可辨；无 alpha、无整屏重绘。 */
    int slot = (int)(tick / ECHO_STEP_MS);
    if (slot != s_echo_tick) {
        s_echo_tick = slot;
        int idx = s_echo_wrap;
        s_echo_wrap = (idx + 1) % ECHO_N;
        int y = 56 + dep * (282 - 56) / (12 * 1000) - HUD_H - 1;
        if (y != s_echo_y[idx]) {
            s_echo_y[idx] = y;
            lv_obj_set_pos(g_echo[idx], 16 + idx, y);
        }
        int band = idx * 4 / ECHO_N;
        int sh = ECHO_SHADE[band];
        lv_color_t ec = lv_color_make(
            5 + (PHASE_RGB[color_key][0] - 5) * sh / 255,
            16 + (PHASE_RGB[color_key][1] - 16) * sh / 255,
            26 + (PHASE_RGB[color_key][2] - 26) * sh / 255);
        lv_obj_set_style_bg_color(g_echo[idx], ec, 0);
    }

    /* ===== 右侧控鱼台：捕捉区换算保持 v5 口径（pos 越大越靠下） ===== */
    int zh = st->reel_bar_h * TRK_H / 1000;
    int top = TRK_Y + st->reel_bar_pos * TRK_H / 1000;
    if (zh < 8) zh = 8;
    if (zh != s_zone_h || top != s_zone_y) {
        s_zone_h = zh;
        s_zone_y = top;
        lv_obj_set_size(g_zone, TRK_W - 2, zh);
        lv_obj_set_pos(g_zone, TRK_X + 1, top);
        lv_obj_set_size(g_zone_fill, TRK_W - 2, zh - 2);
        lv_obj_set_pos(g_zone_fill, TRK_X + 1, top + 1);
    }

    int fy = TRK_Y + st->reel_fish_pos * TRK_H / 1000;
    if (fy != s_mark_y) {
        s_mark_y = fy;
        lv_obj_set_pos(g_fishmark, TRK_X + 8, fy - 5);
    }

    int ph = st->reel_progress * PRG_H / 1000;
    if (ph != s_prg_h) {
        s_prg_h = ph;
        lv_obj_set_size(g_prg_fill, PRG_W, ph);
        lv_obj_set_pos(g_prg_fill, PRG_X, PRG_Y + PRG_H - ph);
    }

    /* 分段进度：只翻变化的那一格；最后两格金色 */
    int seg = st->reel_progress / 100;
    for (int k = 0; k < 10; k++) {
        int want = k < seg ? (k >= 8 ? 2 : 1) : 0;
        if (want == s_seg[k]) continue;
        s_seg[k] = want;
        lv_color_t c = want == 2 ? lv_color_make(255, 200, 70)
                     : want == 1 ? lv_color_make(90, 230, 148)
                                 : lv_color_make(23, 44, 64);
        lv_obj_set_style_bg_color(g_seg[k], c, 0);
    }

    int pct = st->reel_progress / 10;
    if (pct != s_pct) {
        s_pct = pct;
        snprintf(buf, sizeof(buf), "%d%%", pct);
        set_text_cached(g_lbl_pct, buf);
    }

    if (color_key != s_phase) {
        s_phase = color_key;
        lv_color_t c = (color_key == 1) ? lv_color_make(255, 96, 96)
                     : (color_key == 2) ? lv_color_make(255, 168, 56)
                     : (color_key == 3) ? lv_color_make(150, 170, 190)
                     :                    lv_color_make(255, 200, 70);
        lv_obj_set_style_bg_color(g_phase_badge, c, 0);
        set_text_cached(g_lbl_gear, PHASE_TEXT[color_key]);
    }

    int gear = st->reel_gear ? 1 : 0;
    if (gear != s_gear) {
        s_gear = gear;
        lv_obj_set_style_bg_color(g_gear0, gear == 0 ? lv_color_make(29, 107, 86)
                                                     : lv_color_make(12, 30, 50), 0);
        lv_obj_set_style_bg_color(g_gear1, gear == 1 ? lv_color_make(29, 107, 86)
                                                     : lv_color_make(12, 30, 50), 0);
    }

    const fish_species_t *f = fishing_species_info(st->cur_species);
    set_text_cached(g_lbl_reel, f ? f->name : "");
    /* 「按住 OK 抬竿 · 松开落下」是面板固定文案，已移到 show_only(1) 里只在切面板时写一次 */
}

/* 结算页要停 2.2 秒（约 110 帧），全部走缓存收益最明显。
 * key：>=0 = 鱼种，-1 = 跑鱼的默认剪影。 */
static int s_res_img = -99;

/* 赛事证书页刷新：只在进入时算一次，靠值缓存避免周期重绘。
 * 段位口径：本场得分 >= 门槛则晋级一档（最多到大师），否则保级。 */
static int s_award_shown = -1;   /* 上次画的场次序号，-1=未画；同一场不重算重绘 */
static void refresh_award(void) {
    if (s_award_shown == s_tn.end_ms) return;   /* 同一场证书：一次画完不再碰 LVGL */
    s_award_shown = s_tn.end_ms;
    char buf[96];

    /* v6 设定4 大师赛：冲数量+总重，对比本地幽灵对手（你 vs 上次最好的你）。
     * 复用证书页 4 个 label，不走段位晋级；结算提交幽灵纪录并立刻落盘。 */
    if (s_tn.master) {
        int gh_c = 0, gh_w = 0;
        fishing_ghost_get(&gh_c, &gh_w);         /* 提交前的旧纪录 = 幽灵 */
        /* 首次挑战没有历史纪录：给一个固定基准对手，避免"幽灵 0条0kg"像没人参加。
         * 基准 = 8 条 / 3000g，仅用于首次对比；提交后幽灵仍存自己的真实成绩。 */
        bool first = (gh_c == 0 && gh_w == 0);
        int base_c = first ? 8 : gh_c;
        int base_w = first ? 3000 : gh_w;
        bool beat = (s_tn.catches > base_c) ||
                    (s_tn.catches == base_c && s_tn.weight_g > base_w);
        fishing_ghost_submit(s_tn.catches, s_tn.weight_g);
        nvs_save_now();

        lv_label_set_text(g_award_title, "大 师 挑 战 赛");
        lv_label_set_text(g_award_rank, beat ? "超越自己！" : "再战一次");
        /* 体重字段已修复为真实克数，kg 用一位小数（避免全是 0kg）。
         * 分行显示：主行=你的成绩，底行=对手成绩，各自远短于屏宽不再出屏。 */
        snprintf(buf, sizeof(buf), "你 %d条/%d.%dkg",
                 s_tn.catches, s_tn.weight_g / 1000, (s_tn.weight_g % 1000) / 100);
        set_text_cached(g_award_sub, buf);
        snprintf(buf, sizeof(buf), "+%d 分", s_tn.score);
        set_text_cached(g_award_pts, buf);
        snprintf(buf, sizeof(buf), "%s %d条/%d.%dkg · 数量优先",
                 first ? "基准" : "对手", base_c, base_w / 1000, (base_w % 1000) / 100);
        set_text_cached(g_award_stats, buf);
        return;
    }

    /* 段位赛：原有晋级逻辑，一行未改 */
    int old_rank = s_tn_rank;
    if (s_tn.score >= 300)      s_tn_rank = 3;      /* 大师 */
    else if (s_tn.score >= 180) s_tn_rank = 2;      /* 资深 */
    else if (s_tn.score >= 80)  s_tn_rank = 1;      /* 正式 */
    if (s_tn_rank > old_rank) nvs_save_tourney();   /* 晋级才写盘 */
    if (s_tn.score > s_tn_best) { s_tn_best = s_tn.score; nvs_save_tourney(); }

    /* 段位大字 / 副标 / 积分 / 数据行：直接 set_text（进入证书页只走一次） */
    lv_label_set_text(g_award_title, "晋 级 证 书");
    lv_label_set_text(g_award_rank, TN_RANKS[s_tn_rank]);
    if (s_tn_rank > old_rank) {
        snprintf(buf, sizeof(buf), "从 %s 晋级", TN_RANKS[old_rank]);
    } else {
        snprintf(buf, sizeof(buf), "保级 · %s", TN_RANKS[s_tn_rank]);
    }
    lv_label_set_text(g_award_sub, buf);
    snprintf(buf, sizeof(buf), "+%d", s_tn.score);
    lv_label_set_text(g_award_pts, buf);
    int used = TOURNEY_DURATION_MS / 1000;   /* 赛事打满全程：用时 1:30 */
    int species = 0; for (int i = 0; i < FISH_SPECIES_COUNT; ++i) if (s_tn.species_bits & (1u << i)) species++;
    const char *grade = s_tn.score >= 180 ? "S" : (s_tn.score >= 80 ? "A" : "B");
    snprintf(buf, sizeof(buf), "鱼种 %d · 用时 %d:%02d · 评级 %s",
             species, used / 60, used % 60, grade);
    lv_label_set_text(g_award_stats, buf);
}

static void refresh_result(const fishing_status_t *st) {
    const catch_result_t *res = fishing_last_catch();
    char buf[192];
    if (st->state == STATE_CATCH && res && res->species >= 0) {
        const fish_species_t *f = fishing_species_info(res->species);
        set_img_by_key(g_res_img, &s_res_img, res->species, FISH_IMG[res->species]);
        snprintf(buf, sizeof(buf), "%s  %s", f->name, fishing_rarity_name((rarity_t)f->rarity));
        set_text_cached(g_res_name, buf);
        /* 评分与金币分两行：评分=钓得好不好，金币=这条鱼卖多少钱。 */
        snprintf(buf, sizeof(buf), "%d.%d 厘米 · %d 克\n评分 +%d 分\n卖鱼 +%d 金币%s",
                 res->len_mm / 10, res->len_mm % 10, res->wgt_g, res->score, res->coin,
                 res->perfect ? "\n完美钓获！" : "");
        set_text_cached(g_res_info, buf);
        set_text_cached(g_lbl_hint, res->first_catch ? "新收录！加入图鉴" : "已放入图鉴");
    } else {
        set_img_by_key(g_res_img, &s_res_img, -1, SIL_IMG[0]);
        set_text_cached(g_res_name, "跑鱼了…");
        set_text_cached(g_res_info, "再试一次，注意提前跟竿");
        set_text_cached(g_lbl_hint, "别灰心");
    }
    snprintf(buf, sizeof(buf), "得分 %d", st->score);
    set_text_cached(g_lbl_score, buf);
}

static void refresh_menu(const fishing_status_t *st) {
    char buf[96];
    /* 概念图分列：key 由静态 label 显示，这里只刷右侧 value（真实状态） */
    for (int i = 0; i < MENU_ROWS; ++i) {
        const char *txt = "";
        switch (i) {
            case 0: txt = ""; break;   /* 「开始钓鱼」整行是标题，右侧留空 */
            case 1: txt = fishing_rod_name(st->rod); break;
            case 2: txt = fishing_bait_name(st->bait); break;
            case 3: txt = fishing_spot_name(st->spot); break;
            case 4: snprintf(buf, sizeof(buf), "%d/%d", st->codex_total, FISH_SPECIES_COUNT); txt = buf; break;
            case 5: txt = fishing_audio_is_muted() ? "关" : "开"; break;
            case 6: txt = TN_RANKS[s_tn_rank]; break;   /* 赛事行显示当前段位 */
            case 7: snprintf(buf, sizeof(buf), "%d金币", fishing_get_credits()); txt = buf; break;  /* 竿属性：可用金币 */
            case 8: {                                                            /* 大师赛：幽灵纪录 */
                int gc = 0, gw = 0; fishing_ghost_get(&gc, &gw);
                snprintf(buf, sizeof(buf), "%d条/%dg", gc, gw); txt = buf; break;
            }
            default: break;
        }
        set_text_cached(g_menu_rows[i], txt);
    }
    /* 选中态：切换卡片自身底色 + 移动左红竖条；只在 idx 真正变化时动。 */
    if (g_menu_sel_last != g_menu_idx) {
        if (g_menu_sel_last >= 0 && g_menu_sel_last < MENU_ROWS) {
            lv_obj_set_style_bg_color(g_menu_cards[g_menu_sel_last], lv_color_make(16, 32, 54), 0);
        }
        g_menu_sel_last = g_menu_idx;
        lv_obj_set_style_bg_color(g_menu_cards[g_menu_idx], lv_color_make(24, 46, 74), 0);
        lv_obj_set_pos(g_menu_selbar, 10, 40 + g_menu_idx * 26);
    }

    /* 钓点这一行：没解锁的钓点选不进去（fishing_set_spot 会拒绝），
     * 但之前这版只做了"静默跳过"，玩家按住上下键画面纹丝不动，看上去就是坏了
     * （社区反馈的原话是"不能更换钓点"）。光标停在这一行时，把还差几条直接写在
     * 提示条上 —— 选中/进入编辑两种状态都给，因为"按了没反应"正是发生在编辑态。 */
    char hb[64];
    const char *hint;
    int locked = fishing_next_locked_spot();
    if (g_menu_idx == 3 && locked >= 0) {
        snprintf(hb, sizeof(hb), "再钓 %d 条解锁 %s",
                 fishing_spot_unlock_left((spot_t)locked), fishing_spot_name((spot_t)locked));
        hint = hb;
    } else if (g_menu_edit) {
        hint = "上下改值·OK确认";
    } else {
        hint = "上下选·OK进入·长按返回";
    }
    set_text_cached(g_lbl_hint, hint);
}

/* v6 设定4：鱼竿属性页刷新。只在打开时调，逐行比对缓存防重绘。 */
static void refresh_rod_attr(void) {
    static const char *const ATTR_NAME[ROD_ATTR_COUNT] = { "诱鱼", "线强", "稳甜区", "精准" };
    static const char *const ATTR_DESC[ROD_ATTR_COUNT] = {
        "适配鱼更多", "大鱼少掉速", "冲刺更稳", "提竿更宽容"
    };
    char buf[32];
    snprintf(buf, sizeof(buf), "%s", fishing_rod_name(s_rod_attr_rod));
    set_text_cached(g_ra_coins, buf);
    for (int a = 0; a < ROD_ATTR_COUNT; ++a) {
        int lv = fishing_rod_attr_level(s_rod_attr_rod, a);
        int cost = fishing_rod_attr_cost(lv);
        set_text_cached(g_ra_rows[a], ATTR_NAME[a]);
        set_text_cached(g_ra_desc[a], ATTR_DESC[a]);
        /* 价格：满级显示 MAX，否则显示金币数 */
        if (lv >= ROD_ATTR_MAX_LEVEL) snprintf(buf, sizeof(buf), "MAX");
        else                          snprintf(buf, sizeof(buf), "%d", cost);
        set_text_cached(g_ra_price[a], buf);
        /* pip 条：只在等级真变化时改色（防每帧 invalidate） */
        if (s_ra_pip_last[a] != lv) {
            s_ra_pip_last[a] = lv;
            for (int k = 0; k < ROD_ATTR_MAX_LEVEL; ++k)
                lv_obj_set_style_bg_color(g_ra_pips[a][k],
                    (k < lv) ? CLR_GOLD : CLR_PIP_OFF, 0);
        }
    }
    /* 选中红竖条跟随；选中行底色靠竖条标识，不新建高亮对象 */
    if (s_ra_sel_last != s_rod_attr_sel) {
        s_ra_sel_last = s_rod_attr_sel;
        lv_obj_set_pos(g_ra_selbar, 14, 82 + s_rod_attr_sel * 40);
    }
}

/* key：>=0 = 已收录（用鱼种序号），否则 = -(idx+1) 表示未收录剪影 */
static int s_cdx_img = -9999;

/* 取偏好的第一种饵料名，mask 位低位优先；mask 为 0（不挑饵）返回 NULL。
 * 只列一种：三个饵全列成"蚯蚓/面团/亮片"会把这一行撑出 240px 屏。 */
static const char *first_bait_name(uint8_t mask) {
    if (mask & 0x01u) return fishing_bait_name(BAIT_WORM);
    if (mask & 0x02u) return fishing_bait_name(BAIT_DOUGH);
    if (mask & 0x04u) return fishing_bait_name(BAIT_LURE);
    return NULL;
}

/* ===================== 收集里程碑（纯提示，不奖励任何数值） =====================
 * 图鉴要能给出长期目标感：每集齐一批就点亮一个名号。
 * 纯文案 —— 不进逻辑层、不写存档、不影响计分和掉落，只是把"下一个名号叫什么、
 * 还差几种"讲清楚。阈值最后一个用 FISH_SPECIES_COUNT 派生，将来加鱼不用改这里。 */
typedef struct {
    int need;              /* 集齐多少种算达成 */
    const char *name;      /* 里程碑名 */
} codex_mile_t;

static const codex_mile_t CODEX_MILES[] = {
    {  4, "初识水性" },
    {  8, "渐入佳境" },
    { 12, "半塘好手" },
    { 16, "远近闻名" },
    { 20, "一方霸主" },
    { FISH_SPECIES_COUNT, "竿影大成" },
};
#define CODEX_MILE_COUNT ((int)(sizeof(CODEX_MILES) / sizeof(CODEX_MILES[0])))

/* 下一个还没达成的里程碑（返回它的达成数，名字写到 *name）。
 * 全都达成了就返回最后一条，调用方靠"已集齐"分支区分。 */
static int codex_next_mile(int collected, const char **name) {
    for (int i = 0; i < CODEX_MILE_COUNT; ++i) {
        if (collected < CODEX_MILES[i].need) {
            *name = CODEX_MILES[i].name;
            return CODEX_MILES[i].need;
        }
    }
    *name = CODEX_MILES[CODEX_MILE_COUNT - 1].name;
    return CODEX_MILES[CODEX_MILE_COUNT - 1].need;
}

static void refresh_codex(const fishing_status_t *st) {
    (void)st;
    int idx = fishing_codex_cursor();
    const fish_species_t *f = fishing_species_info(idx);
    bool seen = fishing_codex_is_seen(idx);
    char buf[192];

    set_img_by_key(g_cdx_img, &s_cdx_img, seen ? idx : -(idx + 1),
                   seen ? FISH_IMG[idx] : SIL_IMG[idx]);
    if (seen) {
        snprintf(buf, sizeof(buf), "%d. %s · %s%s", idx + 1, f->name,
                 fishing_rarity_name((rarity_t)f->rarity),
                 fishing_codex_is_perfect(idx) ? " ✓" : "");
        set_text_cached(g_cdx_name, buf);
        /* 最大纪录放在图鉴第二行最显眼处（原来是"最长 …"，措辞改成"最大"，
         * 和玩家说的"同类最大鱼的尺寸"直接对上）。累计钓获条数在底部进度行已有，
         * 这一行腾出的位置给最大重量，v4 的履历信息不因加标点而丢失。 */
        {
            int bl = fishing_codex_best_len(idx);
            int wg = fishing_codex_best_wgt(idx);
            if (wg > 0) snprintf(buf, sizeof(buf), "最大 %d.%d 厘米 · %d.%d千克",
                                 bl / 10, bl % 10, wg / 1000, (wg % 1000) / 100);
            else        snprintf(buf, sizeof(buf), "最大 %d.%d 厘米 · 重量未记录",
                                 bl / 10, bl % 10);
            set_text_cached(g_cdx_meta, buf);
        }
        /* ③履历：首次钓鱼日 + 首捕标点。0 值（老存档迁移/未设置）显示措辞，
         * 绝不让"第 0 天"这种破绽出现在屏上。标点只显示玩家自己钓到时的位置，
         * 未收录行不剧透 —— 那一行只给主栖息地。 */
        {
            int fd = fishing_codex_first_day(idx);
            int ss = fishing_codex_subspot(idx);
            char day_buf[24];   /* "第%d日"最坏 17 字节，24 留足 */
            if (fd > 0) snprintf(day_buf, sizeof(day_buf), "第%d日", fd);
            else        snprintf(day_buf, sizeof(day_buf), "很久以前");
            if (ss >= 0) snprintf(buf, sizeof(buf), "首次 %s · %s",
                                  day_buf, fishing_subspot_name(ss));
            else         snprintf(buf, sizeof(buf), "首次 %s · 标点未知", day_buf);
            set_text_cached(g_cdx_hist, buf);
        }
        set_text_cached(g_cdx_desc, f->desc);
    } else {
        set_text_cached(g_cdx_hist, "");   /* 未收录：履历行留空，不剧透 */
        snprintf(buf, sizeof(buf), "%d. ???", idx + 1);
        set_text_cached(g_cdx_name, buf);
        snprintf(buf, sizeof(buf), "%s · 栖息于%s", fishing_rarity_name((rarity_t)f->rarity),
                 fishing_spot_name((spot_t)f->spot));
        set_text_cached(g_cdx_meta, buf);
        set_text_cached(g_cdx_desc, "还没有见过它，钓上来就能解锁");
    }
    /* 性格钩子：收录与否都显示 —— 没见过时它正好是"为什么要去钓它"的由头。 */
    set_text_cached(g_cdx_lore, f->lore);
    /* 体型范围 + 偏好饵料：收录与否都显示 —— 没钓到时它正好是"去哪钓、用什么饵"的提示。 */
    {
        const int lo = f->len_min_mm / 10;
        const int hi = f->len_max_mm / 10;
        const char *bait = first_bait_name(f->bait_mask);
        if (bait) snprintf(buf, sizeof(buf), "体型 %d-%d 厘米 · 爱%s", lo, hi, bait);
        else      snprintf(buf, sizeof(buf), "体型 %d-%d 厘米", lo, hi);
        set_text_cached(g_cdx_size, buf);
    }
    fishing_status_t s2;
    fishing_get_status(&s2);
    /* 里程碑：下一个名号 + 集齐它需要多少种 */
    {
        const char *mname = NULL;
        int need = codex_next_mile(s2.codex_total, &mname);
        if (s2.codex_total >= FISH_SPECIES_COUNT) {
            snprintf(buf, sizeof(buf), "已集齐 %d 种 · %s", FISH_SPECIES_COUNT, mname);
        } else {
            snprintf(buf, sizeof(buf), "集齐 %d 种 · %s", need, mname);
        }
        set_text_cached(g_cdx_mile, buf);
    }
    /* 收集进度 + 百分比 + 累计钓获条数（百分比用整数算，避免浮点） */
    snprintf(buf, sizeof(buf), "收录 %d/%d（%d%%）  钓获 %d",
             s2.codex_total, FISH_SPECIES_COUNT,
             s2.codex_total * 100 / FISH_SPECIES_COUNT,
             s2.total_catch);
    set_text_cached(g_cdx_prog, buf);
    /* 「上下翻·OK详情·长按返回」是面板固定文案，已移到 show_only(4) 里只在切面板时写一次 */
}

/* ===================== v5 C+2：三个新页面刷新 ===================== */
static int subspot_count_of(int spot) {
    int n = 0;
    for (int i = 0; i < FISH_SUBSPOT_COUNT; ++i) {
        const subspot_cfg_t *ss = fishing_subspot_info(i);
        if (ss && ss->spot == (unsigned char)spot) n++;
    }
    return n;
}

static const char *period_short(unsigned mask) {
    if (mask & FISH_PERF_MORNING) return "晨";
    if (mask & FISH_PERF_NOON)    return "午";
    if (mask & FISH_PERF_DUSK)    return "昏";
    if (mask & FISH_PERF_NIGHT)   return "夜";
    return "全天";
}

static void refresh_spot_pick(void) {
    char buf[64];
    static const char *const HOOKS[FISH_SPOT_COUNT] = {
        "晨晴 · 白条成群", "昏雨 · 鳜鱼藏石缝", "夜晴 · 金枪旗鱼",
        "黄昏 · 鲈鱼洄游", "夜晴 · 灯光诱鱼",
    };
    /* v6 设定2 第6行：海洋牧场。动态显示金币余额/门槛，只出深海海鱼。 */
    {
        int cr = fishing_get_credits();
        if (fishing_ranch_active()) set_text_cached(g_spot_names[5], "海洋牧场·在场");
        else                        set_text_cached(g_spot_names[5], "海洋牧场");
        /* 金币余额并入副标（x=48 起，"金币 8888/800 · 仅海鱼" 宽129 → 到177 < 196的"新"标）。
         * hooks[5] 置空：原 x=176 放"金币 %d / %d"宽90会出屏(266>240)。 */
        set_text_cached(g_spot_hooks[5], "");
        snprintf(buf, sizeof(buf), "金币 %d/%d · 仅海鱼", cr, RANCH_TICKET_COST);
        set_text_cached(g_spot_subs[5], buf);
        lv_obj_set_style_img_opa(g_spot_thumbs[5], cr >= RANCH_TICKET_COST ? 255 : 120, 0);
        lv_obj_set_style_text_color(g_spot_names[5], cr >= RANCH_TICKET_COST ? GOLD_C : lv_color_make(120, 132, 148), 0);
    }
    static int drawn_sel = -1;
    static int drawn_lock_mask = -1;   /* 解锁状态影子：只在变化时动文字颜色，避免每帧 invalidate */
    int lock_mask = 0;
    for (int i = 0; i < FISH_SPOT_COUNT; ++i) {
        const bool unlocked = fishing_spot_unlocked((spot_t)i);
        if (!unlocked) lock_mask |= (1 << i);
        snprintf(buf, sizeof(buf), "%d处标点", subspot_count_of(i));
        set_text_cached(g_spot_subs[i], buf);
        set_text_cached(g_spot_names[i], fishing_spot_name((spot_t)i));
        if (unlocked) {
            /* 已解锁：保留原来的鱼情提示与 NEW 标 */
            set_text_cached(g_spot_hooks[i], HOOKS[i]);
            set_text_cached(g_spot_new[i], (i >= 3 && i < FISH_SPOT_COUNT) ? "NEW" : "");
        } else {
            /* 未解锁：把鱼情换成明确门槛，玩家一眼看懂"不是坏了，是还没开" */
            int left = fishing_spot_unlock_left((spot_t)i);
            snprintf(buf, sizeof(buf), "未解锁 · 还差 %d 条", left);
            set_text_cached(g_spot_hooks[i], buf);
            set_text_cached(g_spot_new[i], "锁");
        }
    }
    /* 解锁状态翻转才改色：未解锁整行文字压暗、缩略图调暗，已解锁恢复。 */
    if (drawn_lock_mask != lock_mask) {
        drawn_lock_mask = lock_mask;
        for (int i = 0; i < FISH_SPOT_COUNT; ++i) {
            bool locked = (lock_mask & (1 << i)) != 0;
            lv_obj_set_style_text_color(g_spot_names[i],
                locked ? lv_color_make(120, 132, 148) : WHITE_C, 0);
            lv_obj_set_style_text_color(g_spot_subs[i],
                locked ? lv_color_make(96, 108, 124) : TEAL_C, 0);
            lv_obj_set_style_text_color(g_spot_hooks[i],
                locked ? lv_color_make(214, 158, 92) : MUTED_C, 0); /* 门槛用暖色更醒目 */
            lv_obj_set_style_img_opa(g_spot_thumbs[i], locked ? 120 : 255, 0);
        }
    }
    /* 选中态只在光标真的移动时碰样式（周期性重设样式=整页重绘） */
    if (drawn_sel != g_spot_pick_idx) {
        if (g_spot_pick_idx < 0) g_spot_pick_idx = 0;
        if (g_spot_pick_idx >= FISH_SPOT_COUNT + 1) g_spot_pick_idx = FISH_SPOT_COUNT;
        for (int i = 0; i < FISH_SPOT_COUNT + 1; ++i)
            lv_obj_set_style_bg_color(g_spot_rows[i],
                (i == g_spot_pick_idx) ? lv_color_make(24, 46, 74) : lv_color_make(16, 32, 54), 0);
        lv_obj_set_pos(g_spot_selbar, 10, 52 + g_spot_pick_idx * 36);
        drawn_sel = g_spot_pick_idx;
    }
}

static void refresh_sub_pick(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    char buf[96];
    snprintf(buf, sizeof(buf), "%s · 选标点", fishing_spot_name(st.spot));
    set_text_cached(g_sub_title, buf);

    int ids[2] = { -1, -1 };
    int n = 0;
    for (int i = 0; i < FISH_SUBSPOT_COUNT && n < 2; ++i) {
        const subspot_cfg_t *ss = fishing_subspot_info(i);
        if (ss && ss->spot == (unsigned char)st.spot) ids[n++] = i;
    }
    static int drawn_sel = -999;
    const int cur = fishing_subspot();
    for (int i = 0; i < 2; ++i) {
        if (ids[i] < 0) {
            set_text_cached(g_sub_names[i], "");
            set_text_cached(g_sub_fish[i], "");
            set_text_cached(g_sub_hooks[i], "");
            set_text_cached(g_sub_marks[i], "");
            continue;
        }
        const subspot_cfg_t *ss = fishing_subspot_info(ids[i]);
        char fish_hint[64];
        subspot_hint(ids[i], fish_hint, (int)sizeof(fish_hint));
        set_text_cached(g_sub_names[i], ss->name);
        snprintf(buf, sizeof(buf), "出鱼：%s", fish_hint);
        set_text_cached(g_sub_fish[i], buf);
        set_text_cached(g_sub_hooks[i], ss->hook);
        set_text_cached(g_sub_marks[i], (ids[i] == cur) ? "选中" : "");
    }
    if (drawn_sel != cur) {
        for (int i = 0; i < 2; ++i) {
            if (ids[i] < 0) continue;
            lv_obj_set_style_border_color(g_sub_cards[i],
                (ids[i] == cur) ? lv_color_make(198, 76, 104)
                                : lv_color_make(120, 156, 190), 0);
        }
        drawn_sel = cur;
    }
}

static void refresh_codex_list(void) {
    static int img_key[CODEX_LIST_ROWS] = { -9999, -9999, -9999, -9999 };
    const int top = fishing_codex_cursor();
    fishing_status_t s2;
    fishing_get_status(&s2);
    char buf[128];
    for (int r = 0; r < CODEX_LIST_ROWS; ++r) {
        const int idx = (top + r) % FISH_SPECIES_COUNT;
        const fish_species_t *f = fishing_species_info(idx);
        if (!f) continue;
        const bool seen = fishing_codex_is_seen(idx);
        const int ss = seen ? fishing_codex_subspot(idx) : -1;
        const int key = seen ? idx : -(idx + 1);
        if (key != img_key[r]) {
            img_key[r] = key;
            lv_img_set_src(g_cdx_l_img[r], seen ? THUMB_FISH_IMG[idx] : THUMB_SIL_IMG[idx]);
        }
        snprintf(buf, sizeof(buf), "%d. %s", idx + 1, seen ? f->name : "???");
        set_text_cached(g_cdx_l_name[r], buf);
        if (seen && ss >= 0)
            snprintf(buf, sizeof(buf), "%s·%s",
                     fishing_spot_name((spot_t)f->spot), fishing_subspot_name(ss));
        else
            snprintf(buf, sizeof(buf), "%s", fishing_spot_name((spot_t)f->spot));
        set_text_cached(g_cdx_l_where[r], buf);
        {
            const char *bait = first_bait_name(f->bait_mask);
            if (bait) snprintf(buf, sizeof(buf), "%s · %s", period_short(f->period_pref), bait);
            else      snprintf(buf, sizeof(buf), "%s", period_short(f->period_pref));
        }
        set_text_cached(g_cdx_l_when[r], buf);
        if (seen) {
            const int bl = fishing_codex_best_len(idx);
            snprintf(buf, sizeof(buf), "%d.%dcm", bl / 10, bl % 10);
        } else {
            snprintf(buf, sizeof(buf), "%d-%dcm", f->len_min_mm / 10, f->len_max_mm / 10);
        }
        set_text_cached(g_cdx_l_size[r], buf);
    }
    /* 底部计数行动态生成：数量一律取常量，效果图里的「27/12」不许抄进源码 */
    snprintf(buf, sizeof(buf), "已收录 %d 种 · 标点 %d 处", s2.codex_total, FISH_SUBSPOT_COUNT);
    set_text_cached(g_lbl_hint, buf);
}

/* 顶栏中间项金币余额：卖鱼进账 / 牧场门票 / 竿升级都花它。
 * 每帧读余额但 set_text_cached 只在变化时写，符合防卡顿铁律。
 * 过万用 k 缩写（如 12.3k），保证任何余额都不压右侧电池。
 * 独立成函数：属性页提前 return 前也要刷，否则升级扣了钱顶栏不跟着变。 */
static void hud_credits_refresh(void) {
    char cbuf[24];
    int cr = fishing_get_credits();
    if (cr >= 10000)
        snprintf(cbuf, sizeof(cbuf), "金币 %dk", cr / 1000);
    else
        snprintf(cbuf, sizeof(cbuf), "金币 %d", cr);
    set_text_cached(g_lbl_high, cbuf);
}

static void refresh_ui(void) {
    fishing_status_t st;
    fishing_get_status(&st);
    hud_batt_refresh();                    /* 顶栏电量：所有页面都刷新 */
    if (s_rod_attr_open) {                 /* v6 设定4：鱼竿属性升级页 */
        show_only(10); refresh_rod_attr();
        hud_credits_refresh();             /* 升级扣金币后顶栏立即跟着变 */
        return;
    }
    if (s_ranch_pick) {                    /* 牧场档位选择：上下选 300/500/800 */
        show_only(9);
        char buf[40];
        int ticket = fishing_ranch_ticket(s_ranch_tier);
        set_text_cached(g_tn_title, "海洋牧场");
        snprintf(buf, sizeof(buf), "门票 %d 金币", ticket);
        set_text_cached(g_tn_line1, buf);
        snprintf(buf, sizeof(buf), "<  第%d档 / 共3档  >", s_ranch_tier + 1);
        set_text_cached(g_tn_line2, buf);
        return;
    }
    if (s_ranch_show) {                    /* 牧场退场结算：回本/盈利结果 */
        show_only(9);
        return;
    }
    if (s_tn_starting) {                   /* 赛事准备页：先弹提示，等玩家按 OK 开钓 */
        show_only(9);
        return;
    }
    if (s_tn.on && s_tn.remain_ms <= 0) {  /* 赛事时间到：证书页优先 */
        show_only(8); refresh_award();
        return;
    }
    switch (st.state) {
        case STATE_MENU:                       show_only(3); refresh_menu(&st);        break;
        case STATE_CODEX:
        case STATE_CODEX_INFO:                 show_only(4); refresh_codex(&st);       break;
        case STATE_SPOT_SELECT:                show_only(5); refresh_spot_pick();      break;
        case STATE_SUBSPOT:                    show_only(6); refresh_sub_pick();       break;
        case STATE_CODEX_LIST:                 show_only(7); refresh_codex_list();     break;
        case STATE_REELING:                    show_only(1); refresh_reel(&st);        break;
        case STATE_CATCH:
        case STATE_ESCAPE:                     show_only(2); refresh_result(&st);      break;
        default:                               show_only(0); refresh_scene(&st);       break;
    }
    /* 顶栏中间项金币余额（赛事/牧场倒计时会在下面覆盖，结束不再覆盖即恢复）。 */
    hud_credits_refresh();
    /* 赛事进行中：顶栏中间项改为倒计时 mm:ss（原来是"最高 xxx"）。
     * 只在秒数变化时 set_text（缓存比对），不每帧重绘，符合防卡顿铁律。 */
    if (s_tn.on && s_tn.remain_ms > 0) {
        int sec = (s_tn.remain_ms + 999) / 1000;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sec / 60, sec % 60);
        set_text_cached(g_lbl_high, tbuf);
    } else if (st.ranch_on && st.ranch_left_ms > 0) {
        /* v6 设定2 海洋牧场倒计时：只在秒变化时 set_text（缓存比对，防卡顿）。 */
        int sec = (st.ranch_left_ms + 999) / 1000;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sec / 60, sec % 60);
        set_text_cached(g_lbl_high, tbuf);
    }
}

/* ===================== 按键处理 ===================== */
static void menu_change_value(int dir) {
    /* 三项都走逻辑层的 fishing_cycle_*：策略（尤其是"只在已解锁钓点之间跳"）
     * 在那边有单测钉着，UI 只负责把按下的方向递过去。
     * 钓点换不动时这里不弹提示 —— 光标停在第 3 行时 refresh_menu() 已经把
     * "再钓 N 条解锁 X" 常驻在提示条上，按下的一刻就能对上，不用另设一闪而过的话。 */
    if (g_menu_idx == 1)      (void)fishing_cycle_rod(dir);
    else if (g_menu_idx == 2) (void)fishing_cycle_bait(dir);
    else if (g_menu_idx == 3) (void)fishing_cycle_spot(dir);
}

/* ===================== 收线：直接读按键电压判"按住" =====================
 *
 * 为什么不靠按键事件：BSP 只注册了 PRESS_DOWN / SINGLE_CLICK / DOUBLE_CLICK /
 * LONG_PRESS_START（components/bsp/src/bsp_button.c:118-124），**没有松手事件**。
 * button 组件在按住满 1500ms 后松手走 PRESS_LONG_PRESS_UP_CHECK 分支，只发
 * PRESS_UP / LONG_PRESS_UP / PRESS_END —— 应用层一个都收不到，于是捕捉区贴顶下不来；
 * 就算正常触发，SINGLE_CLICK 也要松手后再等 short_press_time(180ms) 才有。
 * 收线恰好就是要按住一两秒的玩法，所以这里改成每帧读一次 ADC 电压问"手指在不在"。
 *
 * 电压表复用 bsp_pins.h，与 button_level()（bsp_button.c:40-65）同源，
 * 换了分压电阻只要改 bsp_pins.h 一处，不会出现第二套窗口。
 * 命名不带 g_/s_ 前缀：tools/check_c_sanity.py 只对 g_* / s_* 做声明校验，
 * 这条带 const 的数组声明不匹配它的正则（与 bsp_button.c:14 保持同一写法）。 */
static const uint16_t BTN_MV[BSP_BTN_COUNT][2] = BSP_BTN_MV_TABLE;

#define REEL_ADC_FAIL_MAX 10      /* 连续读失败这么多帧（200ms）就退回事件路径 */

static bool g_adc_live        = false;  /* 本局收线里 ADC 是否已确认过一次"按下" */
static int  g_adc_fail        = 0;      /* 连续读失败帧数 */
static bool g_reel_seen_press = false;  /* 本局收线是否见过一次 PRESS */

/* 0 = 松开，1 = 按住，-1 = 读数不可用 */
static int ok_key_state(void) {
    const int mv = bsp_button_read_mv();
    if (mv < 0) return -1;
    return (mv >= BTN_MV[BSP_BTN_OK][0] && mv < BTN_MV[BSP_BTN_OK][1]) ? 1 : 0;
}

/* 每帧（20ms）喂一次 OK 电平，只在 STATE_REELING 调用。
 *
 * g_adc_live 这道闸门解决三件事：
 *   1) 模拟器（FoloToy Passport Simulator 在 ADC 层注入电压，OK=595mV/松开=3300mV）
 *      物理按住要满 300ms 才把 ADC 置成 595，头 300ms 仍是 3300；
 *      没有这道闸门，进收线时会被误判成"松手"让捕捉区先掉一下。
 *   2) 真机第一帧就能读到按下，之后全程走电平，不吃任何事件延迟。
 *   3) 读不出来时自动退回原来的事件路径，且不会被锁死在降级模式。 */
static void reel_poll_hold(void) {
    const int s = ok_key_state();
    if (s < 0) {
        /* 读失败这一帧【不喂】：把"不知道"当成"松手"，一次读取抖动就会误落一次。 */
        if (++g_adc_fail >= REEL_ADC_FAIL_MAX) g_adc_live = false;
        return;
    }
    g_adc_fail = 0;
    if (s == 1) {
        g_adc_live = true;
        fishing_reel_hold_sample(true);
        return;
    }
    if (g_adc_live) fishing_reel_hold_sample(false);   /* 只有确认过按下，才允许判松手 */
}

static void handle_btn(bsp_btn_t btn, bsp_btn_ev_t ev) {
    fishing_status_t st;
    fishing_get_status(&st);

    /* ---- 先吞掉"长按补发的那个单击" ----
     * iot_button 只在按满 long_press_time(1.5s) 时才走长按分支；我们的长按阈值
     * 是 0.7s，玩家按 0.7~1.5 秒松手时组件会再补发一个 SINGLE_CLICK。长按刚把
     * 菜单开出来，这个迟到的单击就会被当成「OK 确认」落在第 0 项「开始钓鱼」上
     * —— 菜单一闪即关还顺手抛竿（模拟器实测复现过）。
     * 必须放在所有状态分支之前，否则菜单/图鉴会先把它吃掉。 */
    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK && fishing_hold_take_stale_click()) {
        return;
    }

    /* ---- 牧场退场结算页：OK / 长按关闭，回到场景 ---- */
    if (s_ranch_show) {
        if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK) {
            s_ranch_show = false;
            fishing_audio_play(SFX_CLICK);
        }
        return;
    }

    /* ---- 牧场档位选择页：上下选 300/500/800 / OK 进场 / 长按返回 ---- */
    if (s_ranch_pick) {
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)        s_ranch_tier = (s_ranch_tier + RANCH_TICKET_TIERS - 1) % RANCH_TICKET_TIERS;
        else if (btn == BSP_BTN_DOWN) s_ranch_tier = (s_ranch_tier + 1) % RANCH_TICKET_TIERS;
        else if (btn == BSP_BTN_OK) {
            if (fishing_enter_ranch(s_ranch_tier)) {
                s_ranch_pick = false;
                fishing_exit_menu();
                fishing_cast();
            } else {
                fishing_audio_play(SFX_MISS);   /* 金币不足 */
            }
        }
        return;
    }

    /* ---- v6 设定4 鱼竿属性页：上下选属性 / OK 花金币升级 / 双击OK换竿 ----
     * 放在菜单分支之前：属性页打开时底层仍是 STATE_MENU，不拦截会被菜单吃掉。
     * 三键无左右键：换竿走双击 OK（BSP 支持 DOUBLE），长按仍是返回。 */
    if (s_rod_attr_open) {
        if (ev == BSP_BTN_DOUBLE && btn == BSP_BTN_OK) {
            s_rod_attr_rod = (s_rod_attr_rod + 1) % FISH_ROD_COUNT;
            s_ra_sel_last = -1;
            fishing_audio_play(SFX_CLICK);
            return;
        }
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)        s_rod_attr_sel = (s_rod_attr_sel + ROD_ATTR_COUNT - 1) % ROD_ATTR_COUNT;
        else if (btn == BSP_BTN_DOWN) s_rod_attr_sel = (s_rod_attr_sel + 1) % ROD_ATTR_COUNT;
        else if (btn == BSP_BTN_OK) {
            if (fishing_rod_attr_upgrade(s_rod_attr_rod, s_rod_attr_sel)) {
                nvs_save_now();               /* 升级立刻落盘 */
                fishing_audio_play(SFX_CATCH);
            } else {
                fishing_audio_play(SFX_MISS); /* 金币不足/满级 */
            }
        }
        return;
    }

    /* ---- 赛事准备页：OK 开钓（复位计分+倒计时+抛竿），其余键吞掉 ---- */
    if (s_tn_starting) {
        if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK) {
            s_tn_starting = false;
            s_tn.on = true; s_tn.remain_ms = TOURNEY_DURATION_MS;
            s_tn.score = 0; s_tn.catches = 0; s_tn.weight_g = 0; s_tn.species_bits = 0;
            s_award_shown = -1;
            fishing_exit_menu();
            fishing_cast();
            fishing_audio_play(SFX_CLICK);
        }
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

    /* ---- 收线中：按住 / 松开 ----
     * 松手判定已改由 game_task 每帧轮询 ADC（reel_poll_hold → fishing_reel_hold_sample），
     * 这里只保留两件事：让按下再快一点，以及 ADC 读不出来时的兜底。 */
    if (st.state == STATE_REELING) {
        /* 上下键 = 竿速档位：慢档好控小绿区，快档追冲刺鱼。
         * 只在单击时切，不影响 OK 的电平收线。 */
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            if (ev == BSP_BTN_CLICK) fishing_set_reel_gear(btn == BSP_BTN_DOWN ? 1 : 0);
            return;
        }
        if (btn != BSP_BTN_OK) return;
        if (ev == BSP_BTN_PRESS) {
            /* 按下立即生效（比等下一帧轮询快 <=20ms）。
             * 万一这是进收线前残留的旧事件，轮询会在两帧内用真实电压纠正回来。 */
            g_reel_seen_press = true;
            if (!g_adc_live) fishing_reel_hold_sample(true);
            return;
        }
        /* 只有 ADC 不可用、且本次收线确实见过按下时，才用事件判松手。
         * g_reel_seen_press 挡掉"从菜单/图鉴进收线时队列里残留的 CLICK"——
         * 那些事件对应的按下根本不在这次收线里。 */
        if (!g_adc_live && g_reel_seen_press &&
            (ev == BSP_BTN_CLICK || ev == BSP_BTN_DOUBLE)) {
            fishing_reel_hold_sample(false);
        }
        return;
    }

    /* ---- v5 选钓场 ---- */
    if (st.state == STATE_SPOT_SELECT) {
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)        g_spot_pick_idx = (g_spot_pick_idx - 1 + FISH_SPOT_COUNT + 1) % (FISH_SPOT_COUNT + 1);
        else if (btn == BSP_BTN_DOWN) g_spot_pick_idx = (g_spot_pick_idx + 1) % (FISH_SPOT_COUNT + 1);
        else if (btn == BSP_BTN_OK) {
            if (g_spot_pick_idx == FISH_SPOT_COUNT) {
                /* v6 设定2 海洋牧场：先弹档位选择页（300/500/800），OK 确认后扣费进场。
                 * 抽鱼在逻辑层已锁死只出深海海鱼（verify_ranch_sea.py 验证）。 */
                s_ranch_pick = true;
                fishing_audio_play(SFX_CLICK);
                return;
            } else if (fishing_spot_unlocked((spot_t)g_spot_pick_idx)) {
                /* 未解锁场只让看，不让进；提示条常驻"再钓 N 条解锁 X"，不是静默无反应 */
                fishing_select_spot(g_spot_pick_idx);
                fishing_open_subspot_select();
            }
        }
        fishing_audio_play(SFX_CLICK);
        return;
    }

    /* ---- v5 选标点 ---- */
    if (st.state == STATE_SUBSPOT) {
        if (ev != BSP_BTN_CLICK) return;
        int ids[2] = { -1, -1 }, n = 0;
        for (int i = 0; i < FISH_SUBSPOT_COUNT && n < 2; ++i) {
            const subspot_cfg_t *ss = fishing_subspot_info(i);
            if (ss && ss->spot == (unsigned char)st.spot) ids[n++] = i;
        }
        if (n <= 0) return;
        const int cur = fishing_subspot();
        int at = 0;
        for (int i = 0; i < n; ++i) if (ids[i] == cur) at = i;
        if (btn == BSP_BTN_UP)        fishing_set_subspot(ids[(at - 1 + n) % n]);
        else if (btn == BSP_BTN_DOWN) fishing_set_subspot(ids[(at + 1) % n]);
        else if (btn == BSP_BTN_OK) {
            fishing_confirm_subspot();
            g_menu_idx = 3;   /* 回主菜单「钓点」行，下次抛竿生效 */
        }
        fishing_audio_play(SFX_CLICK);
        return;
    }

    /* ---- v5 图鉴列表 ---- */
    if (st.state == STATE_CODEX_LIST) {
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)        fishing_codex_list_move(-1);
        else if (btn == BSP_BTN_DOWN) fishing_codex_list_move(1);
        else if (btn == BSP_BTN_OK)   fishing_codex_list_open_info();
        fishing_audio_play(SFX_CLICK);
        return;
    }

    /* ---- 图鉴详情（旧入口，保留兼容） ---- */
    if (st.state == STATE_CODEX || st.state == STATE_CODEX_INFO) {
        /* 「长按返回」不在这里做：BSP 的 LONG 事件要按满 1500ms，改由
         * ok_poll_long()/handle_long_press() 用按键电平判定（700ms）。 */
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)        fishing_codex_move(-1);
        else if (btn == BSP_BTN_DOWN) fishing_codex_move(1);
        else if (btn == BSP_BTN_OK)   fishing_codex_toggle_info();
        fishing_audio_play(SFX_CLICK);
        return;
    }

    /* ---- 菜单 ---- */
    if (st.state == STATE_MENU) {
        if (ev != BSP_BTN_CLICK) return;
        if (btn == BSP_BTN_UP)   { if (g_menu_edit) menu_change_value(-1); else g_menu_idx = (g_menu_idx + MENU_ROWS - 1) % MENU_ROWS; }
        else if (btn == BSP_BTN_DOWN) { if (g_menu_edit) menu_change_value(1); else g_menu_idx = (g_menu_idx + 1) % MENU_ROWS; }
        else if (btn == BSP_BTN_OK) {
            if (g_menu_idx == 0) {
                fishing_exit_menu();
                fishing_cast();
            } else if (g_menu_idx == 3) {
                /* v5：钓点行不再就地改值，进入选钓场页（再进标点页） */
                g_spot_pick_idx = (int)st.spot;
                fishing_open_spot_select();
            } else if (g_menu_idx == 4) {
                fishing_open_codex_list();
            } else if (g_menu_idx == 6) {
                /* 赛事：先弹准备页提示"赛事开始"，玩家按 OK 才复位计分并开钓。 */
                s_tn.master = false;
                set_text_cached(g_tn_title, "赛事开始");
                set_text_cached(g_tn_line1, "限时 90 秒");
                set_text_cached(g_tn_line2, "按得分晋级");
                s_tn_starting = true;
                fishing_audio_play(SFX_CLICK);
            } else if (g_menu_idx == 7) {
                /* v6 设定4 鱼竿属性：进升级页（UI 外壳，底层仍 STATE_MENU） */
                s_rod_attr_rod = st.rod;
                s_rod_attr_sel = 0; s_ra_sel_last = -1;
                s_rod_attr_open = true;
                fishing_audio_play(SFX_CLICK);
            } else if (g_menu_idx == 8) {
                /* v6 设定4 大师赛：复用赛事准备页，标记 master=冲数量+总重对比幽灵 */
                s_tn.master = true;
                set_text_cached(g_tn_title, "大师挑战赛");
                set_text_cached(g_tn_line1, "限时 90 秒");
                set_text_cached(g_tn_line2, "冲数量·比总重");
                s_tn_starting = true;
                fishing_audio_play(SFX_CLICK);
            } else if (g_menu_idx == 5) {
                /* 声音：只有开/关两态，单击直接切、立刻存 —— 不进"编辑态"，
                 * 也就没有"进编辑再按上下"这一层多余操作。切换后紧跟的那声
                 * CLICK 就是反馈：刚打开会响、刚关掉自然没声。 */
                fishing_audio_set_muted(!fishing_audio_is_muted());
                nvs_save_sound();
                g_menu_edit = 0;
            } else {
                g_menu_edit = !g_menu_edit;
            }
        }
        fishing_audio_play(SFX_CLICK);
        return;
    }

    /* ---- 场景：OK 抛竿 / 提竿（长按开菜单走 handle_long_press） ---- */
    if (ev == BSP_BTN_PRESS && btn == BSP_BTN_OK) {
        if (st.state == STATE_IDLE) { fishing_cast(); fishing_audio_play(SFX_CLICK); }
        else if (st.state == STATE_BITE) {
            fishing_strike();
            fishing_audio_play(SFX_CLICK);
        }
    }
}

/* ===================== 长按 OK：电平驱动（收线之外的所有页面） =====================
 *
 * 为什么另起一套而不是继续等 BSP 的 BSP_BTN_LONG 事件：
 *   按下 OK 的那一瞬间 BSP_BTN_PRESS 先到，IDLE 下 fishing_cast() 已经把状态推成
 *   CASTING；1.5 秒后 LONG_PRESS_START 才来，调用点的 st.state == STATE_IDLE
 *   守卫必然为假 → 长按只会抛竿，菜单永远打不开（社区审核据此打回）。
 *   就算把守卫放开，1.5 秒的等待也远不如自己定阈值跟手。
 *
 * 现在每帧读一次 OK 电平喂给 fishing_hold_sample()（阈值 700ms），到点后按页面分发。
 * 读数和收线共用同一次 bsp_button_read_mv()，不存在第二套按键窗口。
 * BSP 那一侧的 BSP_BTN_LONG 仍然会发，但应用层已经一律忽略（各分支只认
 * CLICK / PRESS），所以不会出现"菜单刚开出来又被 1.5 秒的长按关掉"。 */
static void handle_long_press(void) {
    /* 牧场结算页长按 = 关闭回场景 */
    if (s_ranch_show) {
        s_ranch_show = false;
        fishing_audio_play(SFX_CLICK);
        return;
    }
    /* 牧场档位页长按 = 取消回钓场选择（底层还在菜单，不要 exit_menu） */
    if (s_ranch_pick) {
        s_ranch_pick = false;
        fishing_audio_play(SFX_CLICK);
        return;
    }
    /* v6 设定4 鱼竿属性页长按 = 关闭回菜单（底层还在 STATE_MENU，不要 exit_menu） */
    if (s_rod_attr_open) {
        s_rod_attr_open = false;
        fishing_audio_play(SFX_CLICK);
        return;
    }
    /* 赛事准备页长按 = 取消赛事回菜单（底层还在 STATE_MENU，不要 exit_menu） */
    if (s_tn_starting) {
        s_tn_starting = false;
        fishing_audio_play(SFX_CLICK);
        return;
    }
    fishing_status_t st;
    fishing_get_status(&st);
    switch (st.state) {
        /* 钓场三态都开菜单：长按是"从按下开始算"的，按下那一刻顺手抛的竿
         * 到判定时已经跑进 CASTING/WAITING 了，不放行这三态就等于又打不开。 */
        case STATE_IDLE:
        case STATE_CASTING:
        case STATE_WAITING:
        case STATE_BITE:
            fishing_enter_menu();
            g_menu_edit = 0;          /* 避免把上次的编辑态带进新开的菜单 */
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_MENU:
            fishing_exit_menu();
            g_menu_edit = 0;
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_CODEX:
            fishing_codex_close();
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_CODEX_INFO:
            fishing_codex_back_to_list();   /* 详情 -> 列表，再长按才回菜单 */
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_CODEX_LIST:
            fishing_codex_close();
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_SPOT_SELECT:
            fishing_cancel_spot_select();
            fishing_audio_play(SFX_CLICK);
            break;
        case STATE_SUBSPOT:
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
            break;                     /* 收线 / 结算：长按另有含义或不参与 */
    }
}

/* 非收线页面的每帧长按采样。读失败时【不喂】：把"读不出来"当成"松手"会把
 * 已经按住的时间清零，手指明明按着却永远到不了 700ms。 */
static void ok_poll_long(int now) {
    const int s = ok_key_state();
    if (s < 0) return;
    if (fishing_hold_sample(s == 1, now)) handle_long_press();
}

/* ===================== v6 设定3：随机事件三段式（UI 驱动） =====================
 * 触发：每 60s 一个检查点，45% 概率从 4 种事件里选一个。
 * 三段：预警 5s（横幅闪"即将出现"）→ 持续 120s（事件真生效，横幅显示倒计时）→ 结束提示 2s。
 * 权重/倍率由逻辑层 fishing_fx_start 负责；这里只管触发时机和横幅显示，不碰四拍。 */
static void fx_tick(int now, bool in_play) {
    /* 结束提示倒计时 */
    if (s_fx_phase == 3) {
        s_fx_done_left_ms -= (in_play ? LOOP_REELING_MS : LOOP_IDLE_MS);
        if (s_fx_done_left_ms <= 0) { s_fx_phase = 0; s_fx_done_left_ms = 0; }
        return;
    }
    /* 预警倒计时：预警结束进入持续（事件已在 fx_start 时生效） */
    if (s_fx_phase == 1) {
        s_fx_warn_left_ms -= (in_play ? LOOP_REELING_MS : LOOP_IDLE_MS);
        if (s_fx_warn_left_ms <= 0) s_fx_phase = 2;
        return;
    }
    /* 持续中：逻辑层到点会把 fx 清成 FX_NONE，检测到后转结束提示 */
    if (s_fx_phase == 2) {
        if (fishing_fx_current() == FX_NONE) { s_fx_phase = 3; s_fx_done_left_ms = FX_DONE_MS; }
        return;
    }
    /* 空闲：到检查点且正在钓鱼且无事件时，按概率触发 */
    if (!in_play) { s_fx_check_ms = now; return; }   /* 非钓鱼态重置检查点，避免菜单里攒触发 */
    if (fishing_fx_current() != FX_NONE) return;
    if (now < s_fx_check_ms) return;
    s_fx_check_ms = now + FX_CHECK_INTERVAL_MS;
    if ((int)(esp_random() % 100) >= FX_TRIGGER_PCT) return;
    fx_event_t pick = (fx_event_t)(1 + esp_random() % 4);   /* 1..4 */
    fishing_fx_start(pick, now, FX_DURATION_MS);
    s_fx_phase = 1;
    s_fx_warn_left_ms = FX_WARN_MS;
}

/* 横幅刷新：只在场景/收线/结算页显示，菜单/赛事/证书页隐藏。
 * 文案用 set_text_cached，只在变化时写 LVGL。 */
static void fx_refresh_banner(const fishing_status_t *st) {
    bool gameplay = (st->state == STATE_IDLE || st->state == STATE_CASTING ||
                     st->state == STATE_WAITING || st->state == STATE_BITE ||
                     st->state == STATE_REELING || st->state == STATE_CATCH ||
                     st->state == STATE_ESCAPE);
    if (!gameplay || s_fx_phase == 0 || s_tn.on || s_tn_starting || st->ranch_on) {
        if (!lv_obj_has_flag(g_fx_banner, LV_OBJ_FLAG_HIDDEN))
            lv_obj_add_flag(g_fx_banner, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (lv_obj_has_flag(g_fx_banner, LV_OBJ_FLAG_HIDDEN))
        lv_obj_clear_flag(g_fx_banner, LV_OBJ_FLAG_HIDDEN);
    char buf[64];
    fx_event_t fx = (fx_event_t)st->fx;
    if (s_fx_phase == 1)
        snprintf(buf, sizeof(buf), "%s 即将出现", FX_NAME[fx]);
    else if (s_fx_phase == 3)
        snprintf(buf, sizeof(buf), "%s 结束", FX_NAME[fx]);
    else {
        int left = st->fx_left_ms;
        if (left < 0) left = 0;              /* 事件已到点但转场未发生时不出现负秒 */
        int sec = (left + 999) / 1000;
        snprintf(buf, sizeof(buf), "%s %02d:%02d", FX_NAME[fx], sec / 60, sec % 60);
    }
    set_text_cached(g_fx_banner_txt, buf);
}

/* ===================== 主任务 ===================== */

/* 主循环节奏。收线是这个应用里唯一对"手到屏幕上"敏感的界面：
 * 按键电平靠主循环采样，循环慢一倍、感知延迟就慢一倍，
 * 所以收线期间把周期压到 10ms（100Hz），其他状态没必要快、保持 20ms 省电。
 * 画面单独节流到 20ms：物理可以跑 100Hz，但 240x320 局部重绘翻倍后仍会
 * 拖长循环周期，反过来把采样频率吃回去 —— 手感和流畅度要分开调。 */
#define UI_REFRESH_MS    20

static void game_task(void *arg) {
    (void)arg;
    int last_ui_ms = 0;
    int last_state = -1;
    /* [DIAG] 定位事件横幅卡死/WDT：每 5 秒打印一次主循环心跳与关键状态。
     * 定位完成后删除，正式发布不带诊断输出。 */
    int diag_last_ms = 0;
    unsigned long diag_loops = 0;
    s_fx_check_ms = (int)now_ms() + FX_CHECK_INTERVAL_MS;  /* 首个检查点延后，避免开机立刻触发 */
    for (;;) {
        diag_loops++;
        btn_ev_t e;
        while (xQueueReceive(s_btn_q, &e, 0) == pdTRUE) handle_btn(e.btn, e.ev);

        /* 时间戳先取：输入采样和后面的 tick 必须用同一个 now，
         * 否则长按阈值会被两次采样之间的耗时额外拉长。 */
        int now = (int)now_ms();

        /* 输入采样：每帧读一次 OK 电平 —— 收线的"按住/松开"和所有页面的
         * "长按"共用这次读数（两者互斥，收线期间长按一律不参与）。
         * 顺序必须在 fishing_tick() 之前：反了这一帧用的就是上一帧的按键状态。 */
        fishing_status_t cur;
        fishing_get_status(&cur);
        const bool reeling = (cur.state == STATE_REELING);
        if (reeling) {
            reel_poll_hold();
            /* 收线时按住 OK 是玩法本身，别把"拉鱼那两秒"攒成一次长按。 */
            fishing_hold_reset();
        } else {
            g_adc_live        = false;
            g_adc_fail        = 0;
            g_reel_seen_press = false;
            ok_poll_long(now);
        }

        fishing_event_t evt = fishing_tick(now);

        /* 牧场退场结算：逻辑层 seq 变了就弹结算页（只在场景/结算场景弹，
         * 赛事/菜单/属性页里不打断）。文案在这里填一次，避免每帧重绘。 */
        {
            int rk = 0, ra = 0, rs = 0;
            fishing_ranch_result(&rk, &ra, &rs);
            if (rs != s_ranch_seen_seq) {
                s_ranch_seen_seq = rs;
                fishing_status_t fs;
                fishing_get_status(&fs);
                const bool quiet = s_rod_attr_open || s_ranch_pick || s_tn_starting || s_tn.on ||
                                   fs.state == STATE_MENU || fs.state == STATE_CODEX ||
                                   fs.state == STATE_CODEX_INFO || fs.state == STATE_CODEX_LIST ||
                                   fs.state == STATE_SPOT_SELECT || fs.state == STATE_SUBSPOT;
                if (!quiet && rs > 0) {
                    char buf[40];
                    const char *title = (rk == 2) ? "暴涨!10000%" : (rk == 1) ? "盈利 50%" : "回本";
                    set_text_cached(g_tn_title, title);
                    snprintf(buf, sizeof(buf), "返还 %d 金币", ra);
                    set_text_cached(g_tn_line1, buf);
                    set_text_cached(g_tn_line2, "OK 继续");
                    s_ranch_show = true;
                    fishing_audio_play(rk == 0 ? SFX_CLICK : SFX_CATCH);
                }
            }
        }

        if (evt == EVT_BITE_START)        fishing_audio_play(SFX_BITE);
        else if (evt == EVT_BITE_TIMEOUT) fishing_audio_play(SFX_MISS);
        else if (evt == EVT_CATCH) {
            fishing_audio_play(SFX_CATCH); nvs_save_now();
            if (s_tn.on) {  /* 赛事累计：用逻辑层已算好的 res->score，不改任何计分公式 */
                const catch_result_t *r = fishing_last_catch();
                if (r && r->species >= 0) {
                    s_tn.score += r->score;
                    s_tn.catches++;
                    s_tn.weight_g += r->wgt_g;   /* v6 大师赛：累计总重（克） */
                    if (r->species < 32) s_tn.species_bits |= (1u << r->species);
                }
            }
        }
        else if (evt == EVT_ESCAPE)       fishing_audio_play(SFX_MISS);

        /* 赛事倒计时：只在真正钓鱼场景里走，证书页/菜单暂停。 */
        if (s_tn.on && s_tn.remain_ms > 0) {
            s_tn.remain_ms -= (reeling ? LOOP_REELING_MS : LOOP_IDLE_MS);
            if (s_tn.remain_ms <= 0) { s_tn.remain_ms = 0; s_tn.end_ms = now; }
        }

        /* v6 设定3：随机事件检查点 + 三段式推进（不碰四拍，只改权重/倍率） */
        {
            bool in_play = !s_rod_attr_open && !s_tn_starting && !s_tn.on &&
                           !s_ranch_pick && !s_ranch_show &&
                           cur.state != STATE_MENU && cur.state != STATE_CODEX &&
                           cur.state != STATE_CODEX_INFO && cur.state != STATE_CODEX_LIST &&
                           cur.state != STATE_SPOT_SELECT && cur.state != STATE_SUBSPOT;
            fx_tick(now, in_play);
        }

        /* 电量节流 */
        if (now - g_last_batt_ms > 500) { g_batt_soc = bsp_battery_soc(); g_last_batt_ms = now; }
        /* 每 30 秒兜底存一次（钓到鱼时也会存），避免频繁擦写 flash */
        if (now - g_last_save_ms > 30000) { nvs_save_now(); g_last_save_ms = now; }

        /* 状态切换立刻出画面（否则切页要看 20ms 的节流脸色）；同一画面内才节流。 */
        if (cur.state != last_state || now - last_ui_ms >= UI_REFRESH_MS) {
            last_ui_ms = now;
            last_state = cur.state;
            if (bsp_lvgl_lock(100)) {
                refresh_ui();
                fx_refresh_banner(&cur);   /* v6 设定3：事件横幅（独立于页面 early-return） */
                bsp_lvgl_unlock();
            }
        }

        /* [DIAG] 每 5 秒心跳：loops 还在涨=主循环活着；停涨=卡死。
         * fx_ph: 0空闲 1预警 2持续 3结束；fx_left: 逻辑层事件剩余ms。 */
        if (now - diag_last_ms >= 5000) {
            diag_last_ms = now;
            printf("[DIAG] t=%d loops=%lu\n", now, diag_loops);
            printf("[DIAG] st=%d fxph=%d fx=%d\n", (int)cur.state, s_fx_phase, (int)cur.fx);
            printf("[DIAG] left=%d heap=%d reel=%d\n",
                   cur.fx_left_ms, (int)esp_get_free_heap_size(), (int)reeling);
        }

        vTaskDelay(pdMS_TO_TICKS(reeling ? LOOP_REELING_MS : LOOP_IDLE_MS));
    }
}

void fishing_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    if (!s_btn_q) return;
    const btn_ev_t e = { btn, ev };
    xQueueSend(s_btn_q, &e, 0);
}

/* ===================== 入口 ===================== */
void fishing_app_start(void) {
    s_btn_q = xQueueCreate(16, sizeof(btn_ev_t));

    fishing_init(now_ms());
    nvs_load_tourney();
    nvs_load_save();                 /* 内含版本校验/迁移，失败就当新号 */
    fishing_audio_init();
    nvs_load_sound();                /* 声音开关（独立 NVS key，默认开） */

    if (bsp_lvgl_lock(1000)) {
        build_ui();
        refresh_ui();
        bsp_lvgl_unlock();
    }
    xTaskCreate(game_task, "fishing", 6144, NULL, 5, NULL);
}
