/* spm_state.h — 《十八平米》纯逻辑状态机（与灰盒 _graybox_main.js 同源）。
 *
 * 设计约束（对齐仓库铁律）：
 *  - 全部 POD，无指针、无动态分配、无浮点，可整体 memcpy 进 NVS blob。
 *  - flags 用位掩码代替 JS 的字符串键；ties 用固定下标数组代替字典。
 *  - 本文件不依赖 ESP-IDF / LVGL，可在 host 上编译做规则测试。
 * 玩法字段与任务书 v1.1：白天三种活儿、六池事件、now/later 后果、
 *   每 7 夜房租、喂猫、猫饿走/欠租搬走/交满站住三结局、资金门槛。
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 配置常量 ---------- */
#define SPM_START_MONEY      320
#define SPM_START_ENERGY     5
#define SPM_DAILY_COST       60
#define SPM_NIGHT_ENERGY     1
#define SPM_MONEY_LOW        80
#define SPM_RELIEF_MONEY     150
#define SPM_CAT_WAKE_ENERGY  2
#define SPM_RENT_AMOUNT      500
#define SPM_RENT_EVERY       7
#define SPM_FEED_COST        30
#define SPM_PRIVATE_ENERGY   2
#define SPM_CAT_WELL_MIN     0
#define SPM_RENT_OWED_LIMIT  3
#define SPM_RENT_PAID_WIN    4

#define SPM_MAX_EVENTS_PER_NIGHT 2
#define SPM_MAX_PENDING      16
#define SPM_MAX_DIARY        64
#define SPM_MAX_LEDGER       32
#define SPM_MAX_HISTORY      48
#define SPM_MAX_DIVE         3

/* ---------- flags 位掩码 ---------- */
enum {
    SPM_F_KANG_RENT   = 1u << 0,  /* 扛着房租 */
    SPM_F_MOVE_COUNT  = 1u << 1,  /* 搬家倒计时 */
    SPM_F_LEAK_DEBT   = 1u << 2,  /* 漏水欠账 */
    SPM_F_XIU_PIPE    = 1u << 3,  /* 修过水管 */
    SPM_F_JIE_WATER   = 1u << 4,  /* 接了水 */
    SPM_F_KUIQIAN     = 1u << 5,  /* 亏欠 */
    SPM_F_FAMILY_CAME = 1u << 6,  /* 家里人来过 */
    SPM_F_SUAN_ACCOUNT= 1u << 7,  /* 算过账 */
    SPM_F_SIDEJOB     = 1u << 8,  /* 接过私活 */
    SPM_F_COURSE      = 1u << 9,  /* 学过一门 */
    SPM_F_CHANCE_LEFT = 1u << 10, /* 机会还在 */
    SPM_F_COURSE_NOTE = 1u << 11, /* 课程记下了 */
    SPM_F_OWE_MEAL    = 1u << 12, /* 欠一顿饭 */
    SPM_F_LENT_MONEY  = 1u << 13, /* 借出去一笔 */
    SPM_F_CAT_SICK    = 1u << 14, /* 猫看过病 */
    SPM_F_SOFA_CLOTH  = 1u << 15, /* 挡了沙发 */
    SPM_F_FED_TODAY   = 1u << 16, /* 今天喂了猫 */
    SPM_F_FED_EVER    = 1u << 17, /* 喂过猫 */
    SPM_F_OWE_SELF    = 1u << 18, /* 欠自己一次 */
    SPM_F_CAT_STAY    = 1u << 19, /* 猫赖着不走 */
    SPM_F_SETTLED_SEEN= 1u << 20, /* 站住结局看过 */
    SPM_F_OWE_RENT    = 1u << 21  /* 欠着房租 */
};

/* ---------- 关系下标 ---------- */
enum { SPM_T_LANDLORD=0, SPM_T_MA, SPM_T_PA, SPM_T_FAMILY, SPM_T_FRIEND, SPM_T_COLLEAGUE, SPM_T_CAT, SPM_T_COUNT };

/* ---------- 事件池 ---------- */
enum { SPM_POOL_LANDLORD=0, SPM_POOL_FAMILY, SPM_POOL_BODY, SPM_POOL_CHANCE, SPM_POOL_FRIEND, SPM_POOL_CAT, SPM_POOL_COUNT };

/* ---------- 结局 id ---------- */
enum { SPM_END_NONE=0, SPM_END_CAT_LEFT, SPM_END_MOVED_OUT, SPM_END_SETTLED };

/* ---------- 白天活儿 ---------- */
enum { SPM_WORK_ODD=0, SPM_WORK_PRIVATE, SPM_WORK_REST };

