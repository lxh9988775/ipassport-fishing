/*
 * fishing_logic.c - 钓鱼 v2 逻辑层实现
 *
 * 全部用整数 / 定点表达，无浮点、无动态分配（ESP32-C3 无 PSRAM、无 FPU）。
 * 收线小游戏统一使用 0..1000 的定点坐标系，UI 层按比例换算成像素。
 *
 * 本文件与 tools/verify_logic.py 是一一对应的参考实现，改这里请同步改那边。
 */

#include "fishing_logic.h"
#include <string.h>

/* ===================== 收线小游戏平衡参数（定点 0..1000） ===================== */
#define REEL_TRACK        1000   /* 轨道总长 */
#define REEL_PROGRESS_MAX 1000
#define REEL_PROGRESS_0   420    /* 起始进度：社区反馈太快后上调（原 340），多留容错 */
#define REEL_GAIN         260    /* 鱼在区内时每秒涨的进度：原 220 与青鱼掉速 219 几乎相等，
                                 * 罩住鱼也不涨、真机看就是「绿条不动/一路掉」。上调让罩住即涨。 */
#define REEL_DECAY_BASE   100    /* 区外时每秒掉的基础进度（原 120） */
#define REEL_DECAY_POWER  130    /* 掉速 = BASE + power * POWER / 100（原 140：青鱼 power85 掉 219≈涨速，脱靶就归零） */
#define REEL_THINK_MIN    620    /* 换目标的最短间隔 ms：原来 380ms 一换，小鱼看着像原地乱窜+残影 */
#define REEL_THINK_VAR    560
#define REEL_TIMEOUT_MS   20000  /* 拉锯上限，避免无限僵持 */
#define REEL_PERFECT_MULT 150    /* 完美钓获 1.5x */

/* 松手去抖：主循环喂一帧电平，连续这么多帧都读到"松开"才认定松手（1 帧 = 10ms）。
 * 按下不走去抖（0 帧生效）——手感最敏感的是抬手那一下，不能延迟。
 *
 * 只用 1 帧就够：OK 窗口是 447..1900mV，松开态约 3300mV，中间隔着 1400mV，
 * 而 bsp_button_read_mv() 单次采样噪声只有几十 mV，跨不过窗口边界。
 * 原来 2 帧 × 20ms 主循环 = 40ms 松手延迟，是"抬手发钝"的主观来源之一。 */
#define REEL_RELEASE_FRAMES 1

/*
 * 难度模型的三个关键设计（数值由 tools/tune_balance.py 扫参得出，改之前先跑一遍）：
 *
 * 1) 每条鱼派生一个「挣扎强度」diff_rating(0..100)，游速 = SPD_BASE + rating*PER_DIFF。
 *    上限刻意压在鱼竿最大speed附近 —— 保证再猛的鱼也"追得上"，
 *    难度来自容错余量而不是"追不上"，这样难度曲线天然平滑，不会出现
 *    「常见鱼随便钓 / 传说鱼完全不可能」的断崖。
 * 2) 捕捉区带惯性（加速度有限），会过冲 —— 必须预判，这是操作手感的来源，
 *    也是"手快/手慢"能拉开差距的原因。
 * 3) 鱼到达目标点会歇一小会儿，稀有度越高越不肯歇 —— 给玩家的喘息节奏。
 */
/* 鱼速：基准整体下调，难度靠「节奏变化」而不是一路狂奔。
 * 白条这类小鱼 rating≈23 → 基准 196/s，巡游 147/s；以前是 286/s 全程高速，
 * 在 20ms 一帧的小屏上每帧跳 5~6px，看起来就是拖影/残影。 */
#define REEL_FISH_SPD_BASE      180
#define REEL_FISH_SPD_PER_DIFF  2
#define REEL_DIFF_BASE          20
#define REEL_DIFF_PER_RARITY    20
#define REEL_DIFF_DART          25      /* /100 * dart */
#define REEL_BAR_ACCEL          14000   /* 快档加速度：反向刹车更快，快竿少过冲；慢档乘 SLOW_ACCEL */

/* 四拍节奏：巡游 → 预警 → 冲刺 → 歇息。
 * 预警期鱼停住并变色，玩家有时间把竿挪过去；冲刺才是快的一段，且时长有限。
 * 这样"变速"是能读懂、能预判的节奏，不是把速度旋钮拧到底。 */
#define REEL_PHASE_CRUISE       75      /* 巡游速度 % */
#define REEL_PHASE_BURST        200     /* 冲刺速度 %：只有冲刺这一段快，且有预警 */
/* 冲刺绝对速度上限：物理上必须低于最快竿速，否则玩家追不上、进度必掉光。
 * 鳡鱼 rating 顶格 100 → 基准 380/s，×200% = 760/s，超过手竿快档 680/s，
 * 冲刺那 0.6s 鱼跑得比竿快，是"基本钓不上"的根因。压到 620/s 留反应余量。
 * 小鱼（rating≈23）冲刺仅 450/s，不触顶，完全不受影响。 */
#define REEL_BURST_SPD_CAP      620
#define REEL_WARN_MS            320     /* 预警时长（冲刺前先亮色） */
/* 变速冲刺次数配额（按稀有度分档，用户要求）：
 * 普通鱼 1-2 次 / 中高难度 2-3 次 / 超级稀有 3-5 次。
 * 原来是按概率随机触发，次数不可控；改成每局开场按稀有度定次数，
 * 冲刺一次消耗一次配额，用完转入平稳巡游。次数确定、越稀有变速越多。 */
#define REEL_BURST_N_COMMON_MIN 1
#define REEL_BURST_N_COMMON_VAR 2       /* 1..2 */
#define REEL_BURST_N_MID_MIN    2
#define REEL_BURST_N_MID_VAR    2       /* 2..3 */
#define REEL_BURST_N_LEGEND_MIN 3
#define REEL_BURST_N_LEGEND_VAR 3       /* 3..5 */
#define REEL_BURST_TRIGGER_PCT  100     /* 还有配额时，每个巡游拍都触发一次变速(用完为止) */
#define REEL_BURST_MS_BASE      240     /* 冲刺时长 ms + rarity*130 */
#define REEL_BURST_MS_STEP      130
#define REST_CHANCE_BASE        55      /* 歇息概率 % - rarity*11 */
#define REST_CHANCE_STEP        11
#define REST_MS_BASE            150

/* 玩家竿速双档：慢档牺牲追击速度，换「稳线」进度加成；快档负责追冲刺。
 * 慢档加速度保持 7000（=14000*50%），控鱼手感不变；快档从 10000 提到 14000，
 * 反向刹车更快，按下去不再一味过冲 —— 真机反馈"快竿都不好钓"就是这个过冲。 */
#define REEL_GEAR_SLOW_PCT      60
#define REEL_GEAR_SLOW_ACCEL    50
#define REEL_GEAR_SLOW_GAIN     130     /* 慢档罩住鱼时进度 +30%：慢竿的明确收益 */

#define CATCH_SHOW_MS     2200   /* 结算展示时长 */
#define CAST_ANIM_MS      600    /* 抛竿动画时长 */

/* ===================== 数据表 ===================== */

/* 24 种鱼：体长/体重取常见真实区间，用于图鉴展示与计分。
 * desc = 客观说明（长什么样、多大）；lore = 性格钩子（这鱼什么脾气、有什么故事）。
 * lore 纯文案，不参与计分、概率或解锁判定。 */
