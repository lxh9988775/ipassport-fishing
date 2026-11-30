/* spm_state.c — 《十八平米》纯逻辑状态机实现（与灰盒 _graybox_main.js 同源）。
 * 不依赖 ESP-IDF / LVGL，可在 host 上编译做规则测试。
 */
#include "spm_state.h"
#include <string.h>

/* ---------- 静态事件表（18 条，与灰盒 EVENTS 一一对应） ---------- */
/* 效果宏：money, energy, flags, ties(7) */
#define E0  { 0, 0, 0, { 0,0,0,0,0,0,0 } }

static const spm_event_t EVENTS[] = {
/* 0 landlord_rent */
{ 0, SPM_POOL_LANDLORD, 3, 1, 12, "下月涨两百，你要么现在答应，要么月底搬。", {
  { "答应 · 钱-200", {-200,0,SPM_F_KANG_RENT,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"答应了。屋还是那间屋，账本厚了一页。" },
  { "谈一谈 · 心力-2", {0,-2,0,{1,0,0,0,0,0,0}}, 2,0,"房东又来了。",{-200,0,0,{0,0,0,0,0,0,0}},SPM_F_MOVE_COUNT,"话说到一半，自己先累了。" },
  { "拖到月底", E0, 3,0,"月底了，纸箱立在墙角。",E0,SPM_F_MOVE_COUNT,"没答应。纸箱还没买，心里已经摆好位置。" }
}},
/* 1 landlord_pipe */
{ 1, SPM_POOL_LANDLORD, 2, 1, 9, "水管漏了一夜。房东说，修理费一人一半。", {
  { "认了 · 钱-90", {-90,0,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"地上那圈水，擦干还是会想起来的。" },
  { "自己拧 · 心力-2", {0,-2,SPM_F_XIU_PIPE,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"拧好了。手指拧得发酸，倒也没什么。" },
  { "先拖着", E0, 2,0,"水渗到了楼下，房东在门口等你说句话。",{-120,0,0,{0,0,0,0,0,0,0}},SPM_F_LEAK_DEBT,"拖着。水声一夜比一夜清楚。" }
}},
/* 2 landlord_notice */
{ 2, SPM_POOL_LANDLORD, 1, 2, 7, "楼道贴了通知，下周三白天停水。", {
  { "今晚接一盆", {0,-1,SPM_F_JIE_WATER,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"盆接满了，够明天用。" },
  { "不管它", E0, 0,0,0,E0,0,"不管。到时候再说。" },
  { "问房东借桶", {0,0,0,{1,0,0,0,0,0,0}}, 2,0,"房东把桶放在门口，没说话。",E0,0,"借到了桶。人情也是要还的。" }
}},
/* 3 family_transfer */
{ 3, SPM_POOL_FAMILY, 2, 2, 11, "妈又发来那条转账链接，你盯着看了很久。", {
  { "收下 · 钱+300", {300,0,SPM_F_KUIQIAN,{0,-1,0,0,0,0,0}}, 0,0,0,E0,0,"钱到了。那条消息还在上面，没回。" },
  { "退回 · 心力-1", {0,-1,0,{0,1,0,0,0,0,0}}, 0,0,0,E0,0,"退了回去。过了一会儿，她说好。" },
  { "只回一句吃了", {0,0,0,{0,1,0,0,0,0,0}}, 0,0,0,E0,0,"打了两个字，又看了眼那条链接。" }
}},
/* 4 family_call */
{ 4, SPM_POOL_FAMILY, 1, 2, 8, "爸打电话问你那边冷不冷。你还没说出口，就先说挺好。", {
  { "多聊一会儿", {0,-1,0,{0,0,1,0,0,0,0}}, 0,0,0,E0,0,"聊到没话说，才挂掉。" },
  { "说忙", {0,0,0,{0,0,-1,0,0,0,0}}, 2,0,"爸又打来一次，你没接。",E0,0,"说了忙。其实也没忙到那一步。" },
  { "只听他说", {0,-1,0,{0,0,1,0,0,0,0}}, 0,0,0,E0,0,"听他讲了一路天气。" }
}},
/* 5 family_visit */
{ 5, SPM_POOL_FAMILY, 6, 1, 8, "家里说有人进城，想来看看你。", {
  { "让她来 · 钱-80", {-80,-2,SPM_F_FAMILY_CAME,{0,0,0,2,0,0,0}}, 0,0,0,E0,0,"她把屋子看了一圈，说挺好。" },
  { "说过阵子", E0, 3,0,"家里又问了一遍，什么时候方便。",E0,0,"说过阵子。阵子还没定。" },
  { "说不用了", {0,0,0,{0,0,0,-1,0,0,0}}, 0,0,0,E0,0,"说完就后悔了，但没改口。" }
}},
/* 6 body_cough */
{ 6, SPM_POOL_BODY, 2, 2, 9, "咳了两天，半夜醒来喉咙还是干的。", {
  { "买药 · 钱-60", {-60,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"药在桌上，水杯空了。" },
  { "硬扛", {0,-1,0,{0,0,0,0,0,0,0}}, 2,0,"咳嗽没好，第三天更沉了。",{0,-1,0,{0,0,0,0,0,0,0}},0,"扛了一夜。夜还长。" },
  { "先睡", {0,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"睡了。醒来还咳，但轻了些。" }
}},
/* 7 body_eye */
{ 7, SPM_POOL_BODY, 1, 2, 7, "盯着屏幕久了，眼前发花。桌上的水杯空着。", {
  { "站起来走走", {0,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"走到窗边，外面的灯还亮着。" },
  { "接着干", {0,-2,0,{0,0,0,0,0,0,0}}, 2,0,"眼睛还是花，看字要凑近一点。",{0,-1,0,{0,0,0,0,0,0,0}},0,"接着干。字有点重影。" },
  { "倒杯水", {0,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"水凉的，喝下去倒是清醒。" }
}},
/* 8 body_sleep */
{ 8, SPM_POOL_BODY, 4, 2, 8, "躺下了，脑子里还在算下个月的账。", {
  { "不算了", {0,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"账没有算完，但先放下了。" },
  { "算清楚", {0,-2,SPM_F_SUAN_ACCOUNT,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"算清楚了。数字还是那些数字。" },
  { "摸摸猫", {0,1,0,{0,0,0,0,0,0,1}}, 0,0,0,E0,0,"猫的毛是热的。" }
}},
/* 9 chance_sidejob */
{ 9, SPM_POOL_CHANCE, 3, 2, 10, "以前同事发来一句话：这边缺个短期帮忙的，做不做？", {
  { "接 · 钱+220", {220,-3,SPM_F_SIDEJOB,{0,0,0,0,0,1,0}}, 0,0,0,E0,0,"活接了。灯要亮到很晚。" },
  { "问问细节", {0,-1,0,{0,0,0,0,0,1,0}}, 2,0,"那边回话了，还是缺人。",E0,SPM_F_CHANCE_LEFT,"问完没马上答，话留在那儿。" },
  { "先不了", E0, 0,0,0,E0,0,"回了句先不了。过会儿又看了一眼。" }
}},
/* 10 chance_course */
{ 10, SPM_POOL_CHANCE, 5, 1, 7, "楼下贴了张课表，晚上两小时，学完能多接一类活。", {
  { "报名 · 钱-180", {-180,-1,SPM_F_COURSE,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"报了名。晚上又要少两小时。" },
  { "抄下时间", E0, 3,0,"课表还在墙上，日子已经过去三天。",E0,SPM_F_COURSE_NOTE,"抄在手机里，没说一定去。" },
  { "走过去", E0, 0,0,0,E0,0,"看了一眼，走过去了。" }
}},
/* 11 chance_nightshift */
{ 11, SPM_POOL_CHANCE, 4, 2, 8, "常去那家店贴了招工，问你还干不干晚班。", {
  { "干 · 钱+160", {160,-2,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"晚班到十一点，回来猫还醒着。" },
  { "不干", {0,1,0,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"说不干。走出门的时候松了口气。" },
  { "先问问班次", E0, 2,0,"店家把班次发来了，还没回。",E0,0,"问了班次，没说去不去。" }
}},
/* 12 friend_borrow */
{ 12, SPM_POOL_FRIEND, 3, 2, 10, "朋友发来一句「在吗」，后面跟着半句话，又撤回了。", {
  { "问回去", {0,-1,0,{0,0,0,0,1,0,0}}, 2,0,"他还是那句话，没说原因。",E0,0,"问回去了。那边没马上答。" },
  { "装没看见", {0,0,0,{0,0,0,0,-1,0,0}}, 0,0,0,E0,0,"手机扣在桌上。过一会儿又翻过来。" },
  { "先转一笔 · 钱-100", {-100,0,SPM_F_LENT_MONEY,{0,0,0,0,2,0,0}}, 0,0,0,E0,0,"转了钱。那半句话始终没再说。" }
}},
/* 13 friend_return */
{ 13, SPM_POOL_FRIEND, 6, 1, 8, "上次帮你搬家那人，今天路过你楼下。", {
  { "请他上来 · 钱-40", {-40,-1,0,{0,0,0,0,2,0,0}}, 0,0,0,E0,0,"两个人坐在地上吃了盒饭。" },
  { "说改天", E0, 2,0,"「改天」到了，他没再提。",E0,SPM_F_OWE_MEAL,"说了改天。改天是哪天，没讲。" },
  { "下楼见一面", {0,-1,0,{0,0,0,0,1,0,0}}, 0,0,0,E0,0,"在楼下站了十分钟，说了几句闲话。" }
}},
/* 14 friend_party */
{ 14, SPM_POOL_FRIEND, 5, 2, 8, "群里有人喊聚餐，你看了眼钱包。", {
  { "去 · 钱-120", {-120,-1,0,{0,0,0,0,2,0,0}}, 0,0,0,E0,0,"回来的时候，鞋底沾了点酒。" },
  { "不去", E0, 0,0,0,E0,0,"回了个「你们去吧」，把手机放下了。" },
  { "只去坐坐 · 钱-30", {-30,0,0,{0,0,0,0,1,0,0}}, 0,0,0,E0,0,"坐了一会儿，提前走了。" }
}},
/* 15 cat_sick */
{ 15, SPM_POOL_CAT, 4, 1, 10, "猫没吃完饭，蜷在窝里不动。", {
  { "带去看 · 钱-180", {-180,-1,SPM_F_CAT_SICK,{0,0,0,0,0,0,2}}, 0,0,0,E0,0,"回来路上，它一直趴在怀里。" },
  { "守着它", {0,-2,0,{0,0,0,0,0,0,1}}, 1,0,"猫还是没吃东西。",{0,-1,0,{0,0,0,0,0,0,0}},0,"守到它翻了个身，才敢睡。" },
  { "摸摸它", {0,1,0,{0,0,0,0,0,0,1}}, 0,0,0,E0,0,"它蹭了蹭手，还是没吃。" }
}},
/* 16 cat_scratch */
{ 16, SPM_POOL_CAT, 2, 1, 7, "沙发角被抓出一道口子，猫蹲在旁边看着你。", {
  { "挡一块布 · 钱-30", {-30,0,SPM_F_SOFA_CLOTH,{0,0,0,0,0,0,0}}, 0,0,0,E0,0,"布盖上了。它又抓了另一角。" },
  { "不管它", E0, 0,0,0,E0,0,"看了一眼，没说什么。" },
  { "抱起来", {0,1,0,{0,0,0,0,0,0,1}}, 0,0,0,E0,0,"抱了一下，它不挣。" }
}},
/* 17 cat_window */
{ 17, SPM_POOL_CAT, 1, 2, 8, "夜里它一直蹲在窗边，盯着外面的灯。", {
  { "陪它坐会儿", {0,1,0,{0,0,0,0,0,0,1}}, 0,0,0,E0,0,"两个人看了会儿窗外，谁也没说话。" },
  { "关窗", E0, 0,0,0,E0,0,"关了窗。它跳上椅子，换了个位置看。" },
  { "叫它回来", {0,-1,0,{0,0,0,0,0,0,1}}, 0,0,0,E0,0,"叫了两声，它回头看了我一眼。" }
}}
};

#define EVENT_N (sizeof(EVENTS)/sizeof(EVENTS[0]))

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint32_t spm_rand(spm_state_t *st) {
    uint32_t s = st->rand_state ? st->rand_state : 1u;
    s += 0x6D2B79F5u;
    uint32_t t = s;
    t = (t ^ (t >> 15)) * (t | 1);
    t ^= t + (t ^ (t >> 7)) * (t | 61);
    st->rand_state = s;
    return (t ^ (t >> 14)) >> 0; /* 保留 32 位，用取模时再决定范围 */
}

void spm_init(spm_state_t *st, uint16_t seed) {
    memset(st, 0, sizeof(*st));
    st->night = 1;
    st->money = SPM_START_MONEY;
    st->energy = SPM_START_ENERGY;
    st->cat_well = 3;
    st->rent_due = SPM_RENT_EVERY;
    st->rand_state = seed ? seed : 0x9E37u;
}

void spm_apply(spm_state_t *st, const spm_effect_t *eff) {
    if (!eff) return;
    if (eff->money) {
        st->money = (int16_t)clampi(st->money + eff->money, 0, 9999);
        if (eff->money > 0) st->week_earned += eff->money;
        else st->week_spent += -eff->money;
    }
    if (eff->energy) st->energy = (uint8_t)clampi(st->energy + eff->energy, 0, 5);
    if (eff->flags_set) st->flags |= eff->flags_set;
    for (int i = 0; i < SPM_T_COUNT; i++) {
        if (eff->ties[i]) st->ties[i] = (int8_t)clampi(st->ties[i] + eff->ties[i], -9, 9);
    }
}

bool spm_can_afford(const spm_state_t *st, const spm_effect_t *eff) {
    if (!eff || eff->money >= 0) return true;
    return st->money + eff->money >= 0;
}

bool spm_can_private(const spm_state_t *st) {
    if (st->energy < SPM_PRIVATE_ENERGY) return false;
    for (int i = 0; i < SPM_T_COUNT; i++) {
        if (i != SPM_T_CAT && st->ties[i] > 0) return true;
    }
    return false;
}

bool spm_day_work(spm_state_t *st, int kind, spm_result_t *out) {
    spm_effect_t eff = E0;
    if (kind == SPM_WORK_ODD)        { eff.money = 120; eff.energy = -2; }
    else if (kind == SPM_WORK_PRIVATE) { if (!spm_can_private(st)) { if (out) { memset(out,0,sizeof(*out)); } return false; } eff.money = 220; eff.energy = -3; }
    else if (kind == SPM_WORK_REST)  { eff.energy = 2; }
    else { if (out) memset(out,0,sizeof(*out)); return false; }
    spm_apply(st, &eff);
    if (out) { memset(out,0,sizeof(*out)); out->ok=true; out->money_delta=eff.money; out->energy_delta=eff.energy; }
    return true;
}

bool spm_feed_cat(spm_state_t *st, spm_result_t *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (st->money < SPM_FEED_COST) return false;
    spm_effect_t eff = E0; eff.money = -SPM_FEED_COST; eff.ties[SPM_T_CAT] = 1;
    spm_apply(st, &eff);
    st->cat_well = (uint8_t)clampi(st->cat_well + 1, 0, 5);
    st->feed_days++;
    st->flags |= SPM_F_FED_EVER | SPM_F_FED_TODAY;
    if (out) { out->ok=true; out->money_delta=-SPM_FEED_COST; }
    return true;
}

static int pool_weight(int pool, const spm_state_t *st) {
    int w = 10;
    if (st->money < 160 && (pool==SPM_POOL_LANDLORD || pool==SPM_POOL_CHANCE)) w += 14;
    if (st->energy <= 2 && (pool==SPM_POOL_BODY || pool==SPM_POOL_CAT)) w += 14;
    int debt = ((st->flags&SPM_F_KUIQIAN)?1:0)+((st->flags&SPM_F_LEAK_DEBT)?1:0)+((st->flags&SPM_F_OWE_MEAL)?1:0)+((st->flags&SPM_F_LENT_MONEY)?1:0);
    if (debt > 0 && (pool==SPM_POOL_FRIEND || pool==SPM_POOL_FAMILY)) w += 12;
    if (st->ties[SPM_T_CAT] >= 2 && pool==SPM_POOL_CAT) w += 4;
    return w;
}

static int pick_weighted(spm_state_t *st, const int *items, int *weights, int n) {
    int total = 0;
    for (int i=0;i<n;i++) total += weights[i];
    if (total<=0) return items[(spm_rand(st) % (uint32_t)n)];
    uint32_t t = spm_rand(st) % (uint32_t)total;
    for (int i=0;i<n;i++) { if ((int)t < weights[i]) return items[i]; t -= weights[i]; }
    return items[n-1];
}

static bool eligible(const spm_event_t *ev, const spm_state_t *st) {
    if (st->night < ev->min_night) return false;
    if (st->visited[ev->id] >= ev->max_visited) return false;
    return true;
}

void spm_draw_events(spm_state_t *st) {
    int count = st->night <= 3 ? 1 : 2;
    st->queue_n = 0; st->queue_at = 0;
    int used[24]; memset(used,0,sizeof(used));
    for (int n=0;n<count;n++) {
        int pools[SPM_POOL_COUNT], pw[SPM_POOL_COUNT];
        for (int p=0;p<SPM_POOL_COUNT;p++) { pools[p]=p; pw[p]=pool_weight(p, st); }
        int pool = pick_weighted(st, pools, pw, SPM_POOL_COUNT);
        int cand[24], cw[24], cn=0;
        for (size_t i=0;i<EVENT_N;i++) {
            if (EVENTS[i].pool==pool && eligible(&EVENTS[i],st) && !used[EVENTS[i].id]) { cand[cn]=(int)i; cw[cn]=EVENTS[i].weight; cn++; }
        }
        if (!cn) {
            for (size_t i=0;i<EVENT_N;i++) {
                if (eligible(&EVENTS[i],st) && !used[EVENTS[i].id]) { cand[cn]=(int)i; cw[cn]=EVENTS[i].weight; cn++; }
            }
        }
        if (!cn) break;
        int pick = pick_weighted(st, cand, cw, cn);
        used[EVENTS[pick].id] = 1;
        st->queue[st->queue_n].eid = EVENTS[pick].id;
        st->queue[st->queue_n].ev_idx = (uint8_t)pick;
        st->queue_n++;
    }
}

const spm_event_t *spm_current_event(const spm_state_t *st) {
    if (st->queue_at >= st->queue_n) return NULL;
    return &EVENTS[st->queue[st->queue_at].ev_idx];
}

bool spm_can_choice(const spm_state_t *st, int choice_idx) {
    const spm_event_t *ev = spm_current_event(st);
    if (!ev || choice_idx<0 || choice_idx>=3) return false;
    return spm_can_afford(st, &ev->choices[choice_idx].now);
}

bool spm_choose(spm_state_t *st, int choice_idx, spm_result_t *out) {
    if (out) memset(out,0,sizeof(*out));
    const spm_event_t *ev = spm_current_event(st);
    if (!ev || choice_idx<0 || choice_idx>=3) return false;
    const spm_choice_t *ch = &ev->choices[choice_idx];
    if (!spm_can_afford(st, &ch->now)) return false; /* 资金门槛：整条不成立 */
    spm_apply(st, &ch->now);
    if (st->visited[ev->id] < 255) st->visited[ev->id]++;
    if (ch->later_delay && st->pending_n < SPM_MAX_PENDING) {
        spm_pending_t *p = &st->pending[st->pending_n++];
        memset(p,0,sizeof(*p));
        p->at_night = st->night + ch->later_delay;
        p->ev_id = ev->id;
        p->effect = ch->later_effect;
        p->flag = ch->later_flag;
        p->kind = (ev->pool==SPM_POOL_LANDLORD)?1:((ev->pool==SPM_POOL_CAT)?2:0);
    }
    if (out) { out->ok=true; out->money_delta=ch->now.money; out->energy_delta=ch->now.energy; }
    return true;
}

int spm_rent_nights_left(const spm_state_t *st) {
    int v = (int)st->rent_due - (int)st->night;
    return v<0?0:v;
}

static void settle_rent(spm_state_t *st, spm_result_t *out) {
    if (st->night < st->rent_due) return;
    bool can = st->money >= SPM_RENT_AMOUNT;
    if (st->ledger_n < SPM_MAX_LEDGER) {
        spm_ledger_t *rec = &st->ledger[st->ledger_n++];
        memset(rec,0,sizeof(*rec));
        rec->period = st->rent_paid + st->rent_owed + 1;
        rec->paid = can; rec->rent = SPM_RENT_AMOUNT;
        rec->earned = st->week_earned; rec->spent = st->week_spent;
        if (can) {
            spm_effect_t eff = E0; eff.money = -SPM_RENT_AMOUNT; spm_apply(st,&eff);
            st->week_rent = SPM_RENT_AMOUNT;
            st->rent_paid++; st->rent_owed = 0;
            st->room = (uint8_t)clampi(st->room+1,0,4);
            rec->room_after = st->room;
        } else {
            st->rent_owed++;
            st->flags |= SPM_F_OWE_RENT;
            st->energy = (uint8_t)clampi(st->energy-1,0,5);
        }
        rec->money_after = st->money;
    }
    st->week_earned=st->week_spent=st->week_rent=0;
    st->rent_due += SPM_RENT_EVERY;
    if (out && out->result_kind==0) out->result_kind = can?2:3;
}

static void check_ending(spm_state_t *st, spm_result_t *out) {
    uint8_t e = SPM_END_NONE;
    if (st->cat_well <= SPM_CAT_WELL_MIN) e = SPM_END_CAT_LEFT;
    else if (st->rent_owed >= SPM_RENT_OWED_LIMIT) e = SPM_END_MOVED_OUT;
    else if (st->rent_paid >= SPM_RENT_PAID_WIN && !(st->flags & SPM_F_SETTLED_SEEN)) {
        st->flags |= SPM_F_SETTLED_SEEN; e = SPM_END_SETTLED;
    }
    if (e) { st->ending = e; if (out) { out->ending=e; out->result_kind=4; } }
}

bool spm_finish_night(spm_state_t *st, spm_result_t *out) {
    if (out) memset(out,0,sizeof(*out));
    /* 今晚的日记（voice 由 UI 传入当前事件 voice；这里只记一句默认，UI 可覆盖） */
    if (st->diary_n < SPM_MAX_DIARY && (st->diary_n==0 || st->diary[st->diary_n-1].night != st->night)) {
        st->diary[st->diary_n].night = st->night;
        st->diary[st->diary_n].text = 0; /* 0=默认短句 */
        st->diary_n++;
    }
    spm_effect_t daily = E0; daily.money=-SPM_DAILY_COST; daily.energy=-SPM_NIGHT_ENERGY;
    spm_apply(st,&daily);
    /* 没喂猫的夜猫身体掉一格 */
    if (st->flags & SPM_F_FED_TODAY) st->flags &= ~SPM_F_FED_TODAY;
    else st->cat_well = (uint8_t)clampi(st->cat_well-1,0,5);
    /* 兜底：钱见底补 150（仅一次）；心力归零猫赖着不走 */
    if (st->money < SPM_MONEY_LOW && !st->relief_used) {
        st->money = (int16_t)clampi(st->money+SPM_RELIEF_MONEY,0,9999);
        st->relief_used = true; st->flags |= SPM_F_OWE_SELF;
    }
    if (st->energy <= 0) { st->energy = SPM_CAT_WAKE_ENERGY; st->wake_used = true; st->flags |= SPM_F_CAT_STAY; }
    /* 交租结算 */
    settle_rent(st, out);
    st->night++;
    /* 到期的延迟后果回来 */
    uint8_t keep=0;
    for (uint8_t i=0;i<st->pending_n;i++) {
        spm_pending_t *p=&st->pending[i];
        if (p->at_night <= st->night) {
            spm_apply(st,&p->effect);
            if (p->flag) st->flags |= p->flag;
            if (out) out->result_kind = 1; /* 后果回来（若后面交租会覆盖） */
        } else { st->pending[keep++]=*p; }
    }
    st->pending_n = keep;
    spm_draw_events(st);
    check_ending(st, out);
    return true;
}

int spm_warn_cat(const spm_state_t *st) {
    if (st->cat_well <= SPM_CAT_WELL_MIN) return 2;
    if (st->cat_well <= 1) return 1;
    return 0;
}

int spm_warn_rent(const spm_state_t *st) {
    if (st->rent_owed >= SPM_RENT_OWED_LIMIT) return 2;
    if (st->rent_owed >= SPM_RENT_OWED_LIMIT-1) return 1;
    return 0;
}
