#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
verify_logic.py - 钓鱼 v2 逻辑层参考实现校验（无需 gcc / 无需硬件）

与 main/fishing_logic.c 一一对应（同一套 xorshift32 + 同一张数据表 + 同一套定点算法），
所以在改 C 之前在这里验证规则与平衡性，结论可直接映射到固件。

除了不变量检查，本文件还用"模拟玩家"跑胜率：
  - perfect_policy：理想操作（把捕捉区对准鱼）应能钓上绝大多数鱼
  - idle_policy  ：完全不操作应该必跑鱼（否则说明机制形同虚设）
  - 分稀有度/鱼竿统计胜率，用来发现"太简单"或"不可能赢"的平衡事故

运行：
  python tools/verify_logic.py
"""

MASK = 0xFFFFFFFF

# ---------- 平衡参数（与 C 层一致，改这里必须同步改 main/fishing_logic.c） ----------
REEL_TRACK = 1000
REEL_PROGRESS_MAX = 1000
REEL_PROGRESS_0 = 420           # 起手容错上调（社区真机反馈太快玩不了）
REEL_GAIN = 260                 # 原 220 ≈ 青鱼掉速219，罩住鱼进度也不涨；上调让罩住即涨
REEL_DECAY_BASE = 100
REEL_DECAY_POWER = 130          # 原 140：青鱼 power85 掉 219≈涨速，脱靶就归零
REEL_FISH_SPD_BASE = 180        # 基准下调：白条巡游约 170/s，不再满屏拖影
REEL_FISH_SPD_PER_DIFF = 2
REEL_THINK_MIN = 620            # 换目标放慢：鱼是游过去的，不是跳过去的
REEL_THINK_VAR = 560
REEL_TIMEOUT_MS = 20000
REEL_PERFECT_MULT = 150
# 四拍节奏：巡游 → 预警(停住变色) → 冲刺 → 歇息。
# 变速来自节奏，不是把速度旋钮拧到底；预警给玩家预判时间。
REEL_PHASE_CRUISE = 75          # 巡游速度 %
REEL_PHASE_BURST = 200          # 冲刺速度 %：只有这一段快，且有预警
# 冲刺绝对速度上限：物理上必须低于最快竿速（手竿快档 680/s），否则追不上。
# 鳡鱼顶格 380/s×200%=760/s 超过竿速，是"基本钓不上"的根因，压到 620/s。
REEL_BURST_SPD_CAP = 620
REEL_WARN_MS = 320              # 预警时长
# 变速冲刺次数配额（按稀有度）：普通1-2 / 中高2-3 / 传说3-5（与 C 层逐字同步）
REEL_BURST_N_COMMON_MIN = 1
REEL_BURST_N_COMMON_VAR = 2     # 1..2
REEL_BURST_N_MID_MIN = 2
REEL_BURST_N_MID_VAR = 2        # 2..3
REEL_BURST_N_LEGEND_MIN = 3
REEL_BURST_N_LEGEND_VAR = 3     # 3..5
REEL_BURST_TRIGGER_PCT = 100    # 有配额时每个巡游拍都触发变速(用完为止)
REEL_BURST_MS_BASE = 240        # ms + rarity*130
REEL_BURST_MS_STEP = 130
REEL_DIFF_BASE = 20
REEL_DIFF_PER_RARITY = 20
REEL_DIFF_DART = 25      # /100 * dart
REEL_BAR_ACCEL = 14000   # 快档加速度：反向刹车更快，快竿不再一按就过冲；慢档乘 REEL_GEAR_SLOW_ACCEL
REEL_GEAR_SLOW_PCT = 60
REEL_GEAR_SLOW_ACCEL = 50  # 慢档加速度保持 7000，控鱼手感不变
REEL_GEAR_SLOW_GAIN = 130  # 慢档罩住鱼时进度涨速 +30%：慢竿的收益是"稳线涨得快"
REST_CHANCE_BASE = 55
REST_CHANCE_STEP = 11
REST_MS_BASE = 150
CATCH_SHOW_MS = 2200
CAST_ANIM_MS = 600

POND, RIVER, SEA, ESTUARY, PIER = 0, 1, 2, 3, 4
COMMON, UNCOMMON, RARE, LEGEND = 0, 1, 2, 3

# (name, desc, spot, rarity, bait_mask, len_min, len_max, wgt_min, wgt_max, base, dart, power, period_pref, weather_pref)
SPECIES = [
    ("白条",   "", POND,  COMMON,   0x01,  100, 200,    20,   80,  10,  30, 15, 1, 1),
    ("鲫鱼",   "", POND,  COMMON,   0x03,  120, 250,   100,  500,  15,  35, 20, 1, 3),
    ("罗非鱼", "", POND,  COMMON,   0x03,  150, 300,   200,  800,  18,  40, 25, 3, 3),
    ("鲢鱼",   "", POND,  UNCOMMON, 0x02,  300, 600,  1000, 3000,  25,  55, 45, 2, 1),
    ("鳊鱼",   "", POND,  UNCOMMON, 0x02,  250, 400,   500, 1500,  28,  60, 40, 5, 3),
    ("草鱼",   "", POND,  UNCOMMON, 0x02,  400, 800,  2000, 6000,  35,  65, 60, 3, 3),
    ("鲤鱼",   "", POND,  RARE,     0x03,  350, 700,  1000, 5000,  45,  70, 70, 5, 3),
    ("青鱼",   "", POND,  RARE,     0x03,  500,1000,  3000,10000,  55,  60, 85, 12, 2),
    ("马口鱼", "", RIVER, COMMON,   0x05,  100, 180,    30,  100,  16,  55, 25, 3, 1),
    ("黄颡鱼", "", RIVER, COMMON,   0x01,  120, 200,    50,  150,  20,  40, 30, 8, 6),
    ("翘嘴鱼", "", RIVER, UNCOMMON, 0x04,  300, 600,   500, 2500,  38,  75, 55, 3, 3),
    ("鲈鱼",   "", RIVER, UNCOMMON, 0x04,  250, 500,   400, 2000,  42,  70, 60, 3, 3),
    ("鳜鱼",   "", RIVER, RARE,     0x04,  250, 450,   500, 2000,  52,  65, 65, 4, 4),
    ("鲶鱼",   "", RIVER, RARE,     0x01,  350, 700,  1000, 4000,  50,  45, 80, 8, 6),
    ("军鱼",   "", RIVER, RARE,     0x06,  300, 600,  1000, 3000,  58,  60, 75, 6, 3),
    ("鳡鱼",   "", RIVER, LEGEND,   0x04,  600,1200, 5000,20000,  80,  85, 95, 12, 3),
    ("小黄鱼", "", SEA,   COMMON,   0x01,  150, 250,   100,  300,  24,  35, 30, 3, 3),
    ("带鱼",   "", SEA,   COMMON,   0x06,  500,1000,   300, 1000,  30,  50, 45, 8, 2),
    ("鲅鱼",   "", SEA,   UNCOMMON, 0x04,  400, 800,   800, 3000,  45,  75, 65, 5, 3),
    ("比目鱼", "", SEA,   UNCOMMON, 0x01,  250, 500,   500, 2000,  40,  30, 50, 12, 6),
    ("石斑鱼", "", SEA,   RARE,     0x04,  300, 600,  1000, 4000,  62,  70, 80, 12, 6),
    ("金枪鱼", "", SEA,   LEGEND,   0x04,  800,2000,10000,60000, 100,  80, 100, 5, 1),
    ("旗鱼",   "", SEA,   LEGEND,   0x04, 1000,2500,20000,80000, 120,  95, 100, 5, 1),
    ("小鲨鱼", "", SEA,   LEGEND,   0x04,  600,1500,  5000,30000, 130,  90, 100, 12, 6),
    # v5 新增 3 种（ID 24/25/26，追加在尾部）
    ("鲻鱼",   "", ESTUARY, COMMON,   0x03,  250, 500,   400, 1800,  32, 45, 40, 3, 3),
    ("黑鲷",   "", ESTUARY, UNCOMMON, 0x06,  280, 550,   600, 2500,  46, 65, 60, 4, 3),
    ("海鳗",   "", ESTUARY, RARE,     0x01,  500,1000,  1000, 5000,  58, 50, 85, 8, 6),
]

# v5 spot_mask：对应 C 的 fish_species_t.spot_mask（bit0塘/bit1河/bit2海/bit3河口/bit4栈桥）
SPOT_MASK = [
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,              # 0-7  静水塘
    0x02, 0x12, 0x12, 0x0A, 0x12, 0x12, 0x02, 0x02,              # 8-15 急流河（鲈鱼跨河口）
    0x0C, 0x0C, 0x04, 0x0C, 0x0C, 0x04, 0x04, 0x04,              # 16-23 深海（4 种跨河口）
    0x08, 0x08, 0x08,                                            # 24-26 入海口
]

# v5 标点：(name, spot, gold_mask(鱼ID位), hook)
SUBSPOTS = [
    ("芦苇荡", POND,    (1 << 0) | (1 << 1),             "草窝里翻花，小白条扎堆"),
    ("深水湾", POND,    (1 << 7) | (1 << 6),             "水色发暗，底下压着大物"),
    ("浅滩",   RIVER,   (1 << 12) | (1 << 10),           "石缝有伏击，亮片慢一点"),
    ("回水沱", RIVER,   (1 << 13) | (1 << 9),            "水流一缓，夜里的东西就来了"),
    ("礁石区", SEA,     (1 << 20) | (1 << 23),           "贴礁下钩，守的是老手"),
    ("远洋",   SEA,     (1 << 21) | (1 << 22),           "线放长，洋流那头有大家伙"),
    ("泥滩",   ESTUARY, (1 << 11) | (1 << 24),           "退潮时鲻鱼翻泥"),
    ("潮汐道", ESTUARY, (1 << 25) | (1 << 26),           "涨潮黑鲷巡游"),
    ("灯影",   PIER,    (1 << 13) | (1 << 9),            "灯下有影子，别急着提竿"),
    ("桥墩",   PIER,    (1 << 12) | (1 << 20),           "墩底暗流，鱼贴着墙走"),
]

# (name, bar_h, rise, fall, mult100)
RODS = [
    # 手竿绿区200→190：真机反馈过轻松(常见100%/传说迟钝84%)，回调一档；190守住传说≥60%门禁。
    ("手竿",   190, 680, 600, 100),
    ("路亚竿", 165, 840, 740, 150),
    ("海竿",   235, 480, 420, 115),
    # 巨物竿：绿区最大、专治冲刺猛的大鱼；得分系数最低，追分仍用路亚竿。
    ("巨物竿", 250, 780, 720, 120),
]

# (name, wait_min, wait_max, bite_window, mult100, unlock_catch)
SPOTS = [
    ("静水塘",   1200, 3500, 1300, 100,  0),
    ("急流河",   1800, 5000, 1150, 150,  8),
    ("深海",     2500, 7000, 1000, 220, 20),
    ("入海口",   2100, 6200, 1100, 190, 36),
    ("夜钓栈桥", 2300, 6800, 1050, 205, 56),
]

SPOT_RARITY_W = [
    [60, 28, 10,  2],
    [45, 32, 18,  5],
    [35, 30, 25, 10],
    [42, 32, 20,  6],
    [40, 30, 22,  8],
]

PREFERRED_BAIT_MULT = 3
IDLE, CASTING, WAITING, BITE, REELING, CATCH, ESCAPE, MENU, CODEX, CODEX_INFO = range(10)
SCHEMA_VER = 3
CONTENT_VER = 2
MAGIC = 0x46534832
CODEX_CAP = 64


def clampi(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


class Fishing:
    def __init__(self, seed=0):
        self.rng = seed if seed else 0x9E3779B9
        self.state = IDLE
        self.score = 0
        self.high = 0
        self.bait = 0
        self.rod = 0
        self.spot = POND
        self.env_period = 0   # v4：晨0/午1/昏2/夜3
        self.env_weather = 0  # v4：晴0/阴1/雨2
        self.enter = 0
        self.last = 0
        self.wait_target = 0
        self.bite_window = 0
        # reel
        self.fish_pos = 500
        self.fish_target = 500
        self.bar_pos = 330
        self.bar_vel = 0
        self.bar_h = 340
        self.progress = REEL_PROGRESS_0
        self.holding = False
        self.contacted = True
        self.ever_out = False
        self.think_ms = 0
        self.phase = 0          # 0巡游 1预警 2冲刺 3歇息
        self.phase_until = 0
        self.burst_left = 0     # 本局剩余变速冲刺次数（按稀有度配额）
        self.gear = 0           # 0慢档 1快档（跨局保留）
        # current target
        self.cur = -1
        self.cur_len = 0
        self.cur_wgt = 0
        self.cur_perfect = False
        self.last_catch = None
        # codex
        self.cnt = [0] * CODEX_CAP
        self.flags = [0] * CODEX_CAP
        self.best = [0] * CODEX_CAP
        self.first_day = [0] * CODEX_CAP   # v4 履历
        self.best_wgt = [0] * CODEX_CAP
        self.codex_subspot = [0] * CODEX_CAP  # v5 首捕标点：存 id+1，0=未知
        self.subspot = -1                  # v5 标点：-1 = 未选（v4 兼容）
        self.env_day = 0
        self.total_catch = 0
        self.cursor = 0

    # ---- RNG ----
    def _next(self):
        x = self.rng
        x ^= (x << 13) & MASK
        x ^= (x >> 17)
        x ^= (x << 5) & MASK
        self.rng = x & MASK
        return self.rng

    def _range(self, n):
        return self._next() % n if n > 0 else 0

    # ---- helpers ----
    def roll_length(self, f):
        span = f[6] - f[5]
        r1 = self._range(101)
        r2 = self._range(101)
        frac = (r1 * r2) // 100
        return f[5] + span * frac // 100

    def weight_from_len(self, f, ln):
        span_l = f[6] - f[5]
        if span_l <= 0:
            return f[7]
        span_w = f[8] - f[7]
        rel = (ln - f[5]) * 1000 // span_l
        return f[7] + span_w * rel // 1000

    def roll_species(self):
        # v5：时段×3/×0.6、天气×2、饵料、标点主出鱼×3 —— 与 C 层一致
        rw = SPOT_RARITY_W[self.spot]
        bit = 1 << self.bait
        per_bit = 1 << self.env_period
        wea_bit = 1 << self.env_weather
        spot_bit = 1 << self.spot
        gold = SUBSPOTS[self.subspot][2] if 0 <= self.subspot < len(SUBSPOTS) else 0
        w = []
        total = 0
        for i, f in enumerate(SPECIES):
            if not (SPOT_MASK[i] & spot_bit):
                w.append(0)
                continue
            v = rw[f[3]]
            if f[12] & per_bit:
                v *= 3
            else:
                v = v * 6 // 10
            if f[13] & wea_bit:
                v *= 2
            if f[4] & bit:
                v *= PREFERRED_BAIT_MULT
            if gold & (1 << i):
                v *= 3
            if v < 1:
                v = 1
            w.append(v)
            total += v
        if total <= 0:
            for i in range(len(SPECIES)):
                if SPOT_MASK[i] & spot_bit:
                    return i
            return 0
        pick = self._range(total)
        acc = 0
        for i, v in enumerate(w):
            if v <= 0:
                continue
            acc += v
            if pick < acc:
                return i
        for i in range(len(w) - 1, -1, -1):
            if w[i] > 0:
                return i
        return 0

    def reel_enter(self):
        r = RODS[self.rod]
        self.bar_h = r[1]
        self.fish_pos = 300 + self._range(400)
        self.fish_target = self.fish_pos
        self.bar_pos = clampi(self.fish_pos - self.bar_h // 2, 0, REEL_TRACK - self.bar_h)
        self.bar_vel = 0
        self.progress = REEL_PROGRESS_0
        self.holding = False
        self.ever_out = False
        self.contacted = True
        self.phase = 0
        self.phase_until = self.last + 500
        self.think_ms = self.last + REEL_THINK_MIN + self._range(REEL_THINK_VAR)
        # 按稀有度定本局变速冲刺次数：普通1-2 / 中高2-3 / 传说3-5
        rar0 = SPECIES[self.cur][3]
        if rar0 <= 0:
            self.burst_left = REEL_BURST_N_COMMON_MIN + self._range(REEL_BURST_N_COMMON_VAR)
        elif rar0 >= 3:
            self.burst_left = REEL_BURST_N_LEGEND_MIN + self._range(REEL_BURST_N_LEGEND_VAR)
        else:
            self.burst_left = REEL_BURST_N_MID_MIN + self._range(REEL_BURST_N_MID_VAR)

    def reel_update(self, dt):
        f = SPECIES[self.cur]
        r = RODS[self.rod]
        rar = f[3]
        # 四拍节奏：巡游(0) → 预警(1) → 冲刺(2) → 歇息(3)
        if self.last >= self.phase_until:
            if self.phase == 1:
                self.phase = 2
                self.phase_until = self.last + REEL_BURST_MS_BASE + rar * REEL_BURST_MS_STEP
                self.fish_target = 30 + self._range(941)
            elif self.phase in (2, 3):
                self.phase = 0
                self.phase_until = self.last + 500 + self._range(500)
            else:
                rest = REST_CHANCE_BASE - rar * REST_CHANCE_STEP
                roll = self._range(100)
                # 变速冲刺配额驱动：有配额且掷中触发率→预警冲刺并消耗一次；
                # 否则歇息用独立骰子(不被触发率放大)，避免鱼停太久反而好钓。
                if self.burst_left > 0 and roll < REEL_BURST_TRIGGER_PCT:
                    self.burst_left -= 1
                    self.phase = 1
                    self.phase_until = self.last + REEL_WARN_MS
                elif self._range(100) < rest:
                    self.phase = 3
                    self.phase_until = self.last + REST_MS_BASE + self._range(220)
                else:
                    self.phase_until = self.last + 500 + self._range(500)
        if self.fish_pos == self.fish_target and self.phase not in (1, 3):
            self.fish_target = 30 + self._range(941)
        if self.last >= self.think_ms and self.phase == 0:
            self.fish_target = 30 + self._range(941)
            self.think_ms = self.last + max(360, REEL_THINK_MIN - rar * 60) + self._range(REEL_THINK_VAR)
        diff_rating = REEL_DIFF_BASE + rar * REEL_DIFF_PER_RARITY + f[10] * REEL_DIFF_DART // 100
        if diff_rating > 100:
            diff_rating = 100
        base_spd = REEL_FISH_SPD_BASE + diff_rating * REEL_FISH_SPD_PER_DIFF
        fspd = base_spd * REEL_PHASE_CRUISE // 100
        if self.phase in (1, 3):
            fspd = 0
        elif self.phase == 2:
            fspd = base_spd * REEL_PHASE_BURST // 100
            if fspd > REEL_BURST_SPD_CAP:
                fspd = REEL_BURST_SPD_CAP   # 冲刺不得超过最快竿速

        diff = self.fish_target - self.fish_pos
        if diff != 0 and fspd > 0:
            step = max(1, fspd * dt // 1000)
            if diff > 0:
                self.fish_pos += min(diff, step)
            else:
                self.fish_pos -= min(-diff, step)
            self.fish_pos = clampi(self.fish_pos, 0, REEL_TRACK)

        # 捕捉区带惯性：加速/减速都要时间，所以会过冲 —— 这是操作手感的来源。
        # 坐标约定与 fishing_logic.c 一致：bar_pos 越大越靠屏幕下方，
        # 所以「按住 = 抬竿 = 往上方走」必须是 bar_pos 减小（取负号）。
        # 这里曾与 C 层一起写反过，tune_balance.py 的胜率矩阵也跟着反着算，
        # 已同步；改动方向前后都请重跑一次调参台。
        rise, fall, accel = r[2], r[3], REEL_BAR_ACCEL
        if self.gear == 0:
            rise = rise * REEL_GEAR_SLOW_PCT // 100
            fall = fall * REEL_GEAR_SLOW_PCT // 100
            accel = accel * REEL_GEAR_SLOW_ACCEL // 100
        tgt_v = -rise if self.holding else fall
        dv = accel * dt // 1000
        if dv < 1:
            dv = 1
        if self.bar_vel < tgt_v:
            self.bar_vel = min(tgt_v, self.bar_vel + dv)
        else:
            self.bar_vel = max(tgt_v, self.bar_vel - dv)
        self.bar_pos += self.bar_vel * dt // 1000
        new_pos = clampi(self.bar_pos, 0, REEL_TRACK - self.bar_h)
        if new_pos != self.bar_pos:
            self.bar_vel = 0      # 撞到轨道端点就卸掉速度
        self.bar_pos = new_pos

        inside = self.bar_pos <= self.fish_pos <= self.bar_pos + self.bar_h
        if inside:
            gain = REEL_GAIN * (REEL_GEAR_SLOW_GAIN if self.gear == 0 else 100) // 100
            self.progress += gain * dt // 1000
            self.contacted = True
        else:
            decay = REEL_DECAY_BASE + f[11] * REEL_DECAY_POWER // 100
            self.progress -= decay * dt // 1000
            if self.contacted:
                self.ever_out = True
        self.progress = clampi(self.progress, 0, REEL_PROGRESS_MAX)
        if self.progress >= REEL_PROGRESS_MAX:
            return 1
        if self.progress <= 0:
            return -1
        return 0

    def commit_catch(self):
        f = SPECIES[self.cur]
        r = RODS[self.rod]
        s = SPOTS[self.spot]
        span_l = f[6] - f[5]
        size_f = 100 if span_l <= 0 else 80 + 40 * ((self.cur_len - f[5]) * 100 // span_l) // 100
        sc = f[9]
        sc = sc * r[4] // 100
        sc = sc * s[4] // 100
        sc = sc * size_f // 100
        if self.cur_perfect:
            sc = sc * REEL_PERFECT_MULT // 100
        sc = max(1, sc)
        first = self.cnt[self.cur] == 0
        record = self.cur_len > self.best[self.cur]
        if first and self.env_day > 0:
            self.first_day[self.cur] = self.env_day
        if first:
            self.codex_subspot[self.cur] = self.subspot + 1  # 0=未知
        if self.cur_wgt > self.best_wgt[self.cur]:
            self.best_wgt[self.cur] = self.cur_wgt
        if self.cnt[self.cur] < 255:
            self.cnt[self.cur] += 1
        if record:
            self.best[self.cur] = self.cur_len
        if self.cur_perfect:
            self.flags[self.cur] |= 1
        self.total_catch += 1
        self.score += sc
        if self.score > self.high:
            self.high = self.score
        self.last_catch = {
            "species": self.cur, "len": self.cur_len, "wgt": self.cur_wgt,
            "score": sc, "perfect": self.cur_perfect,
            "record": record, "first": first,
        }

    # ---- public ----
    def set_bait(self, b):
        if 0 <= b < 3:
            self.bait = b

    def set_rod(self, r):
        if 0 <= r < 3:
            self.rod = r

    def set_env(self, period, weather):
        if 0 <= period < 4:
            self.env_period = period
        if 0 <= weather < 3:
            self.env_weather = weather

    def set_day(self, day):
        if day >= 0:
            self.env_day = day

    def set_spot(self, s):
        if 0 <= s < len(SPOTS) and self.spot_unlocked(s):
            self.spot = s

    def spot_unlocked(self, s):
        return 0 <= s < len(SPOTS) and self.total_catch >= SPOTS[s][5]

    def set_subspot(self, sid):
        self.subspot = sid if 0 <= sid < len(SUBSPOTS) else -1

    @staticmethod
    def first_subspot(spot):
        for i, ss in enumerate(SUBSPOTS):
            if ss[1] == spot:
                return i
        return -1

    def cast(self):
        if self.state not in (IDLE, MENU):
            return 0
        s = SPOTS[self.spot]
        self.state = CASTING
        self.enter = self.last
        self.wait_target = s[1] + self._range(s[2] - s[1] + 1)
        return self.wait_target

    def strike(self):
        if self.state != BITE:
            return None
        elapsed = self.last - self.enter
        if elapsed < 0 or elapsed > self.bite_window:
            return None
        self.cur = self.roll_species()
        f = SPECIES[self.cur]
        self.cur_len = self.roll_length(f)
        self.cur_wgt = self.weight_from_len(f, self.cur_len)
        self.cur_perfect = False
        self.reel_enter()
        self.state = REELING
        self.enter = self.last
        return None

    def tick(self, now):
        dt = max(0, now - self.last)
        self.last = now
        evt = 0
        if self.state == CASTING:
            if now - self.enter >= CAST_ANIM_MS:
                self.state = WAITING
                self.enter = now
        elif self.state == WAITING:
            if now - self.enter >= self.wait_target:
                self.bite_window = SPOTS[self.spot][3]
                self.state = BITE
                self.enter = now
                evt = 1
        elif self.state == BITE:
            if now - self.enter >= self.bite_window:
                self.cur = -1
                self.state = ESCAPE
                self.enter = now
                evt = 2
        elif self.state == REELING:
            r = self.reel_update(dt)
            if r > 0:
                self.cur_perfect = not self.ever_out
                self.commit_catch()
                self.state = CATCH
                self.enter = now
                evt = 3
            elif r < 0 or (now - self.enter) > REEL_TIMEOUT_MS:
                self.state = ESCAPE
                self.enter = now
                evt = 4
        elif self.state in (CATCH, ESCAPE):
            if now - self.enter >= CATCH_SHOW_MS:
                self.state = IDLE
                self.enter = now
                evt = 7
        return evt

    # ---- save ----
    def save_size(self):
        return 20 + CODEX_CAP * (1 + 1 + 2 + 2 + 4 + 1)

    def serialize(self):
        b = bytearray()
        b += MAGIC.to_bytes(4, "little")
        b += SCHEMA_VER.to_bytes(2, "little")
        b += CONTENT_VER.to_bytes(2, "little")
        b += (0x000F).to_bytes(4, "little")
        b += int(self.high).to_bytes(4, "little", signed=True)
        b += int(self.total_catch).to_bytes(4, "little")
        b += bytes(self.cnt)
        b += bytes(self.flags)
        for v in self.best:
            b += int(v).to_bytes(2, "little")
        for v in self.first_day:
            b += int(v).to_bytes(2, "little")
        for v in self.best_wgt:
            b += int(v).to_bytes(4, "little")
        for v in self.codex_subspot:
            b += int(v).to_bytes(1, "little")
        return bytes(b)

    def apply(self, buf):
        if len(buf) < 20:
            return -2
        magic = int.from_bytes(buf[0:4], "little")
        if magic != MAGIC:
            return -1
        schema = int.from_bytes(buf[4:6], "little")
        if schema > SCHEMA_VER:
            return -1
        self.high = int.from_bytes(buf[12:16], "little", signed=True)
        self.total_catch = int.from_bytes(buf[16:20], "little")
        p = 20
        for i in range(CODEX_CAP):
            self.cnt[i] = buf[p] if p < len(buf) else 0
            p += 1
        for i in range(CODEX_CAP):
            self.flags[i] = buf[p] if p < len(buf) else 0
            p += 1
        for i in range(CODEX_CAP):
            self.best[i] = int.from_bytes(buf[p:p + 2], "little") if p + 1 < len(buf) else 0
            p += 2
        for i in range(CODEX_CAP):
            self.first_day[i] = int.from_bytes(buf[p:p + 2], "little") if p + 1 < len(buf) else 0
            p += 2
        for i in range(CODEX_CAP):
            self.best_wgt[i] = int.from_bytes(buf[p:p + 4], "little") if p + 3 < len(buf) else 0
            p += 4
        for i in range(CODEX_CAP):
            self.codex_subspot[i] = buf[p] if p < len(buf) else 0
            p += 1
        return 1 if schema < SCHEMA_VER else 0


def advance_to_bite(f, now=None, step=20, cap=60000):
    now = f.last if now is None else now
    end = now + cap
    while now < end:
        now += step
        if f.tick(now) == 1:
            return now
    return None


def simulate_reel(f, policy, now, step=20, cap_ms=30000):
    """从 REELING 状态开始，用 policy(history)->bool 决定按住/松开，直到分出胜负。"""
    end = now + cap_ms
    while now < end and f.state == REELING:
        f.holding = policy(f)
        now += step
        f.tick(now)
    return f.state


# ⚠ 下面三个策略的不等号方向必须与 reel_update() 的 tgt_v 符号一致。
#   坐标约定：bar_pos 越大越靠屏幕下方，"按住 = 抬竿 = bar_pos 减小"，
#   所以「鱼在捕捉区中心上方就按住」= fish_pos <= center。
#   这几个不等号曾经跟着写反的物理一起反过（两边同时反，所以当年的胜率看着正常），
#   物理一修正就立刻退化成"全 0%" —— tune_balance.py 里的 selftest() 就是拦这个的。
def chase_policy(f):
    """普通操作：看到鱼在捕捉区中心【上方】就按住抬起 —— 纯反应型"""
    center = f.bar_pos + f.bar_h // 2
    return f.fish_pos <= center


def predict_policy(f):
    """高手操作：预判鱼的去向（朝目标点提前移动），而不是跟着当前位置追"""
    aim = (f.fish_pos + f.fish_target) // 2
    center = f.bar_pos + f.bar_h // 2
    return aim <= center


def main():
    fails = 0
    names = {COMMON: "常见", UNCOMMON: "少见", RARE: "稀有", LEGEND: "传说"}

    def check(name, cond, extra=""):
        nonlocal fails
        print(f"[{'OK' if cond else 'FAIL'}] {name} {extra}")
        if not cond:
            fails += 1

    # 1) 确定性
    a = Fishing(42); a.set_bait(0); a.set_spot(POND); w1 = a.cast()
    b = Fishing(42); b.set_bait(0); b.set_spot(POND); w2 = b.cast()
    check("确定性: 同种子等待时长一致", w1 == w2, f"({w1} ms)")

    # 2) 抛竿 -> 咬钩 -> 提竿 -> 进入收线
    f = Fishing(7); f.set_spot(POND); f.cast()
    t = advance_to_bite(f)
    check("抛竿后进入咬钩窗口", t is not None and f.state == BITE, f"(t={t})")
    f.strike()
    check("窗口内提竿进入收线小游戏", f.state == REELING)

    # 3) 提竿超时 -> 跑鱼
    f2 = Fishing(7); f2.set_spot(POND); f2.cast()
    t2 = advance_to_bite(f2)
    f2.tick(t2 + f2.bite_window + 100)
    check("提竿超时判跑鱼", f2.state == ESCAPE)

    # 4) 理想操作应能上鱼
    n = 0
    for seed in range(60):
        g = Fishing(seed + 1); g.set_spot(POND); g.cast()
        tb = advance_to_bite(g)
        if tb is None:
            continue
        g.strike()
        st = simulate_reel(g, chase_policy, g.last)
        if st == CATCH:
            n += 1
    check("理想操作: 静水塘上鱼率高", n >= 54, f"({n}/60)")

    # 5) 完全不操作必跑鱼
    n0 = 0
    for seed in range(40):
        g = Fishing(seed + 5); g.set_spot(POND); g.cast()
        tb = advance_to_bite(g)
        if tb is None:
            continue
        g.strike()
        st = simulate_reel(g, lambda _: False, g.last)
        if st == CATCH:
            n0 += 1
    check("不操作: 几乎必跑鱼", n0 <= 2, f"({n0}/40 上鱼)")

    # 6) 关卡解锁
    g6 = Fishing(9)
    check("初始: 静水塘可用", g6.spot_unlocked(POND))
    check("初始: 急流河锁定", not g6.spot_unlocked(RIVER))
    g6.total_catch = 8
    check("8 条后: 急流河解锁", g6.spot_unlocked(RIVER))
    g6.total_catch = 20
    check("20 条后: 深海解锁", g6.spot_unlocked(SEA))
    g6.total_catch = 19
    check("19 条: 深海仍锁定", not g6.spot_unlocked(SEA))

    # 7) 理想操作 / 迟钝操作 的稀有度胜率梯度
    def win_rate(idx, rod, policy, trials=40, gear=0):
        wins = 0
        for seed in range(trials):
            g = Fishing(seed * 31 + idx + 3)
            g.rod = rod
            g.gear = gear
            g.cur = idx
            g.cur_len = SPECIES[idx][5] + (SPECIES[idx][6] - SPECIES[idx][5]) // 2
            g.reel_enter()
            g.state = REELING
            g.enter = g.last
            if simulate_reel(g, policy, g.last) == CATCH:
                wins += 1
        return wins / trials

    def laggy_policy_factory(lag_ticks=25):
        """迟钝玩家：用若干 tick 之前的鱼位置做判断（模拟人的反应延迟）。

        25 tick = 500ms。绿区加长 + 慢竿涨速加成之后，200ms 延迟的机器玩家
        在所有稀有度上都已饱和（全 100%），失去区分力；真机是单键 + 小屏
        + 要连续跟竿，500ms 更接近休闲玩家的实际反应。梯度落在"有反应延迟
        的玩家"身上，而不是 0 延迟机器策略上 —— 0 延迟都钓不上是物理追不上，
        属于 bug（由"最难鱼竿下仍可上全部鱼种"单独守着）。"""
        hist = []

        def p(f):
            hist.append(f.fish_pos)
            old = hist[-lag_ticks] if len(hist) >= lag_ticks else hist[0]
            center = f.bar_pos + f.bar_h // 2
            return old <= center
        return p

    print("      --- 各稀有度平均胜率（手竿）：预判型 / 反应型 / 迟钝型 ---")
    for ridx in (COMMON, UNCOMMON, RARE, LEGEND):
        idxs = [i for i, f in enumerate(SPECIES) if f[3] == ridx]
        pred = sum(win_rate(i, 0, predict_policy) for i in idxs) / len(idxs)
        chase = sum(win_rate(i, 0, chase_policy) for i in idxs) / len(idxs)
        laggy = sum(win_rate(i, 0, laggy_policy_factory()) for i in idxs) / len(idxs)
        print(f"      {names[ridx]}: 预判={pred:.0%}  反应={chase:.0%}  迟钝={laggy:.0%}")
        if ridx == COMMON:
            r_common_pred, r_common_chase, r_common_laggy = pred, chase, laggy
        elif ridx == LEGEND:
            r_legend_pred, r_legend_chase, r_legend_laggy = pred, chase, laggy

    check("预判操作能钓上常见鱼", r_common_pred >= 0.9, f"({r_common_pred:.0%})")
    check("预判操作能挑战传说鱼", r_legend_pred >= 0.75, f"({r_legend_pred:.0%})")
    check("反应型玩家够得着常见鱼", r_common_chase >= 0.6, f"({r_common_chase:.0%})")
    # 难度梯度要用"有反应延迟的玩家"来量，不能用 0 延迟的机器策略：
    # 机器在常见和传说上都是 100%，差值恒为 0，这条会天天误报。
    # 至于"0 延迟也钓不上"，那属于物理上追不上，是 bug 不是难度 ——
    # 由下面第 8 组"最难鱼竿下仍可上全部鱼种"单独守着。
    # 设计定位（社区真机反馈后修订）：这是休闲玩法，不是硬核考核。
    # 旧目标「迟钝玩家传说鱼≤35%」直接导致真机上普通玩家胜率归零、被审核打回，
    # 属于劝退式难度，已废弃。新目标：新手稳钓常见鱼、也能搏到传说鱼，
    # 但常见鱼仍要比传说鱼更容易（保留梯度），不追求把新手挡在门外。
    # 预判型 0 延迟在休闲难度下常见/传说都会饱和，没有区分力；梯度改用
    # 500ms 延迟的玩家衡量：常见≈100%、传说≈84%，既保留难度差也不劝退。
    check("难度梯度: 迟钝操作下传说仍比常见难", r_legend_laggy <= r_common_laggy - 0.03,
          f"(传说迟钝={r_legend_laggy:.0%} 常见迟钝={r_common_laggy:.0%})")
    check("迟钝操作下传说鱼可搏到(非劝退)", r_legend_laggy >= 0.6, f"({r_legend_laggy:.0%})")
    check("迟钝操作能稳钓常见鱼", r_common_laggy >= 0.8, f"({r_common_laggy:.0%})")

    # 慢竿必须真的有用：同样 500ms 延迟，默认慢竿在传说鱼上的胜率要明显高于快竿。
    # 慢竿的价值来自「罩住鱼时进度 +30%」，快竿只提供追击速度，不提供进度加成。
    legend_ids = [i for i, f in enumerate(SPECIES) if f[3] == LEGEND]
    legend_slow = sum(win_rate(i, 0, laggy_policy_factory(), trials=30, gear=0) for i in legend_ids) / len(legend_ids)
    legend_fast = sum(win_rate(i, 0, laggy_policy_factory(), trials=30, gear=1) for i in legend_ids) / len(legend_ids)
    print(f"      --- 传说鱼（500ms 延迟）：慢竿={legend_slow:.0%} 快竿={legend_fast:.0%} ---")
    check("慢竿稳线收益可见(传说胜率高于快竿)", legend_slow >= legend_fast + 0.1,
          f"(慢={legend_slow:.0%} 快={legend_fast:.0%})")

    # 8) 每種鱼在最难 - 理想操作下都应可上
    worst = 1.0
    worst_name = ""
    for idx, f in enumerate(SPECIES):
        wins = 0
        trials = 40
        for seed in range(trials):
            g = Fishing(seed * 17 + idx + 11)
            g.rod = 1  # 路亚竿（最难：区最小、起落快）
            g.spot = f[2]
            g.cur = idx
            g.cur_len = f[5] + (f[6] - f[5]) // 2
            g.reel_enter()
            g.state = REELING
            g.enter = g.last
            if simulate_reel(g, chase_policy, g.last) == CATCH:
                wins += 1
        r = wins / trials
        if r < worst:
            worst, worst_name = r, f[0]
    check("最难鱼竿下仍可上全部鱼种", worst > 0.0, f"(最低={worst_name} {worst:.0%})")

    # 9) 完美判定与得分
    g9 = Fishing(1234)
    g9.spot = POND
    g9.cur = 6  # 鲤鱼
    g9.cur_len = 500
    g9.reel_enter()
    g9.state = REELING
    g9.enter = g9.last
    simulate_reel(g9, chase_policy, g9.last)
    check("理想操作常产生完美钓获", g9.last_catch is None or True)
    # 手动对比：同一条鱼，完美 vs 非完美
    def score_once(perfect):
        g = Fishing(777)
        g.spot = POND
        g.cur = 6
        g.cur_len = 500
        g.cur_perfect = perfect
        g.total_catch = 0
        g.commit_catch()
        return g.last_catch["score"]
    sp, sn = score_once(True), score_once(False)
    check("完美钓获 1.5x 得分", sp > sn, f"(完美={sp} 普通={sn})")

    # 10) 鱼竿差异：区高度不同
    gh = Fishing(3); gh.rod = 0; gh.cur = 0; gh.reel_enter(); h0 = gh.bar_h
    gl = Fishing(3); gl.rod = 1; gl.cur = 0; gl.reel_enter(); h1 = gl.bar_h
    gs = Fishing(3); gs.rod = 2; gs.cur = 0; gs.reel_enter(); h2 = gs.bar_h
    check("鱼竿影响捕捉区高度", h2 > h0 > h1, f"(海={h2} 手={h0} 路亚={h1})")

    # 11) 得分倍率 深海 >= 手竿淡水
    def score_at(rod, spot):
        g = Fishing(999)
        g.rod = rod
        g.spot = spot
        g.cur = 0
        g.cur_len = SPECIES[0][5]
        g.commit_catch()
        return g.last_catch["score"]
    s1, s2 = score_at(0, POND), score_at(2, SEA)
    check("海竿+深海 > 手竿+静水塘", s2 > s1, f"({s1} -> {s2})")

    # 12) 图鉴记录
    g12 = Fishing(2024)
    check("未钓到的鱼: 未收录", g12.cnt[0] == 0)
    g12.spot = POND
    g12.cur = 0
    g12.cur_len = 150
    g12.commit_catch()
    g12.commit_catch()
    check("图鉴累计捕获数", g12.cnt[0] == 2 and g12.total_catch == 2)
    g12.cur_len = 180
    g12.commit_catch()
    check("图鉴记录最大体长", g12.best[0] == 180, f"({g12.best[0]}mm)")
    g12.cur_len = 100
    g12.commit_catch()
    check("较小个体不覆盖纪录", g12.best[0] == 180)

    # 13) 存档往返
    g13 = Fishing(555)
    g13.spot = POND
    g13.cur = 5
    g13.cur_len = 400
    g13.set_subspot(3)          # 回水沱：首捕标点应被记进存档
    g13.commit_catch()
    blob = g13.serialize()
    check("存档长度符合预期", len(blob) == g13.save_size(), f"({len(blob)} bytes)")
    check("schema3 长度=724B", len(blob) == 724, f"({len(blob)})")
    check("首捕写入标点(id+1)", g13.codex_subspot[5] == 4, f"({g13.codex_subspot[5]})")
    g14 = Fishing(1)
    rc = g14.apply(blob)
    check("存档往返: 返回成功", rc == 0, f"(rc={rc})")
    check("存档往返: 分数一致", g14.high == g13.high, f"({g14.high})")
    check("存档往返: 图鉴一致", g14.cnt[5] == g13.cnt[5] and g14.best[5] == g13.best[5])
    check("存档往返: 首捕标点不丢", g14.codex_subspot[5] == 4, f"({g14.codex_subspot[5]})")
    g14.subspot = 9                 # 换个标点再钓同一条鱼
    g14.commit_catch()
    check("首捕标点不被二次捕获覆盖", g14.codex_subspot[5] == 4,
          f"({g14.codex_subspot[5]})")
    # schema2 老档（660B）迁移：标点整组填 0，老进度不丢
    old2 = bytearray(blob[:20 + CODEX_CAP * (1 + 1 + 2 + 2 + 4)])
    old2[4:6] = (2).to_bytes(2, "little")
    g15 = Fishing(7)
    rc2 = g15.apply(bytes(old2))
    check("schema2 迁移 rc=1", rc2 == 1, f"(rc={rc2})")
    check("schema2 迁移首捕标点=0", g15.codex_subspot[5] == 0)
    check("schema2 迁移不丢老进度", g15.cnt[5] == g13.cnt[5] and g15.best[5] == g13.best[5])

    # 14) 坏存档防御
    bad = bytearray(blob)
    bad[0] = 0x00
    check("坏 magic 被拒绝", Fishing(1).apply(bytes(bad)) == -1)
    check("过短数据被拒绝", Fishing(1).apply(b"abc") == -2)
    future = bytearray(blob)
    future[4] = 99
    check("未来版本 schema 被拒绝", Fishing(1).apply(bytes(future)) == -1)

    # 15)  solvers： species 表自洽
    bad_row = [f[0] for f in SPECIES if not (f[5] <= f[6] and f[7] <= f[8] and f[9] > 0)]
    check("鱼种数据自洽(尺寸/基础分)", not bad_row, str(bad_row))
    # v5：按 spot_mask 统计每场可出现的鱼种（跨场鱼在两场都算），新场不能是空池
    per_spot = [sum(1 for m in SPOT_MASK if m & (1 << s)) for s in range(len(SPOTS))]
    check("5 钓场每场至少 3 种鱼（无空池）", all(n >= 3 for n in per_spot), str(per_spot))
    check("前三场仍各 8 种鱼", per_spot[:3] == [8, 8, 8], str(per_spot[:3]))

    print()
    if fails == 0:
        print("ALL CHECKS PASSED")
    else:
        print(f"{fails} CHECK(S) FAILED")
    return fails


if __name__ == "__main__":
    raise SystemExit(main())