static const fish_species_t SPECIES[FISH_SPECIES_COUNT] = {
    /* --- 静水塘 SPOT_POND --- */
    {"白条",   "银白细长、成群游动的小鱼，出水最勤", "成群游弋，抢食最快也最易惊散",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_COMMON, 1, 100, 200,    20,   80,  10, 30, 15, FISH_PERF_MORNING, FISH_WPREF_CLEAR},
    {"鲫鱼",   "圆扁身带银灰光泽，池塘里最好客的鱼", "底栖稳重，蚯蚓一落便慢慢靠近",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_COMMON, 3, 120, 250,   100,  500,  15, 35, 20, FISH_PERF_MORNING, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"罗非鱼", "体侧有暗色竖纹，适应力强、全年可钓", "外来住户，皮实耐折腾，水温一低就不开口",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_COMMON, 3, 150, 300,   200,  800,  18, 40, 25, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"鲢鱼",   "头大身白，爱在水面滤食，拉力绵长", "上层滤食，浮漂轻飘难辨，遛鱼要慢",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_UNCOMMON, 2, 300, 600,  1000, 3000,  25, 55, 45, FISH_PERF_NOON, FISH_WPREF_CLEAR},
    {"鳊鱼",   "侧扁如刀、银光闪亮，翻身时有爆发力", "侧身如刀，翻身那一下力气最狠",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_UNCOMMON, 2, 250, 400,   500, 1500,  28, 60, 40, FISH_PERF_MORNING | FISH_PERF_DUSK, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"草鱼",   "青灰修长、力气极大，吃素却长得很壮", "吃草的倔脾气，撞线像挂住了一样",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_UNCOMMON, 2, 400, 800,  2000, 6000,  35, 65, 60, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"鲤鱼",   "金红鳞厚带短须，聪明谨慎的池中之王", "池中老手，见钩先绕三圈再决定",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_RARE, 3, 350, 700,  1000, 5000,  45, 70, 70, FISH_PERF_MORNING | FISH_PERF_DUSK, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"青鱼",   "近黑的青灰巨物，专吃螺蚌，耐力惊人", "深水巨物，专吃螺蚌，能跟人耗很久",
     SPOT_POND, (1u << SPOT_POND),
     RARITY_RARE, 3, 500,1000,  3000,10000,  55, 60, 85, FISH_PERF_DUSK | FISH_PERF_NIGHT, FISH_WPREF_CLOUDY},

    /* --- 急流河 SPOT_RIVER --- */
    {"马口鱼", "体侧一道红纹，抢食凶猛的小型猎手", "红纹一道，抢食凶猛，追饵比人还快",
     SPOT_RIVER, (1u << SPOT_RIVER),
     RARITY_COMMON, 5, 100, 180,    30,  100,  16, 55, 25, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR},
    {"黄颡鱼", "黄褐带斑、四根胡须，扎一手是它的本事", "河底伏着不动，扎手比想象中快得多",
     SPOT_RIVER, ((1u << SPOT_RIVER) | (1u << SPOT_PIER)),
     RARITY_COMMON, 1, 120, 200,    50,  150,  20, 40, 30, FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},
    {"翘嘴鱼", "嘴部上翘、红唇醒目，追击小鱼极快", "红唇上翘，追着小鱼一路猛冲",
     SPOT_RIVER, ((1u << SPOT_RIVER) | (1u << SPOT_PIER)),
     RARITY_UNCOMMON, 4, 300, 600,   500, 2500,  38, 75, 55, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"鲈鱼",   "青绿身带竖斑，爆发力强、横冲直撞", "横冲直撞的狠角色，钩住就别想松口",
     SPOT_RIVER, ((1u << SPOT_RIVER) | (1u << SPOT_ESTUARY)),
     RARITY_UNCOMMON, 4, 250, 500,   400, 2000,  42, 70, 60, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"鳜鱼",   "褐绿斑纹善于伪装，伏击型底栖猛鱼", "石缝里的伏击手，等你一天只为一口",
     SPOT_RIVER, ((1u << SPOT_RIVER) | (1u << SPOT_PIER)),
     RARITY_RARE, 4, 250, 450,   500, 2000,  52, 65, 65, FISH_PERF_DUSK, FISH_WPREF_RAIN},
    {"鲶鱼",   "扁头阔口无鳞，夜里最活跃的大力士", "夜里的粗口大力士，线要留得够长",
     SPOT_RIVER, ((1u << SPOT_RIVER) | (1u << SPOT_PIER)),
     RARITY_RARE, 1, 350, 700,  1000, 4000,  50, 45, 80, FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},
    {"军鱼",   "鳞片粗硬泛光，急流里的银色坦克", "急流里的银色坦克，挣起来最不肯停",
     SPOT_RIVER, (1u << SPOT_RIVER),
     RARITY_RARE, 6, 300, 600,  1000, 3000,  58, 60, 75, FISH_PERF_NOON | FISH_PERF_DUSK, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"鳡鱼",   "尖头流线、水中猛兽，出手即绝杀", "水中猛兽，撞上就是一场硬仗",
     SPOT_RIVER, (1u << SPOT_RIVER),
     RARITY_LEGEND, 4, 600,1200, 5000,20000,  80, 85, 95, FISH_PERF_DUSK | FISH_PERF_NIGHT, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},

    /* --- 深海 SPOT_SEA --- */
    {"小黄鱼", "通体金黄、肉质细嫩，近海最常见", "一身金光，肉嫩得不像海里长大的",
     SPOT_SEA, ((1u << SPOT_SEA)   | (1u << SPOT_ESTUARY)),
     RARITY_COMMON, 1, 150, 250,   100,  300,  24, 35, 30, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"带鱼",   "银亮如带、无尾鳍，游起来像把长刀", "像一把游动的长刀，切开水面的银光",
     SPOT_SEA, ((1u << SPOT_SEA)   | (1u << SPOT_ESTUARY)),
     RARITY_COMMON, 6, 500,1000,   300, 1000,  30, 50, 45, FISH_PERF_NIGHT, FISH_WPREF_CLOUDY},
    {"鲅鱼",   "流线蓝背、性情凶猛，海上的追击者", "海上的追击者，一旦咬住绝不松口",
     SPOT_SEA, (1u << SPOT_SEA),
     RARITY_UNCOMMON, 4, 400, 800,   800, 3000,  45, 75, 65, FISH_PERF_MORNING | FISH_PERF_DUSK, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"比目鱼", "双眼同侧、贴沙而卧，擅长伪装伏击", "贴沙装成石头，等你路过那一秒",
     SPOT_SEA, ((1u << SPOT_SEA)   | (1u << SPOT_ESTUARY)),
     RARITY_UNCOMMON, 1, 250, 500,   500, 2000,  40, 30, 50, FISH_PERF_DUSK | FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},
    {"石斑鱼", "厚颌带斑、守礁而生，力量与狡猾并存", "守礁的厚颌老手，力量和狡猾一起来的",
     SPOT_SEA, ((1u << SPOT_SEA)   | (1u << SPOT_ESTUARY)),
     RARITY_RARE, 4, 300, 600,  1000, 4000,  62, 70, 80, FISH_PERF_DUSK | FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},
    {"金枪鱼", "蓝背银腹、终日不停洄游的大洋猎手", "不停洄游的洋流猎手，能追你半程",
     SPOT_SEA, (1u << SPOT_SEA),
     RARITY_LEGEND, 4, 800,2000,10000,60000, 100, 80, 100, FISH_PERF_MORNING | FISH_PERF_DUSK, FISH_WPREF_CLEAR},
    {"旗鱼",   "长吻如枪、背帆高耸，公认最快的鱼", "传说中的深海霸主，八万克巨物，唯海竿远投可遇",
     SPOT_SEA, (1u << SPOT_SEA),
    RARITY_LEGEND, 4, 1000,2500,20000,80000, 120, 95, 100, FISH_PERF_MORNING | FISH_PERF_DUSK, FISH_WPREF_CLEAR},
    {"小鲨鱼", "尖吻灰背、背鳍醒目，海里的顶级掠食者", "尖吻灰背，海里最不能惹的那一类",
     SPOT_SEA, (1u << SPOT_SEA),
     RARITY_LEGEND, 4, 600,1500,  5000,30000, 130, 90, 100, FISH_PERF_DUSK | FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},

    /* --- 入海口 SPOT_ESTUARY（v5 新增 3 种，ID 24/25/26 追加在尾部不插队） --- */
    {"鲻鱼",   "银灰身带纵纹，退潮时在泥滩翻食的常客", "泥里翻食的常客，退潮那阵最活跃",
     SPOT_ESTUARY, (1u << SPOT_ESTUARY),
     RARITY_COMMON, 3, 250, 500,   400, 1800,  32, 45, 40, FISH_PERF_MORNING | FISH_PERF_NOON, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"黑鲷",   "青黑身带亮斑，谨慎多疑的近海鱼", "河口的老滑头，饵不对口它只看不咬",
     SPOT_ESTUARY, (1u << SPOT_ESTUARY),
     RARITY_UNCOMMON, 6, 280, 550,   600, 2500,  46, 65, 60, FISH_PERF_DUSK, FISH_WPREF_CLEAR | FISH_WPREF_CLOUDY},
    {"海鳗",   "细长如蛇、牙利力沉，藏在潮沟深处的暗影", "潮沟里的暗影，咬住就往石缝里钻",
     SPOT_ESTUARY, (1u << SPOT_ESTUARY),
     RARITY_RARE, 1, 500,1000,  1000, 5000,  58, 50, 85, FISH_PERF_NIGHT, FISH_WPREF_CLOUDY | FISH_WPREF_RAIN},
};

/*
 * 三根竿必须有真实取舍，而不是"越贵越强"：
 *   手竿   —— 均衡，新手起步
 *   路亚竿 —— 捕捉区最小、最难，但起落最快、得分系数最高（高手赚钱用）
 *   海竿   —— 捕捉区最大、最稳（钓传说首选），但竿沉起落慢，得分系数一般
 * 数值由 tools/tune_balance.py 按「不同反应延迟 × 不同稀有度」胜率矩阵标定。
 */
/* bar_h 是捕捉区高度（轨道 0..1000 的占比）。
 * 比首版整体放大一档（+20）：区太薄时"看得见鱼却罩不住"，玩家会把
 * "手不够快"误读成"这游戏钓不上来"。放大后仍保留三根竿的取舍关系。 */
static const rod_cfg_t RODS[FISH_ROD_COUNT] = {
    /* 手竿绿区 200→190：真机反馈过轻松(常见鱼100%/传说迟钝84%)，回调一档。
     * 190 是守住「迟钝玩家传说≥60%」门禁的最小值(185 会掉到57%)。
     * 保持 巨物>海>手>路亚 的取舍，路亚区最小（追分靠精度）。 */
    {"手竿",   "轻便均衡，新手最好上手",    190, 680, 600, 100},
    {"路亚竿", "区小难控，但起落最快分最高", 165, 840, 740, 150},
    {"海竿",   "区大容错高，竿沉但最稳",    235, 480, 420, 115},
    /* 巨物竿：绿区 250（最大）+ 竿速 780/720（够追冲刺封顶 620）。
     * 专治鳡鱼这类冲刺猛的传说鱼；代价是得分系数 120 最低——追分高手仍用路亚竿。 */
    {"巨物竿", "绿区最大，专治冲刺猛的大鱼", 250, 780, 720, 120},
};

/* bite_window_ms 是提竿窗口。深海原为 800ms，反应慢一点就错过，
 * 对着小屏单手玩太苛刻，统一放宽一档（最短仍有 1.0s）。 */
static const spot_cfg_t SPOTS[FISH_SPOT_COUNT] = {
    {"静水塘",   1200, 3500, 1300, 100,   0},
    {"急流河",   1800, 5000, 1150, 150,   8},
    {"深海",     2500, 7000, 1000, 220,  20},
    {"入海口",   2100, 6200, 1100, 190,  36},
    {"夜钓栈桥", 2300, 6800, 1050, 205,  56},
};

static const char *const RARITY_NAMES[FISH_RARITY_COUNT] = {
    "常见", "少见", "稀有", "传说"
};

/* 各钓点的稀有度权重（越大越容易出） */
static const uint16_t SPOT_RARITY_W[FISH_SPOT_COUNT][FISH_RARITY_COUNT] = {
    /* POND    */ {60, 28, 10,  2},
    /* RIVER   */ {45, 32, 18,  5},
    /* SEA     */ {35, 30, 25, 10},
    /* ESTUARY */ {42, 32, 20,  6},
    /* PIER    */ {40, 30, 22,  8},
};

/* 十处标点（v5 C+2）：每场 2 处，按场次连续编号。
 * gold_a 是鱼 ID 位掩码，命中主出鱼 ×3；其余鱼权重不变 —— 只提概率，不锁死。
 * hook 纯展示，不参与计算。 */
static const subspot_cfg_t SUBSPOTS[FISH_SUBSPOT_COUNT] = {
    {"芦苇荡", SPOT_POND,    (1u << 0) | (1u << 1),             "草窝里翻花，小白条扎堆"},
    {"深水湾", SPOT_POND,    (1u << 7) | (1u << 6),             "水色发暗，底下压着大物"},
    {"浅滩",   SPOT_RIVER,   (1u << 12) | (1u << 10),           "石缝有伏击，亮片慢一点"},
    {"回水沱", SPOT_RIVER,   (1u << 13) | (1u << 9),            "水流一缓，夜里的东西就来了"},
    {"礁石区", SPOT_SEA,     (1u << 20) | (1u << 23),           "贴礁下钩，守的是老手"},
    {"远洋",   SPOT_SEA,     (1u << 21) | (1u << 22),           "线放长，洋流那头有大家伙"},
    {"泥滩",   SPOT_ESTUARY, (1u << 11) | (1u << 24),           "退潮时鲻鱼翻泥"},
    {"潮汐道", SPOT_ESTUARY, (1u << 25) | (1u << 26),           "涨潮黑鲷巡游"},
    {"灯影",   SPOT_PIER,    (1u << 13) | (1u << 9),            "灯下有影子，别急着提竿"},
    {"桥墩",   SPOT_PIER,    (1u << 12) | (1u << 20),           "墩底暗流，鱼贴着墙走"},
};