/* 效果：一次选择对状态的改动 */
typedef struct {
    int16_t money;                 /* 正=收入，负=开销 */
    int8_t  energy;
    uint32_t flags_set;            /* 要置位的 flag 位 */
    int8_t  ties[SPM_T_COUNT];     /* 各关系增量 */
} spm_effect_t;

/* 延迟后果条目 */
typedef struct {
    uint16_t at_night;
    uint16_t ev_id;                /* 来源事件 id */
    spm_effect_t effect;
    uint32_t flag;                 /* 到期置位的单个 flag */
    uint8_t  kind;                 /* 展示类别（0 一般 1 房东 2 猫）*/
} spm_pending_t;

/* 一个事件选项（静态表） */
typedef struct {
    const char *label;
    spm_effect_t now;
    uint16_t later_delay;          /* 0=无后果 */
    uint16_t later_eid;
    const char *later_text;
    spm_effect_t later_effect;
    uint32_t later_flag;
    const char *voice;
} spm_choice_t;

/* 一条事件（静态表） */
typedef struct {
    uint16_t id;
    uint8_t  pool;
    uint8_t  min_night;
    uint8_t  max_visited;
    uint8_t  weight;
    const char *text;
    spm_choice_t choices[3];
} spm_event_t;

/* 当前夜里抽取出来的一条事件（只存索引 + 引用） */
typedef struct {
    uint16_t eid;
    uint8_t  ev_idx;               /* EVENTS 数组下标 */
} spm_draw_t;

/* 账本一页 */
typedef struct {
    uint16_t period;
    bool     paid;
    int16_t  earned, spent, rent;
    int16_t  money_after;
    uint8_t  room_after;
} spm_ledger_t;

/* 日记一条 */
typedef struct {
    uint16_t night;
    const char *text;              /* 指向静态 voice 或内置短句 */
} spm_diary_t;

/* 完整游戏状态（POD，整体可存档） */
typedef struct {
    uint16_t night;
    int16_t  money;
    uint8_t  energy;
    uint8_t  cat_well;
    uint16_t feed_days;
    uint16_t rent_due, rent_paid, rent_owed;
    int16_t  week_earned, week_spent, week_rent;
    uint8_t  room;
    uint32_t flags;
    int8_t   ties[SPM_T_COUNT];
    uint8_t  visited[24];          /* 事件 id -> 访问次数 */

    spm_pending_t pending[SPM_MAX_PENDING];
    uint8_t  pending_n;
    spm_draw_t queue[SPM_MAX_EVENTS_PER_NIGHT];
    uint8_t  queue_n, queue_at;    /* queue_at: 当前处理到第几条 */

    spm_ledger_t ledger[SPM_MAX_LEDGER];
    uint8_t  ledger_n;
    spm_diary_t diary[SPM_MAX_DIARY];
    uint8_t  diary_n;

    bool relief_used, wake_used;
    uint8_t ending;                /* SPM_END_* */
    uint16_t rand_state;           /* 确定性 RNG 状态 */
} spm_state_t;

/* 一次动作的结果摘要（给 UI 做反馈） */
typedef struct {
    bool ok;
    int16_t money_delta;
    int8_t  energy_delta;
    uint8_t result_kind;           /* 0 一般 1 后果回来 2 交租 3 欠租 4 结局 */
    uint8_t ending;
} spm_result_t;

/* ---------- API ---------- */
void    spm_init(spm_state_t *st, uint16_t seed);
void    spm_apply(spm_state_t *st, const spm_effect_t *eff);
bool    spm_can_afford(const spm_state_t *st, const spm_effect_t *eff);
bool    spm_can_private(const spm_state_t *st);

bool    spm_day_work(spm_state_t *st, int kind, spm_result_t *out);
bool    spm_feed_cat(spm_state_t *st, spm_result_t *out);

void    spm_draw_events(spm_state_t *st);
bool    spm_choose(spm_state_t *st, int choice_idx, spm_result_t *out);
const spm_event_t *spm_current_event(const spm_state_t *st);
bool    spm_can_choice(const spm_state_t *st, int choice_idx);

bool    spm_finish_night(spm_state_t *st, spm_result_t *out);
int     spm_rent_nights_left(const spm_state_t *st);

int     spm_warn_cat(const spm_state_t *st);   /* 0 无 1 warn 2 last */
int     spm_warn_rent(const spm_state_t *st);

uint32_t spm_rand(spm_state_t *st);            /* 状态内确定性 RNG */

#ifdef __cplusplus
}
#endif