#define PREFERRED_BAIT_MULT 3   /* 用到偏好饵料时的权重倍数 */

/* ===================== 确定性 RNG（xorshift32） ===================== */
static uint32_t g_rng_state = 0x9E3779B9u;

static uint32_t rng_next(void) {
    uint32_t x = g_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng_state = x;
    return x;
}

static int rng_range(int n) {
    if (n <= 0) return 0;
    return (int)(rng_next() % (uint32_t)n);
}

/* ===================== 内部状态 ===================== */
static game_state_t g_state = STATE_IDLE;
static int          g_score = 0;
static int          g_high_score = 0;
static bait_t       g_bait = BAIT_WORM;
static rod_t        g_rod  = ROD_HAND;
static spot_t       g_spot = SPOT_POND;
/* v5 标点：-1 = 未选，抽鱼时不叠加标点乘子（完全等价于 v4 行为）。
 * 这样所有未调用新 API 的老测试与老存档都能照常跑。 */
static int          g_subspot = -1;

static int  g_state_enter_ms = 0;
static int  g_last_tick_ms   = 0;
static int  g_wait_target_ms = 0;
static int  g_bite_window_ms = 0;

/* 收线小游戏内部量 */
static int  g_fish_pos   = 500;
static int  g_fish_target= 500;
static int  g_fish_dir   = 1;
static int  g_bar_pos    = 330;
static int  g_bar_vel    = 0;    /* 捕捉区当前速度（带惯性） */
static int  g_bar_h      = 340;
static int  g_progress   = REEL_PROGRESS_0;
static bool g_holding    = false;
static int  g_rel_cnt    = 0;       /* 连续读到"松开"的帧数（去抖计数器） */
static bool g_contacted  = false;   /* 是否全程贴住（完美判定） */
static bool g_ever_out   = false;
static int  g_think_ms   = 0;       /* 下次换目标的时刻（绝对毫秒） */
static int  g_phase      = 0;       /* 0=巡游 1=预警 2=冲刺 3=歇息 */
static int  g_phase_until= 0;       /* 当前节奏拍结束时刻 */
static int  g_burst_left = 0;       /* 本局剩余变速冲刺次数（按稀有度配额） */
static int  g_gear       = 0;       /* 0=慢档（精细） 1=快档（追击） */

/* v4 天气决定鱼：UI 层算出的时段/天气（0..3 / 0..2），只影响抽鱼权重。
 * 默认 晨/晴，等价于 v3 行为 —— 没调 fishing_set_env 的老测试不受影响。 */
static int g_env_period = 0;
static int g_env_weather = 0;
static int g_env_day     = 0;   /* 钓鱼日序号，③钓鱼履历记首捕日用 */

static int  g_cur_species = -1;
static int  g_cur_len_mm  = 0;
static int  g_cur_wgt_g   = 0;
static bool g_cur_perfect = false;
static catch_result_t g_last_catch;

/* 图鉴记录（容量按 CODEX_CAP 预留，v3 追加鱼种不搬家） */
static uint8_t  g_codex_cnt[FISHING_CODEX_CAP];
static uint8_t  g_codex_flags[FISHING_CODEX_CAP];   /* bit0 = 完美钓获达成 */
static uint16_t g_codex_best[FISHING_CODEX_CAP];    /* 最大体长 mm */
/* v4 ③钓鱼履历：首次捕获的钓鱼日（0=未知）、最大重量（0=未知）。
 * 24 鱼 × (2+4)=144 字节，CODEX_CAP=64 预留也才 384 字节，Flash/NVS 都很宽裕。 */
static uint16_t g_codex_first_day[FISHING_CODEX_CAP];
static uint32_t g_codex_best_wgt[FISHING_CODEX_CAP];
/* v5：首次捕获时的标点 ID + 1（0=未知）。老存档迁移填 0；
 * 图鉴优先用"实际捕获标点"显示，主栖息地只给未收录行做提示。 */
static uint8_t  g_codex_subspot[FISHING_CODEX_CAP];
static int      g_total_catch = 0;
static int      g_codex_cursor = 0;
static fishing_mode_t g_mode = MODE_SINGLE;

/* ===== v6 设定2/3/4 状态 =====
 * 全部默认 0/false —— 老玩家、老存档、未用新 API 的测试完全等价旧行为。 */
static int  g_credits       = 0;    /* 金币余额（卖鱼所得），初始 0，靠钓鱼积累 */
static bool g_ranch_on      = false;/* 海洋牧场在场 */
static int  g_ranch_end_ms  = 0;    /* 牧场到点（绝对 ms） */
static int  g_ranch_prev_spot = 0;  /* 进场前钓场，退出恢复（不存盘，临时覆盖） */
static int  g_ranch_tier    = 2;    /* 本场门票档位 0/1/2 */
static int  g_ranch_res_kind = 0;   /* 最近结算：0 回本 / 1 盈利50% / 2 盈利10000% */
static int  g_ranch_res_amt  = 0;   /* 最近结算返还金币 */
static int  g_ranch_res_seq  = 0;   /* 每次结算 +1，UI 判断新结果 */
static fx_event_t g_fx      = FX_NONE;
static int  g_fx_end_ms     = 0;
static int  g_fx_species    = -1;   /* 洄游事件指定鱼种 */
static uint8_t g_rod_lv[FISH_ROD_COUNT][ROD_ATTR_COUNT]; /* 鱼竿属性等级 */
static int  g_ghost_count   = 0;    /* 大师赛幽灵：最好数量 */
static int  g_ghost_weight  = 0;    /* 大师赛幽灵：最好总重 g */

/* ===================== 工具 ===================== */
static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* 体长偏向小值：两次随机相乘形成 skew */
static int roll_length(const fish_species_t *f) {
    int span = (int)f->len_max_mm - (int)f->len_min_mm;
    int r1 = rng_range(101);
    int r2 = rng_range(101);
    int frac = (r1 * r2) / 100;      /* 0..100，偏向小 */
    /* v6 设定2海洋牧场 / 设定3山洪：体长取偏上段(60..100 分位)，鱼更大。
     * 默认关闭时此分支不进，roll_length 与原版逐字节等价。 */
    if (g_ranch_on || g_fx == FX_FLOOD) frac = 60 + (r1 * r2) * 40 / 10000;
    return (int)f->len_min_mm + span * frac / 100;
}

/* 按体重与体长线性对应 */
static int weight_from_len(const fish_species_t *f, int len_mm) {
    int span_l = (int)f->len_max_mm - (int)f->len_min_mm;
    if (span_l <= 0) return (int)f->wgt_min_g;
    int span_w = (int)f->wgt_max_g - (int)f->wgt_min_g;
    int rel = (len_mm - (int)f->len_min_mm) * 1000 / span_l;   /* 0..1000 */
    return (int)f->wgt_min_g + span_w * rel / 1000;
}

/* 标点主出鱼判定：gold_a 的第 fish_id 位为 1 即命中（×3）。
 * 只是概率加成，不排除任何鱼 —— 未命中的鱼沿用原权重，照样能上钩。 */
static bool subspot_has_fish(const subspot_cfg_t *ss, int fish_id) {
    if (!ss || fish_id < 0 || fish_id >= FISH_SPECIES_COUNT) return false;
    return (ss->gold_a & (1u << (unsigned)fish_id)) != 0;
}

/* 按 钓点稀有度权重 × 时段偏好 × 天气偏好 × 饵料偏好 × 标点主出鱼 抽鱼种（v5）。
 * 时段命中 ×3、不中 ×0.6；天气命中 ×2；饵料命中沿用原 PREFERRED_BAIT_MULT；
 * 标点主出鱼再 ×3。全部是"改概率"不是"改解锁"：任一鱼在任一组合下权重都 >0，
 * 所以仍可能被抽到，只是稀/常见 —— 不锁死、不惩罚。用 long 累加防溢出。 */
static int roll_species(void) {
    /* v6 海洋牧场：强制锁定深海，不管玩家从哪个钓场进场。
     * 权重表与 spot 位都用 SPOT_SEA，且下面还有主栖息地硬过滤，
     * 牧场里钓出的每一条都是海鱼，白条/鲤鱼/草鱼等淡水鱼权重恒为 0。 */
    const spot_t eff_spot = g_ranch_on ? SPOT_SEA : g_spot;
    const uint16_t *rw = SPOT_RARITY_W[eff_spot];
    uint8_t bait_bit = (uint8_t)(1u << g_bait);
    uint32_t per_bit = 1u << (unsigned)g_env_period;   /* 0..3 -> bit0..3 */
    uint32_t wea_bit = 1u << (unsigned)g_env_weather;  /* 0..2 -> bit0..2 */
    uint32_t spot_bit = 1u << (unsigned)eff_spot;      /* 牧场=深海位；跨场鱼靠 spot_mask 命中 */
    const subspot_cfg_t *ss = (g_subspot >= 0 && g_subspot < FISH_SUBSPOT_COUNT)
                            ? &SUBSPOTS[g_subspot] : NULL;
    long total = 0;
    int w[FISH_SPECIES_COUNT];
    for (int i = 0; i < FISH_SPECIES_COUNT; ++i) {
        const fish_species_t *f = &SPECIES[i];
        if ((f->spot_mask & spot_bit) == 0) { w[i] = 0; continue; }
        /* 海洋牧场硬约束：只认主栖息地=深海的海鱼，杜绝任何淡水鱼/河口鱼混入。 */
        if (g_ranch_on && f->spot != (uint8_t)SPOT_SEA) { w[i] = 0; continue; }
        long v = rw[f->rarity];
        /* 时段：命中 ×3，否则 ×0.6（先乘 6 再除 10，保持整数） */
        if (f->period_pref & (uint8_t)per_bit) v *= 3;
        else                                   v = v * 6 / 10;
        /* 天气：命中 ×2 */
        if (f->weather_pref & (uint8_t)wea_bit) v *= 2;
        /* 饵料偏好乘子不变，叠加在最后 */
        if (f->bait_mask & bait_bit) v *= PREFERRED_BAIT_MULT;
        /* 标点主出鱼再 ×3 —— 只加概率，未命中的鱼权重不动，仍可能上钩 */
        if (subspot_has_fish(ss, i)) v *= 3;
        /* v6 设定2 海洋牧场：稀有/传说权重×3（rarity>=2），鱼更好。 */
        if (g_ranch_on && f->rarity >= 2) v *= 3;
        /* v6 设定3 随机事件：只改权重，不改四拍。 */
        if (g_fx == FX_FLOOD && f->rarity >= 2) v *= 3;         /* 山洪：大鱼/稀有更多 */
        else if (g_fx == FX_MIGRATE && i == g_fx_species) v *= 3; /* 洄游：指定鱼种×3 */
        else if (g_fx == FX_COLDFRONT && f->rarity >= 2) v *= 4; /* 寒潮：稀有鱼更多 */
        /* v6 设定4 诱鱼：当前竿适配鱼种（bait_mask 命中）概率再↑，默认 0 级不动。 */
        {
            int lv = g_rod_lv[g_rod][ROD_ATTR_LURE];
            if (lv > 0 && (f->bait_mask & bait_bit)) v = v * (100 + lv * 10) / 100;
        }
        if (v < 1) v = 1;                        /* 保底不锁死 */
        w[i] = (int)v;
        total += v;
    }
    if (total <= 0) {  /* 兜底：抽不到就给本钓点第一条（牧场只给深海海鱼） */
        for (int i = 0; i < FISH_SPECIES_COUNT; ++i)
            if ((SPECIES[i].spot_mask & spot_bit) &&
                (!g_ranch_on || SPECIES[i].spot == (uint8_t)SPOT_SEA)) return i;
        return 0;
    }
    long pick = (long)rng_range((int)total);
    long acc = 0;
    for (int i = 0; i < FISH_SPECIES_COUNT; ++i) {
        if (w[i] <= 0) continue;
        acc += w[i];
        if (pick < acc) return i;
    }
    for (int i = FISH_SPECIES_COUNT - 1; i >= 0; --i)
        if (w[i] > 0) return i;
    return 0;
}

/* ===================== 生命周期 ===================== */
void fishing_init(uint32_t seed) {
    g_rng_state = (seed == 0) ? 0x9E3779B9u : seed;
    g_state = STATE_IDLE;
    g_score = 0;
    g_state_enter_ms = 0;
    g_last_tick_ms = 0;
    g_wait_target_ms = 0;
    g_bite_window_ms = 0;
    g_cur_species = -1;
    g_mode = MODE_SINGLE;
}

void fishing_set_bait(bait_t b) { if (b >= 0 && b < BAIT_COUNT) g_bait = b; }
void fishing_set_rod(rod_t r)   { if (r >= 0 && r < ROD_COUNT)  g_rod  = r; }
void fishing_set_spot(spot_t s) { if (s >= 0 && s < SPOT_COUNT && fishing_spot_unlocked(s)) g_spot = s; }

/* 标点状态（v5）：只存 id，不改钓场、不改解锁。传 -1 或越界一律视为"未选"，
 * 抽鱼时不叠乘子 —— 这就是老测试不调用新 API 时的 v4 等价行为。 */
void fishing_set_subspot(int id) {
    g_subspot = (id >= 0 && id < FISH_SUBSPOT_COUNT) ? id : -1;
}
int fishing_subspot(void) { return g_subspot; }
const char *fishing_subspot_name(int id) {
    return (id >= 0 && id < FISH_SUBSPOT_COUNT) ? SUBSPOTS[id].name : "";
}
const subspot_cfg_t *fishing_subspot_info(int id) {
    return (id >= 0 && id < FISH_SUBSPOT_COUNT) ? &SUBSPOTS[id] : NULL;
}
/* 进入新钓场时由 UI 调用：取该场第一条标点自动选中，避免带着上一场的标点抽鱼。
 * 钓场无标点（理论上不会发生）时返回 -1。 */
int fishing_first_subspot(spot_t s) {
    for (int i = 0; i < FISH_SUBSPOT_COUNT; ++i)
        if (SUBSPOTS[i].spot == (uint8_t)s) return i;
    return -1;
}

void fishing_set_env(int period, int weather) {
    if (period  >= 0 && period  < 4) g_env_period  = period;
    if (weather >= 0 && weather < 3) g_env_weather = weather;
}
void fishing_set_day(int day) { if (day >= 0) g_env_day = day; }

/* 菜单里"上下键换一项"的动作策略。放在逻辑层而不是 UI 层，是为了能用宿主单测
 * 钉住 —— 钓点这一项以前写在 fishing.c 里，静默跳过没解锁的钓点，玩家按住上下键
 * 画面纹丝不动，被当成"换不了钓点"（社区反馈）。 */
bool fishing_cycle_rod(int dir) {
    g_rod = (rod_t)(((int)g_rod + (dir >= 0 ? 1 : ROD_COUNT - 1)) % ROD_COUNT);
    return true;
}
bool fishing_cycle_bait(int dir) {
    g_bait = (bait_t)(((int)g_bait + (dir >= 0 ? 1 : BAIT_COUNT - 1)) % BAIT_COUNT);
    return true;
}
/* 只在已解锁的钓点之间跳；一个都跳不动时原样返回 false（UI 据此给"还差几条"的提示） */
bool fishing_cycle_spot(int dir) {
    int step = (dir >= 0) ? 1 : -1;
    for (int k = 1; k <= SPOT_COUNT; ++k) {
        int v = ((int)g_spot + step * k + SPOT_COUNT * k) % SPOT_COUNT;
        if (v != (int)g_spot && fishing_spot_unlocked((spot_t)v)) {
            g_spot = (spot_t)v;
            return true;
        }
    }
    return false;
}

void fishing_enter_menu(void) {
    /* 除了 IDLE，CASTING/WAITING/BITE 也放进来 —— 这三态是"长按开始抛竿、
     * 还没上鱼"的中途状态：玩家想开菜单时，按下 OK 的那一瞬间就已经抛竿了
     * （抛竿是按下即生效），等长按判定到点时状态早就不是 IDLE。
     * 撤回这三态不亏任何东西（还没进收线，图鉴和成绩都不受影响）。
     * 收线 / 结算中不给进：那是正在进行的对局，中途开菜单等于白送一条鱼。 */
    switch (g_state) {
        case STATE_IDLE:
        case STATE_CASTING:
        case STATE_WAITING:
        case STATE_BITE:
            g_state = STATE_MENU;
            break;
        default:
            break;
    }
}
void fishing_exit_menu(void) {
    if (g_state == STATE_MENU) g_state = STATE_IDLE;
}

int fishing_cast(void) {
    if (g_state != STATE_IDLE && g_state != STATE_MENU) return 0;
    const spot_cfg_t *cfg = &SPOTS[g_spot];
    g_state = STATE_CASTING;
    g_state_enter_ms = g_last_tick_ms;
    g_wait_target_ms = cfg->wait_min_ms + rng_range(cfg->wait_max_ms - cfg->wait_min_ms + 1);
    return g_wait_target_ms;
}

/*
 * 收线"按住"状态：由【每帧电平】驱动，而不是按键事件。
 *
 * 为什么必须换掉事件驱动（三条都在实机上必然触发）：
 *   1) 长按后松手收不到事件 —— BSP 只注册了 PRESS_DOWN / SINGLE_CLICK /
 *      DOUBLE_CLICK / LONG_PRESS_START（components/bsp/src/bsp_button.c:118-124）。
 *      button 组件在按住满 1500ms 后松手走的是 PRESS_LONG_PRESS_UP_CHECK 分支，
 *      只发 PRESS_UP / LONG_PRESS_UP / PRESS_END，应用层一个都收不到 →
 *      g_holding 永远停在 true，捕捉区贴顶再也下不来。
 *      而单根竿扫完整条轨道要 1.0~1.6 秒，长按 1.5 秒是常态玩法。
 *   2) 松手延迟 —— SINGLE_CLICK 要松手后再等 short_press_time(默认 180ms)
 *      加释放去抖 ~10ms 才发出来，手感上是"松开半拍"。
 *   3) 双击吞事件 —— 间隔 <180ms 的两次按只发 DOUBLE_CLICK，同样拿不到松手。
 *   4) 提竿那一下的 PRESS 被 fishing_strike() 吃掉（UI 层按当前状态分发），
 *      所以提竿后按住不放时这一下 never 会调用到 hold(true) → 捕捉区根本不抬。
 *
 * 改成电平驱动后四条一起消失：UI 层每帧直接把"OK 现在是否被按住"喂进来，
 * 长按多久都不影响松手判定（<=REEL_RELEASE_FRAMES 帧），也不依赖任何事件。
 *
 * 去抖为什么不对称：
 *   按下立即生效（抬手/落手是手感最敏感的一环）；松开要连续 2 帧，
 *   用来滤掉 bsp_button_read_mv() 单次采样的野值。
 */
void fishing_reel_hold_sample(bool down) {
    if (down) {
        g_holding = true;
        g_rel_cnt = 0;
        return;
    }
    if (g_rel_cnt < REEL_RELEASE_FRAMES) g_rel_cnt++;
    if (g_rel_cnt >= REEL_RELEASE_FRAMES) g_holding = false;
}

/* 直接落值（不去抖）：ADC 不可用时的兜底路径与单元测试走这里。 */
void fishing_reel_hold(bool down) {
    g_holding = down;
    g_rel_cnt = down ? 0 : REEL_RELEASE_FRAMES;
}

/* 收线竿速档位：0=慢（精细控鱼）1=快（追击冲刺鱼）。
 * 跨局保留玩家选择；只影响竿的移动速度/惯性，不改进度增益。 */
void fishing_set_reel_gear(int gear) { g_gear = (gear == 1) ? 1 : 0; }
int  fishing_get_reel_gear(void) { return g_gear; }

/* ===================== 长按 OK（电平驱动，全状态共用） =====================
 *
 * 阈值：明显长于一次正常点按（几百毫秒以内，而且长按计时会随按下沿重新开始），
 * 又远短于 button 组件默认的 long_press_time（bsp_button.c 用默认值，
 * 按满约 1.5 秒才发 LONG_PRESS_START）—— 玩家按下去到菜单出来不该干等一秒半。 */
#define HOLD_LONG_MS 700

/*
 * 原来"长按开菜单"是等 BSP 的 BSP_BTN_LONG 事件，这条路在 IDLE 下必然走不到：
 *   - OK 按下那一瞬间 BSP_BTN_PRESS 先到，fishing_cast() 已经把状态推成 CASTING；
 *   - 1.5 秒后 LONG_PRESS_START 才来，此时状态早已不是 IDLE，而调用点的守卫
 *     正是 st.state == STATE_IDLE → 直接 return；fishing_enter_menu() 原先也
 *     只认 STATE_IDLE。⇒ 长按只会抛竿，菜单永远打不开（社区审核据此打回）。
 *
 * 现在改成和收线同源的【每帧电平】判定，好处有三：
 *   1) 不依赖组件发什么事件，也不受 long_press_time 影响，阈值自己说了算；
 *   2) 不占用 fishing_cast()，抛竿仍然按下即生效，手感一点没变；
 *   3) 报一次就锁住（g_hold_fired），手指不松不会再报 —— 所以不会出现
 *      "菜单刚开出来又被同一次长按关掉"的闪一下。
 * UI 层负责按页面分发（钓场开菜单 / 菜单返回 / 图鉴返回），逻辑层只管计时。
 */
static bool g_hold_down;
static bool g_hold_fired;
static int  g_hold_start_ms;

void fishing_hold_reset(void) {
    g_hold_down     = false;
    g_hold_fired    = false;
    g_hold_start_ms = 0;
}

bool fishing_hold_sample(bool down, int now_ms) {
    if (!down) {
        /* 只清"正在计时"。【不清 g_hold_fired】—— 松手之后 iot_button 还会
         * 补发一个 SINGLE_CLICK，UI 层要靠这个标记把它认出来吞掉，
         * 详见 fishing_hold_fired() 的注释。 */
        g_hold_down = false;
        return false;
    }
    if (!g_hold_down) {                /* 这一帧是本次按住的起点，重新计时 */
        g_hold_down     = true;
        g_hold_fired    = false;
        g_hold_start_ms = now_ms;
        return false;
    }
    if (g_hold_fired) return false;    /* 已经报过，松手前不再报 */
    if (now_ms - g_hold_start_ms < HOLD_LONG_MS) return false;
    g_hold_fired = true;
    return true;
}

/* 取用"这次单击是不是长按补发的"。
 *
 * 为什么要留到松手之后：
 *   iot_button 只在按满 long_press_time(1.5s) 时才发 LONG_PRESS_START；
 *   而我们的阈值是 0.7s —— 玩家按 0.7~1.5 秒松手时，组件眼里这只是一次
 *   "普通点击"，于是松手后又补发一个 SINGLE_CLICK。菜单刚被长按开出来，
 *   这个迟到的单击就会被当成「OK 确认」，正好落在第 0 项「开始钓鱼」上：
 *   菜单一闪即关，还顺手抛了一竿。模拟器实测复现，真机同理。
 *
 * 返回 true 表示"这次单击要丢掉"（并且顺手复位，只吞一次）；
 * 返回 false 表示是玩家真实的一次点按，正常处理。 */
bool fishing_hold_take_stale_click(void) {
    if (!g_hold_fired) return false;
    g_hold_fired = false;
    return true;
}

/* ===================== 收线小游戏 ===================== */
static void reel_enter_impl(void) {
    const fish_species_t *f = &SPECIES[g_cur_species];
    const rod_cfg_t *r = &RODS[g_rod];

    g_bar_h    = (int)r->bar_h;
    g_fish_pos = 300 + rng_range(400);          /* 300..700 起始位置 */
    g_fish_target = g_fish_pos;
    g_bar_pos  = clampi(g_fish_pos - g_bar_h / 2, 0, REEL_TRACK - g_bar_h); /* 起始就贴住 */
    g_bar_vel  = 0;
    g_progress = REEL_PROGRESS_0;
    g_holding  = false;
    g_rel_cnt  = 0;                   /* ★ 不复位会把上一局的去抖计数带进来 */
    g_ever_out = false;
    g_contacted = true;
    g_phase       = 0;              /* 每局从巡游起步，玩家先看清鱼怎么动 */
    g_phase_until = g_last_tick_ms + 500;
    g_think_ms = g_last_tick_ms + REEL_THINK_MIN + rng_range(REEL_THINK_VAR);
    /* 按稀有度定本局变速冲刺次数：普通1-2 / 中高2-3 / 传说3-5。 */
    {
        int rar0 = (int)f->rarity;
        if (rar0 <= 0)      g_burst_left = REEL_BURST_N_COMMON_MIN + rng_range(REEL_BURST_N_COMMON_VAR);
        else if (rar0 >= 3) g_burst_left = REEL_BURST_N_LEGEND_MIN + rng_range(REEL_BURST_N_LEGEND_VAR);
        else                g_burst_left = REEL_BURST_N_MID_MIN    + rng_range(REEL_BURST_N_MID_VAR);
    }
}

/*
 * 收线推进：dt_ms 毫秒。
 * 返回 1=上鱼 0=继续 -1=跑鱼
 */
static int reel_update(int dt_ms) {
    const fish_species_t *f = &SPECIES[g_cur_species];
    const rod_cfg_t *r = &RODS[g_rod];
    const int rar = (int)f->rarity;

    /* --- 1) 四拍节奏：巡游(0) → 预警(1) → 冲刺(2) → 歇息(3) ---
     * 原来只有"冲刺倍率"，鱼全程高速、还频繁改目标 → 真机看着像拖影。
     * 现在冲刺前先停一下变色预警，玩家能预判；冲刺完回到巡游。 */
    if (g_last_tick_ms >= g_phase_until) {
        if (g_phase == 1) {
            g_phase = 2;                        /* 预警结束 → 冲刺 */
            g_phase_until = g_last_tick_ms + REEL_BURST_MS_BASE + rar * REEL_BURST_MS_STEP;
            g_fish_target = 30 + rng_range(941);
        } else if (g_phase == 2 || g_phase == 3) {
            g_phase = 0;                        /* 冲刺/歇息结束 → 巡游 */
            g_phase_until = g_last_tick_ms + 500 + rng_range(500);
        } else {
            int rest = REST_CHANCE_BASE - rar * REST_CHANCE_STEP;
            int roll = rng_range(100);
            /* 变速冲刺「配额驱动」：还有本局配额时按触发率消耗一次进入预警→冲刺，
             * 配额用完则不再冲。次数由稀有度决定（1-2/2-3/3-5），稀有的鱼必然变速更多次。
             * 歇息用独立骰子(不被触发率放大)，否则鱼停太久反而变好钓。 */
            if (g_burst_left > 0 && roll < REEL_BURST_TRIGGER_PCT) {
                g_burst_left--;
                g_phase = 1;                    /* 先预警，再冲 */
                g_phase_until = g_last_tick_ms + REEL_WARN_MS;
            } else if (rng_range(100) < rest) {
                g_phase = 3;                    /* 歇一口气 */
                g_phase_until = g_last_tick_ms + REST_MS_BASE + rng_range(220);
            } else {
                g_phase_until = g_last_tick_ms + 500 + rng_range(500);
            }
        }
    }

    /* --- 2) 目标点：换得慢一点，鱼是"游过去的"不是"跳过去的" --- */
    if (g_fish_pos == g_fish_target && g_phase != 1 && g_phase != 3) {
        g_fish_target = 30 + rng_range(941);
    }
    if (g_last_tick_ms >= g_think_ms && g_phase == 0) {
        g_fish_target = 30 + rng_range(941);
        int think_min = REEL_THINK_MIN - rar * 60;
        if (think_min < 360) think_min = 360;
        g_think_ms = g_last_tick_ms + think_min + rng_range(REEL_THINK_VAR);
    }

    /* --- 3) 速度：巡游慢、预警停、冲刺快、歇息停 ---
     * 小鱼冲刺概率低，所以白条整体是慢慢晃，不是满屏乱窜。 */
    int rating = REEL_DIFF_BASE + rar * REEL_DIFF_PER_RARITY + (int)f->dart * REEL_DIFF_DART / 100;
    if (rating > 100) rating = 100;
    int base_spd = REEL_FISH_SPD_BASE + rating * REEL_FISH_SPD_PER_DIFF;
    int fspd = base_spd * REEL_PHASE_CRUISE / 100;
    if (g_phase == 1 || g_phase == 3) fspd = 0;
    else if (g_phase == 2) {
        fspd = base_spd * REEL_PHASE_BURST / 100;
        if (fspd > REEL_BURST_SPD_CAP) fspd = REEL_BURST_SPD_CAP;   /* 冲刺不得超过最快竿速 */
        /* v6 稳甜区：每级冲刺鱼速 -6%（更易罩住），默认 0 级原样。 */
        {
            int sweet = g_rod_lv[g_rod][ROD_ATTR_SWEET];
            if (sweet > 0) fspd = fspd * (100 - sweet * 6) / 100;
        }
    }

    int diff = g_fish_target - g_fish_pos;
    if (diff != 0 && fspd > 0) {
        int step = fspd * dt_ms / 1000;
        if (step < 1) step = 1;
        if (diff > 0) {
            g_fish_pos += (diff > step ? step : diff);
            g_fish_dir = 1;
        } else {
            g_fish_pos -= ((-diff) > step ? step : (-diff));
            g_fish_dir = -1;
        }
        g_fish_pos = clampi(g_fish_pos, 0, REEL_TRACK);
    }

    /* --- 4) 捕捉区移动：带惯性，会过冲，所以必须预判 ---
     * 坐标约定（别改）：bar_pos 越大 = 越靠屏幕下方。
     *   fishing.c: top = TRK_Y + bar_pos * TRK_H / 1000
     * 所以「按住 = 抬竿 = 往屏幕上方走」必须是 bar_pos 减小。
     * 原先写的是 +rise_spd / -fall_spd，方向正好反了：按下去捕捉区往下钻、
     * 松手反而往上飘，跟屏幕提示「按住 OK 抬竿 · 松开落下」和设计稿里的
     * 「按住 OK = 捕捉区上升」全相反 —— 玩起来就是「按了没反应、上不上下不下」。
     * tests/test_fishing_reel_hold.c 里钉死了屏幕方向，改坏会立刻红。 */
    int rise_spd = (int)r->rise_spd;
    int fall_spd = (int)r->fall_spd;
    int accel    = REEL_BAR_ACCEL;
    if (g_gear == 0) {              /* 慢档：竿移动慢、惯性小，罩住鱼时进度 +30%（稳线） */
        rise_spd = rise_spd * REEL_GEAR_SLOW_PCT / 100;
        fall_spd = fall_spd * REEL_GEAR_SLOW_PCT / 100;
        accel    = accel * REEL_GEAR_SLOW_ACCEL / 100;
    }
    int tgt_v = g_holding ? -rise_spd : fall_spd;
    int dv = accel * dt_ms / 1000;
    if (dv < 1) dv = 1;
    if (g_bar_vel < tgt_v) g_bar_vel += (tgt_v - g_bar_vel > dv ? dv : tgt_v - g_bar_vel);
    else                   g_bar_vel -= (g_bar_vel - tgt_v > dv ? dv : g_bar_vel - tgt_v);
    g_bar_pos += g_bar_vel * dt_ms / 1000;
    int clamped = clampi(g_bar_pos, 0, REEL_TRACK - g_bar_h);
    if (clamped != g_bar_pos) g_bar_vel = 0;   /* 撞到轨道端点就卸力 */
    g_bar_pos = clamped;

    /* --- 接触判定 --- */
    bool inside = (g_fish_pos >= g_bar_pos) && (g_fish_pos <= g_bar_pos + g_bar_h);
    if (inside) {
        int gain = REEL_GAIN * (g_gear == 0 ? REEL_GEAR_SLOW_GAIN : 100) / 100;
        g_progress += gain * dt_ms / 1000;
        g_contacted = true;
    } else {
        int decay = REEL_DECAY_BASE + (int)f->power * REEL_DECAY_POWER / 100;
        /* v6 线强：每级掉速 -8%（控制类，不改涨速/进度增益，守四拍手感）。 */
        {
            int line_lv = g_rod_lv[g_rod][ROD_ATTR_LINE];
            if (line_lv > 0 && g_phase == 2) decay = decay * (100 - line_lv * 8) / 100;
        }
        g_progress -= decay * dt_ms / 1000;
        if (g_contacted) g_ever_out = true;
    }
    g_progress = clampi(g_progress, 0, REEL_PROGRESS_MAX);

    if (g_progress >= REEL_PROGRESS_MAX) return 1;
    if (g_progress <= 0) return -1;
    return 0;
}

/* ===== v6 卖鱼金币：鱼本身值多少钱，与「钓得好不好」的评分彻底分开 =====
 * 基准价按鱼种 ID 定（27 种，ID 顺序见 SPECIES 表）：
 *   0-7 静水塘、8-15 急流河、16-23 深海、24-26 入海口。
 * 越稀有/越大的鱼基准价越高；再按实测体重分档加成。
 * 这里刻意不读 SPECIES 里任何字段——金币只按鱼种 ID 定基准价，与鱼表的
 * 体长/体重字段解耦，避免任何字段调整连带影响经济系统。用独立 ID 表最稳。
 * 牧场在场时售价×2（高价值场域），黄金时刻×2（事件溢价）。
 * 完美钓获只加评分、不加金币：评价归评价， value 归 value。 */
static const uint16_t FISH_COIN_BASE[FISH_SPECIES_COUNT] = {
    /* 静水塘 0-7 */  2, 3, 4, 8, 6, 12, 10, 16,
    /* 急流河 8-15 */ 3, 4, 8, 10, 12, 14, 12, 30,
    /* 深海   16-23 */ 5, 8, 12, 10, 18, 40, 60, 50,
    /* 入海口 24-26 */ 6, 10, 14,
};

static int fish_sell_coin(int species, int wgt_g) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return 0;
    int coin = (int)FISH_COIN_BASE[species];
    /* 体重档位：越重卖得越贵（用绝对克数，不碰鱼表的错位字段） */
    if      (wgt_g >= 20000) coin = coin * 3;
    else if (wgt_g >= 5000)  coin = coin * 2;
    else if (wgt_g >= 1000)  coin = coin * 3 / 2;
    if (g_ranch_on)   coin *= 2;
    if (g_fx == FX_GOLDEN) coin *= 2;
    if (coin < 1) coin = 1;
    return coin;
}

static void commit_catch(void) {
    fish_species_t *f = (fish_species_t *)&SPECIES[g_cur_species];
    const rod_cfg_t *r = &RODS[g_rod];
    const spot_cfg_t *s = &SPOTS[g_spot];

    int span_l = (int)f->len_max_mm - (int)f->len_min_mm;
    int size_f = (span_l <= 0) ? 100
               : 80 + 40 * ((g_cur_len_mm - (int)f->len_min_mm) * 100 / span_l) / 100;

    int sc = (int)f->base_score;
    sc = sc * (int)r->mult100 / 100;
    sc = sc * (int)s->mult100 / 100;
    sc = sc * size_f / 100;
    /* v6 设定2海洋牧场：基础得分×2；设定3黄金时刻：全场得分×2。 */
    if (g_ranch_on) sc = sc * 2;
    if (g_fx == FX_GOLDEN) sc = sc * 2;
    if (g_cur_perfect) sc = sc * REEL_PERFECT_MULT / 100;
    if (sc < 1) sc = 1;

    bool first = (g_codex_cnt[g_cur_species] == 0);
    bool record = (g_cur_len_mm > (int)g_codex_best[g_cur_species]);

    /* 更新图鉴 */
    if (first && g_env_day > 0 && g_env_day < 65536)
        g_codex_first_day[g_cur_species] = (uint16_t)g_env_day;   /* 首捕日只写一次 */
    /* 首捕标点只写一次；g_subspot=-1（v4 行为 / 老档兼容）时存 0=未知。
     * 必须放在递增 cnt 之前用 first 判定，否则第二次钓到会把首捕地点覆盖。 */
    if (first)
        g_codex_subspot[g_cur_species] = (uint8_t)(g_subspot + 1);
    if (g_cur_wgt_g > (int)g_codex_best_wgt[g_cur_species])
        g_codex_best_wgt[g_cur_species] = (uint32_t)g_cur_wgt_g;  /* 最大重量独立于体长纪录 */
    if (g_codex_cnt[g_cur_species] < 255) g_codex_cnt[g_cur_species]++;
    if (record) g_codex_best[g_cur_species] = (uint16_t)g_cur_len_mm;
    if (g_cur_perfect) g_codex_flags[g_cur_species] |= 0x01u;
    g_total_catch++;

    g_score += sc;
    if (g_score > g_high_score) g_high_score = g_score;
    /* v6 卖鱼：钓上来自动卖。金币=鱼本身的价值（鱼种+体重+场域），
     * 与评分 sc 完全分开——不再按「得分÷10」折算。 */
    int coin = fish_sell_coin(g_cur_species, (int)g_cur_wgt_g);
    g_credits += coin;

    g_last_catch.species    = g_cur_species;
    g_last_catch.len_mm     = g_cur_len_mm;
    g_last_catch.wgt_g      = g_cur_wgt_g;
    g_last_catch.score      = sc;
    g_last_catch.coin       = coin;
    g_last_catch.perfect    = g_cur_perfect;
    g_last_catch.new_record = record;
    g_last_catch.first_catch= first;
}

/* ===================== tick 主循环 ===================== */
fishing_event_t fishing_tick(int now_ms) {
    int dt = now_ms - g_last_tick_ms;
    if (dt < 0) dt = 0;
    g_last_tick_ms = now_ms;
    fishing_event_t evt = EVT_NONE;

    /* v6 设定2 海洋牧场到点自动退场（5 分钟强制结算）。 */
    if (g_ranch_on && now_ms >= g_ranch_end_ms) fishing_exit_ranch();  /* 到点恢复原钓场 */
    /* v6 设定3 事件到点自动结束。 */
    if (g_fx != FX_NONE && now_ms >= g_fx_end_ms) g_fx = FX_NONE;

    switch (g_state) {
        case STATE_CASTING: {
            if (now_ms - g_state_enter_ms >= CAST_ANIM_MS) {
                g_state = STATE_WAITING;
                g_state_enter_ms = now_ms;
            }
            break;
        }
        case STATE_WAITING: {
            if (now_ms - g_state_enter_ms >= g_wait_target_ms) {
                g_bite_window_ms = SPOTS[g_spot].bite_window_ms;
                /* v6 设定3寒潮：咬钩窗口×0.7（高风险）；设定4精准：每级+8% 窗口。 */
                if (g_fx == FX_COLDFRONT) g_bite_window_ms = g_bite_window_ms * 7 / 10;
                {
                    int prec = g_rod_lv[g_rod][ROD_ATTR_PREC];
                    if (prec > 0) g_bite_window_ms = g_bite_window_ms * (100 + prec * 8) / 100;
                }
                g_state = STATE_BITE;
                g_state_enter_ms = now_ms;
                evt = EVT_BITE_START;
            }
            break;
        }
        case STATE_BITE: {
            if (now_ms - g_state_enter_ms >= g_bite_window_ms) {
                g_cur_species = -1;
                g_state = STATE_ESCAPE;
                g_state_enter_ms = now_ms;
                evt = EVT_BITE_TIMEOUT;
            }
            break;
        }
        case STATE_REELING: {
            int r = reel_update(dt);
            if (r > 0) {
                g_cur_perfect = !g_ever_out;
                commit_catch();
                g_state = STATE_CATCH;
                g_state_enter_ms = now_ms;
                evt = EVT_CATCH;
            } else if (r < 0 || (now_ms - g_state_enter_ms) > REEL_TIMEOUT_MS) {
                g_state = STATE_ESCAPE;
                g_state_enter_ms = now_ms;
                evt = EVT_ESCAPE;
            }
            break;
        }
        case STATE_CATCH:
        case STATE_ESCAPE: {
            if (now_ms - g_state_enter_ms >= CATCH_SHOW_MS) {
                g_state = STATE_IDLE;
                g_state_enter_ms = now_ms;
                evt = EVT_BACK_IDLE;
            }
            break;
        }
        default: break;   /* IDLE / MENU / CODEX：无时间事件 */
    }
    return evt;
}

const catch_result_t *fishing_strike(void) {
    if (g_state != STATE_BITE) return NULL;
    int elapsed = g_last_tick_ms - g_state_enter_ms;
    if (elapsed < 0 || elapsed > g_bite_window_ms) return NULL;

    g_cur_species = roll_species();
    const fish_species_t *f = &SPECIES[g_cur_species];
    g_cur_len_mm = roll_length(f);
    g_cur_wgt_g  = weight_from_len(f, g_cur_len_mm);
    g_cur_perfect = false;

    reel_enter_impl();
    g_state = STATE_REELING;
    g_state_enter_ms = g_last_tick_ms;
    return NULL;   /* 真正的结果在收线结束后由 fishing_get_status / 内部缓存提供 */
}

/* ===================== 查询 ===================== */
void fishing_get_status(fishing_status_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->state = g_state;
    out->score = g_score;
    out->high_score = g_high_score;
    out->time_in_state_ms = g_last_tick_ms - g_state_enter_ms;
    out->bite_window_ms = (g_state == STATE_BITE) ? g_bite_window_ms : 0;
    out->bait = g_bait;
    out->rod  = g_rod;
    out->spot = g_spot;
    out->reel_fish_pos = g_fish_pos;
    out->reel_bar_pos  = g_bar_pos;
    out->reel_bar_h    = g_bar_h;
    out->reel_progress = g_progress;
    out->reel_holding  = g_holding;
    out->reel_phase    = g_phase;
    out->reel_gear     = g_gear;
    out->cur_species   = g_cur_species;
    out->cur_len_mm    = g_cur_len_mm;
    out->cur_wgt_g     = g_cur_wgt_g;
    out->total_catch   = g_total_catch;
    int seen = 0;
    for (int i = 0; i < FISH_SPECIES_COUNT; ++i) if (g_codex_cnt[i] > 0) seen++;
    out->codex_total = seen;
    out->credits       = g_credits;
    out->ranch_on      = g_ranch_on;
    out->ranch_left_ms = g_ranch_on ? (g_ranch_end_ms - g_last_tick_ms) : 0;
    if (out->ranch_left_ms < 0) out->ranch_left_ms = 0;
    out->fx            = (int)g_fx;
    out->fx_left_ms    = (g_fx != FX_NONE) ? (g_fx_end_ms - g_last_tick_ms) : 0;
    if (out->fx_left_ms < 0) out->fx_left_ms = 0;
}

int  fishing_get_high_score(void) { return g_high_score; }
void fishing_set_high_score(int hs) { if (hs > g_high_score) g_high_score = hs; }

/* ===================== 图鉴 ===================== */
const fish_species_t *fishing_species_info(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return NULL;
    return &SPECIES[species];
}
bool fishing_codex_is_seen(int species) {
    return species >= 0 && species < FISH_SPECIES_COUNT && g_codex_cnt[species] > 0;
}
int fishing_codex_count(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return 0;
    return (int)g_codex_cnt[species];
}
bool fishing_codex_is_perfect(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return false;
    return (g_codex_flags[species] & 0x01u) != 0;
}
int fishing_codex_best_len(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return 0;
    return (int)g_codex_best[species];
}
int fishing_codex_first_day(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return 0;
    return (int)g_codex_first_day[species];
}
int fishing_codex_best_wgt(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return 0;
    return (int)g_codex_best_wgt[species];
}
int fishing_codex_subspot(int species) {
    if (species < 0 || species >= FISH_SPECIES_COUNT) return -1;
    return (int)g_codex_subspot[species] - 1;   /* 存档 0=未知 -> -1；1..10 -> 0..9 */
}
const char *fishing_bait_name(bait_t b) {
    static const char *const N[FISH_BAIT_COUNT] = {"蚯蚓", "面团", "亮片"};
    return (b >= 0 && b < BAIT_COUNT) ? N[b] : "";
}
const char *fishing_rod_name(rod_t r) {
    return (r >= 0 && r < ROD_COUNT) ? RODS[r].name : "";
}
const char *fishing_spot_name(spot_t s) {
    return (s >= 0 && s < SPOT_COUNT) ? SPOTS[s].name : "";
}
const char *fishing_rarity_name(rarity_t r) {
    return (r >= 0 && r < RARITY_COUNT) ? RARITY_NAMES[r] : "";
}
bool fishing_spot_unlocked(spot_t s) {
    if (s < 0 || s >= SPOT_COUNT) return false;
    return g_total_catch >= (int)SPOTS[s].unlock_catch;
}
int fishing_spot_unlock_left(spot_t s) {
    if (s < 0 || s >= SPOT_COUNT) return 0;
    int left = (int)SPOTS[s].unlock_catch - g_total_catch;
    return left > 0 ? left : 0;
}
int fishing_next_locked_spot(void) {
    for (int i = 0; i < SPOT_COUNT; ++i) {
        if (!fishing_spot_unlocked((spot_t)i)) return i;
    }
    return -1;
}

/* ===================== v5 C+2 页面流转 ===================== */
void fishing_open_spot_select(void) {
    if (g_state == STATE_MENU || g_state == STATE_IDLE ||
        g_state == STATE_SUBSPOT || g_state == STATE_CODEX_LIST ||
        g_state == STATE_CODEX_INFO) {
        g_state = STATE_SPOT_SELECT;
    }
}
void fishing_select_spot(int spot) {
    if (spot >= 0 && spot < SPOT_COUNT && fishing_spot_unlocked((spot_t)spot)) {
        g_spot = (spot_t)spot;
        /* 换场时不能带着上一场的标点抽鱼；不属于本场就自动选第一处 */
        const subspot_cfg_t *ss = fishing_subspot_info(g_subspot);
        if (!ss || ss->spot != (uint8_t)g_spot)
            g_subspot = fishing_first_subspot(g_spot);
    }
}
void fishing_open_subspot_select(void) {
    if (g_state != STATE_SPOT_SELECT) return;
    const subspot_cfg_t *ss = fishing_subspot_info(g_subspot);
    if (!ss || ss->spot != (uint8_t)g_spot)
        g_subspot = fishing_first_subspot(g_spot);
    g_state = STATE_SUBSPOT;
}
void fishing_back_to_spot_select(void) {
    if (g_state == STATE_SUBSPOT) g_state = STATE_SPOT_SELECT;
}
void fishing_confirm_subspot(void) {
    if (g_state == STATE_SUBSPOT) g_state = STATE_MENU;
}
void fishing_cancel_spot_select(void) {
    if (g_state == STATE_SPOT_SELECT || g_state == STATE_SUBSPOT) g_state = STATE_MENU;
}

void fishing_open_codex_list(void) {
    if (g_state == STATE_MENU || g_state == STATE_IDLE ||
        g_state == STATE_CODEX_INFO || g_state == STATE_CODEX ||
        g_state == STATE_SPOT_SELECT) {
        g_state = STATE_CODEX_LIST;
        if (g_codex_cursor < 0 || g_codex_cursor >= FISH_SPECIES_COUNT) g_codex_cursor = 0;
    }
}
void fishing_codex_list_move(int delta) {
    if (g_state != STATE_CODEX_LIST) return;
    g_codex_cursor = (g_codex_cursor + delta + FISH_SPECIES_COUNT) % FISH_SPECIES_COUNT;
}
void fishing_codex_list_open_info(void) {
    if (g_state == STATE_CODEX_LIST) g_state = STATE_CODEX_INFO;
}
void fishing_codex_back_to_list(void) {
    if (g_state == STATE_CODEX_INFO) g_state = STATE_CODEX_LIST;
}

void fishing_codex_open(void) {
    if (g_state == STATE_MENU || g_state == STATE_IDLE || g_state == STATE_CODEX_INFO) {
        g_state = STATE_CODEX;
        if (g_codex_cursor < 0 || g_codex_cursor >= FISH_SPECIES_COUNT) g_codex_cursor = 0;
    }
}
void fishing_codex_close(void) {
    if (g_state == STATE_CODEX || g_state == STATE_CODEX_INFO ||
        g_state == STATE_CODEX_LIST) g_state = STATE_MENU;
}
void fishing_codex_move(int delta) {
    g_codex_cursor = (g_codex_cursor + delta + FISH_SPECIES_COUNT) % FISH_SPECIES_COUNT;
}
void fishing_codex_toggle_info(void) {
    if (g_state == STATE_CODEX)      g_state = STATE_CODEX_INFO;
    else if (g_state == STATE_CODEX_INFO) g_state = STATE_CODEX;
}
int fishing_codex_cursor(void) { return g_codex_cursor; }

/* 供 UI 读取本次上鱼结果 */
const catch_result_t *fishing_last_catch(void) { return &g_last_catch; }

/* ===================== 版本化存档 ===================== */
/*
 * 布局（小端由目标机决定，这里只约定字段顺序）：
 *   u32 magic | u16 schema | u16 content | u32 features |
 *   i32 high  | u32 total  | u8 cnt[CAP] | u8 flag[CAP] | u16 best[CAP]
 *   | u16 first_day[CAP] | u32 best_wgt[CAP]     <-- v4 新增（schema 2）
 *   | u8  codex_subspot[CAP]                    <-- v5 新增（schema 3）
 * 旧版本（schema 1/2）缺哪组，迁移时按 0 补齐即可，不丢老玩家进度。
 */
#define SAVE_HDR (4 + 2 + 2 + 4 + 4 + 4)

/* ===================== v6 设定2/3/4 API ===================== */
int fishing_get_credits(void) { return g_credits; }
void fishing_add_credits(int n) { if (n > 0) g_credits += n; }
bool fishing_spend_credits(int n) {
    if (n <= 0 || g_credits < n) return false;
    g_credits -= n;
    return true;
}

static const int RANCH_TICKETS[RANCH_TICKET_TIERS] = { 300, 500, 800 };

int fishing_ranch_ticket(int tier) {
    if (tier < 0 || tier >= RANCH_TICKET_TIERS) tier = RANCH_TICKET_TIERS - 1;
    return RANCH_TICKETS[tier];
}

bool fishing_enter_ranch(int tier) {
    if (g_ranch_on) return false;
    if (tier < 0 || tier >= RANCH_TICKET_TIERS) tier = RANCH_TICKET_TIERS - 1;
    if (!fishing_spend_credits(RANCH_TICKETS[tier])) return false;
    /* 海洋牧场 = 深海海域：把当前钓场/标点一起切到深海，
     * 保证咬口窗口/标点/场景名与"只出深海海鱼"一致；退出时恢复原场。 */
    g_ranch_prev_spot = g_spot;
    g_spot = SPOT_SEA;
    g_subspot = fishing_first_subspot(SPOT_SEA);
    g_ranch_tier = tier;
    g_ranch_on = true;
    g_ranch_end_ms = g_last_tick_ms + RANCH_DURATION_MS;
    return true;
}
void fishing_exit_ranch(void) {
    if (!g_ranch_on) return;
    g_ranch_on = false;
    g_ranch_end_ms = 0;

    /* 退场结算门票回本率：80% 回本 / 15% 盈利50% / 5% 盈利10000%。
     * 只结算门票本金；牧场里钓到的鱼早已自动卖鱼入账，互不叠加。 */
    {
        const int ticket = RANCH_TICKETS[g_ranch_tier];
        int roll = rng_range(100);           /* 0..99 */
        int kind, amount;
        if (roll < 80)      { kind = 0; amount = ticket; }              /* 回本 1× */
        else if (roll < 95) { kind = 1; amount = ticket * 3 / 2; }      /* 盈利 50% */
        else                { kind = 2; amount = ticket * 100; }        /* 盈利 10000% */
        g_ranch_res_kind = kind;
        g_ranch_res_amt  = amount;
        g_ranch_res_seq++;
        g_credits += amount;                 /* 返还金币（含本金） */
    }

    /* 恢复进场前的钓场与标点（存档的 g_spot 不动，纯粹的临时覆盖）。 */
    if (g_ranch_prev_spot >= 0 && g_ranch_prev_spot < SPOT_COUNT) {
        g_spot = (spot_t)g_ranch_prev_spot;
        g_subspot = fishing_first_subspot(g_spot);
    }
}
bool fishing_ranch_active(void) { return g_ranch_on; }
void fishing_ranch_result(int *kind, int *amount, int *seq) {
    if (kind)  *kind  = g_ranch_res_kind;
    if (amount)*amount = g_ranch_res_amt;
    if (seq)   *seq   = g_ranch_res_seq;
}

void fishing_fx_start(fx_event_t fx, int now_ms, int duration_ms) {
    g_fx = fx;
    g_fx_end_ms = now_ms + (duration_ms > 0 ? duration_ms : 150000);
    /* 洄游：从本场可出现的鱼里随机指定一种 */
    g_fx_species = -1;
    if (fx == FX_MIGRATE) {
        uint32_t bit = 1u << (unsigned)g_spot;
        int pool[FISH_SPECIES_COUNT], n = 0;
        for (int i = 0; i < FISH_SPECIES_COUNT; ++i)
            if (SPECIES[i].spot_mask & bit) pool[n++] = i;
        if (n > 0) g_fx_species = pool[rng_range(n)];
    }
}
void fishing_fx_end(void) { g_fx = FX_NONE; g_fx_end_ms = 0; g_fx_species = -1; }
fx_event_t fishing_fx_current(void) { return g_fx; }
int fishing_fx_left_ms(int now_ms) {
    if (g_fx == FX_NONE) return 0;
    int left = g_fx_end_ms - now_ms;
    return left > 0 ? left : 0;
}

int fishing_rod_attr_level(int rod, int attr) {
    if (rod < 0 || rod >= FISH_ROD_COUNT || attr < 0 || attr >= ROD_ATTR_COUNT) return 0;
    return g_rod_lv[rod][attr];
}
int fishing_rod_attr_cost(int cur_level) {
    if (cur_level >= ROD_ATTR_MAX_LEVEL) return 0;
    return 200 * (cur_level + 1);   /* 200/400/600/800/1000 */
}
bool fishing_rod_attr_upgrade(int rod, int attr) {
    if (rod < 0 || rod >= FISH_ROD_COUNT || attr < 0 || attr >= ROD_ATTR_COUNT) return false;
    int lv = g_rod_lv[rod][attr];
    if (lv >= ROD_ATTR_MAX_LEVEL) return false;
    int cost = fishing_rod_attr_cost(lv);
    if (!fishing_spend_credits(cost)) return false;
    g_rod_lv[rod][attr] = (uint8_t)(lv + 1);
    return true;
}

void fishing_ghost_get(int *out_count, int *out_weight) {
    if (out_count)  *out_count  = g_ghost_count;
    if (out_weight) *out_weight = g_ghost_weight;
}
void fishing_ghost_submit(int count, int weight) {
    /* 先比数量，数量相同比总重 */
    if (count > g_ghost_count || (count == g_ghost_count && weight > g_ghost_weight)) {
        g_ghost_count = count;
        g_ghost_weight = weight;
    }
}

/* 存档尾段 v4：积分(i32) + 竿属性(4*4 u8) + 幽灵(count i32 + weight i32)
 *            + 牧场标志(u8) + 牧场剩余(i32) —— 共 4+16+8+1+4 = 33 字节 */
#define META_TAIL_BYTES 33

int fishing_save_size(void) {
    return SAVE_HDR + FISHING_CODEX_CAP * (1 + 1 + 2 + 2 + 4 + 1) + META_TAIL_BYTES;
}

int fishing_save_serialize(uint8_t *buf, int cap) {
    int need = fishing_save_size();
    if (!buf || cap < need) return 0;
    int p = 0;
    buf[p++] = (uint8_t)(FISHING_SAVE_MAGIC & 0xFF);
    buf[p++] = (uint8_t)((FISHING_SAVE_MAGIC >> 8) & 0xFF);
    buf[p++] = (uint8_t)((FISHING_SAVE_MAGIC >> 16) & 0xFF);
    buf[p++] = (uint8_t)((FISHING_SAVE_MAGIC >> 24) & 0xFF);
    buf[p++] = (uint8_t)(FISHING_SCHEMA_VER & 0xFF);
    buf[p++] = (uint8_t)((FISHING_SCHEMA_VER >> 8) & 0xFF);
    buf[p++] = (uint8_t)(FISHING_CONTENT_VER & 0xFF);
    buf[p++] = (uint8_t)((FISHING_CONTENT_VER >> 8) & 0xFF);
    uint32_t feat = FISHING_SUPPORTED_FEATURES;
    buf[p++] = (uint8_t)(feat & 0xFF);
    buf[p++] = (uint8_t)((feat >> 8) & 0xFF);
    buf[p++] = (uint8_t)((feat >> 16) & 0xFF);
    buf[p++] = (uint8_t)((feat >> 24) & 0xFF);
    int32_t hs = (int32_t)g_high_score;
    buf[p++] = (uint8_t)(hs & 0xFF);
    buf[p++] = (uint8_t)((hs >> 8) & 0xFF);
    buf[p++] = (uint8_t)((hs >> 16) & 0xFF);
    buf[p++] = (uint8_t)((hs >> 24) & 0xFF);
    uint32_t tc = (uint32_t)g_total_catch;
    buf[p++] = (uint8_t)(tc & 0xFF);
    buf[p++] = (uint8_t)((tc >> 8) & 0xFF);
    buf[p++] = (uint8_t)((tc >> 16) & 0xFF);
    buf[p++] = (uint8_t)((tc >> 24) & 0xFF);
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) buf[p++] = g_codex_cnt[i];
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) buf[p++] = g_codex_flags[i];
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint16_t v = g_codex_best[i];
        buf[p++] = (uint8_t)(v & 0xFF);
        buf[p++] = (uint8_t)((v >> 8) & 0xFF);
    }
    /* v4 履历：首次钓鱼日 u16 + 最大重量 u32，按 CAP 全量写，未用项为 0 */
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint16_t v = g_codex_first_day[i];
        buf[p++] = (uint8_t)(v & 0xFF);
        buf[p++] = (uint8_t)((v >> 8) & 0xFF);
    }
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint32_t v = g_codex_best_wgt[i];
        buf[p++] = (uint8_t)(v & 0xFF);
        buf[p++] = (uint8_t)((v >> 8) & 0xFF);
        buf[p++] = (uint8_t)((v >> 16) & 0xFF);
        buf[p++] = (uint8_t)((v >> 24) & 0xFF);
    }
    /* v5 首捕标点：存 id+1，0=未知；按 CAP 全量写，未用项为 0 */
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) buf[p++] = g_codex_subspot[i];

    /* v6 尾段：老存档没有这段，读出时按 0 迁移，不丢前面的进度。 */
    {
        int32_t cr = (int32_t)g_credits;
        for (int i = 0; i < 4; ++i) buf[p++] = (uint8_t)(cr >> (8 * i));
    }
    for (int r = 0; r < FISH_ROD_COUNT; ++r)
        for (int a = 0; a < ROD_ATTR_COUNT; ++a) buf[p++] = g_rod_lv[r][a];
    {
        int32_t gc = (int32_t)g_ghost_count;
        for (int i = 0; i < 4; ++i) buf[p++] = (uint8_t)(gc >> (8 * i));
        int32_t gw = (int32_t)g_ghost_weight;
        for (int i = 0; i < 4; ++i) buf[p++] = (uint8_t)(gw >> (8 * i));
    }
    buf[p++] = g_ranch_on ? 1 : 0;
    {
        /* 存剩余秒数（不是绝对时刻——绝对时刻跨重启会失效） */
        int32_t left = g_ranch_on ? (g_ranch_end_ms - g_last_tick_ms) / 1000 : 0;
        if (left < 0) left = 0;
        for (int i = 0; i < 4; ++i) buf[p++] = (uint8_t)(left >> (8 * i));
    }
    return p;
}

int fishing_save_apply(const uint8_t *buf, int len) {
    if (!buf) return -2;
    if (len < SAVE_HDR) return -2;
    int p = 0;
    uint32_t magic = 0;
    for (int i = 0; i < 4; ++i) magic |= ((uint32_t)buf[p++]) << (8 * i);
    if (magic != FISHING_SAVE_MAGIC) return -1;
    uint16_t schema = (uint16_t)(buf[p] | (buf[p + 1] << 8)); p += 2;
    /* content_ver 目前只用于展示/统计，不触发迁移 */
    p += 2;
    p += 4;   /* features 预留给未来按能力位裁剪 */
    if (schema > FISHING_SCHEMA_VER) return -1;   /* 来自更新的版本，不敢瞎读 */

    int32_t hs = 0;
    for (int i = 0; i < 4; ++i) hs |= ((int32_t)buf[p++]) << (8 * i);
    uint32_t tc = 0;
    for (int i = 0; i < 4; ++i) tc |= ((uint32_t)buf[p++]) << (8 * i);

    g_high_score = (int)hs;
    g_total_catch = (int)tc;
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) g_codex_cnt[i]   = (p < len) ? buf[p++] : 0;
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) g_codex_flags[i] = (p < len) ? buf[p++] : 0;
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint16_t v = 0;
        if (p + 1 < len) { v = (uint16_t)(buf[p] | (buf[p + 1] << 8)); p += 2; }
        g_codex_best[i] = v;
    }
    /* v4 履历字段：老存档（schema 1）没有这两组，或数据被截断 -> 填 0（显示"很久以前/未记录"）。
     * ID 不重排、遍历按 CAP，所以直接顺序读即可，不用关心实际鱼种数。 */
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint16_t v = 0;
        if (p + 1 < len) { v = (uint16_t)(buf[p] | (buf[p + 1] << 8)); p += 2; }
        g_codex_first_day[i] = v;
    }
    for (int i = 0; i < FISHING_CODEX_CAP; ++i) {
        uint32_t v = 0;
        if (p + 3 < len) {
            v = (uint32_t)buf[p] | ((uint32_t)buf[p + 1] << 8) |
                ((uint32_t)buf[p + 2] << 16) | ((uint32_t)buf[p + 3] << 24);
            p += 4;
        }
        g_codex_best_wgt[i] = v;
    }
    /* v5 首捕标点：schema 2 老存档没有这一组，缺数据填 0（显示"很久以前"）。
     * ID 顺序未变、按 CAP 读，所以老档迁移不需要知道当时只有 24 种鱼。 */
    for (int i = 0; i < FISHING_CODEX_CAP; ++i)
        g_codex_subspot[i] = (p < len) ? buf[p++] : 0;

    /* v6 尾段：缺数据一律按 0（老档迁移），不 return 错误。 */
    {
        int32_t cr = 0;
        for (int i = 0; i < 4; ++i) { if (p < len) cr |= ((int32_t)buf[p++]) << (8 * i); }
        g_credits = (int)cr;
    }
    for (int r = 0; r < FISH_ROD_COUNT; ++r)
        for (int a = 0; a < ROD_ATTR_COUNT; ++a) {
            uint8_t lv = (p < len) ? buf[p++] : 0;
            g_rod_lv[r][a] = (lv <= ROD_ATTR_MAX_LEVEL) ? lv : 0;
        }
    {
        int32_t gc = 0, gw = 0;
        for (int i = 0; i < 4; ++i) { if (p < len) gc |= ((int32_t)buf[p++]) << (8 * i); }
        for (int i = 0; i < 4; ++i) { if (p < len) gw |= ((int32_t)buf[p++]) << (8 * i); }
        g_ghost_count = gc > 0 ? gc : 0;
        g_ghost_weight = gw > 0 ? gw : 0;
    }
    g_ranch_on = (p < len && buf[p++] == 1);
    {
        int32_t left = 0;
        for (int i = 0; i < 4; ++i) { if (p < len) left |= ((int32_t)buf[p++]) << (8 * i); }
        if (g_ranch_on && left > 0) g_ranch_end_ms = g_last_tick_ms + left * 1000;
        else { g_ranch_on = false; g_ranch_end_ms = 0; }
    }
    /* 迁移返回 1 = 老版本已升级；新字段缺数据按 0 处理，不丢老玩家任何进度 */
    return (schema < FISHING_SCHEMA_VER) ? 1 : 0;
}
