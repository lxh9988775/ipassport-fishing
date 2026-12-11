# -*- coding: utf-8 -*-
"""门禁：C 鱼表 SPECIES 必须与 verify_logic.py 的权威数据逐字段一致。

背景：2026-12-11 真机发现鱼重/体长全错（101cm 的鱼只有几克），根因是
C 数据行漏了 rarity/bait_mask 两列，导致后续字段整体错位两位。
原 verify_logic.py 用的是自己那份正确数据，从未校验 C 源码，故此门禁补位。

校验项：
  1. 每条数据行的数值字段个数 == 结构体字段个数(13)
  2. 每条鱼 name/rarity/bait_mask/len_min/len_max/wgt_min/wgt_max/base_score
     与权威表逐项相等
  3. rarity 必须是 0..3（防止越界访问 SPOT_RARITY_W[spot][4]）
"""
import ast
import re
import sys

C_PATH = "main/fishing_logic.c"
PY_PATH = "tools/verify_logic.py"

# 结构体数值字段（spot 之后）
FIELDS = ["spot_mask", "rarity", "bait_mask", "len_min", "len_max",
          "wgt_min", "wgt_max", "base", "dart", "power", "period", "weather"]

RARITY_NUM = {"RARITY_COMMON": 0, "RARITY_UNCOMMON": 1,
              "RARITY_RARE": 2, "RARITY_LEGEND": 3}

fails = []


def check(cond, msg):
    print(("  PASS " if cond else "  FAIL ") + msg)
    if not cond:
        fails.append(msg)


# ---- 权威数据 ----
src = open(PY_PATH, encoding="utf-8").read()
tree = ast.parse(src)
auth = None
for node in tree.body:
    if isinstance(node, ast.Assign):
        for t in node.targets:
            if isinstance(t, ast.Name) and t.id == "SPECIES":
                rows = []
                for elt in node.value.elts:
                    vals = []
                    for e in elt.elts:
                        try:
                            vals.append(ast.literal_eval(e))
                        except Exception:
                            vals.append(getattr(e, "id", None))
                    rows.append(vals)
                auth = rows
if auth is None:
    sys.exit("无法解析权威 SPECIES")

# ---- C 鱼表 ----
csrc = open(C_PATH, encoding="utf-8").read()
blk = csrc[csrc.index("static const fish_species_t SPECIES"):]
blk = blk[:blk.index("};")]
# 抓每条鱼：名字 + 后面到 }, 的整段
pat = re.compile(r'\{"([^"]+)"(.*?)\}', re.S)
entries = pat.findall(blk)
check(len(entries) == 27, "C 鱼表行数 = 27（实=%d）" % len(entries))

for idx, (name, body) in enumerate(entries):
    if idx >= len(auth):
        break
    a = auth[idx]
    # 权威: name,desc,spot,rarity(0-3),bait_mask,len_min,len_max,wgt_min,wgt_max,base,...
    a_name, a_rarity, a_bait = a[0], a[3], a[4]
    a_lenmin, a_lenmax, a_wmin, a_wmax, a_base = a[5], a[6], a[7], a[8], a[9]

    check(name == a_name, "[%02d] 名字对齐 C=%s 权威=%s" % (idx, name, a_name))

    # 以 RARITY_* 锚点定位：锚点前是 spot/spot_mask，锚点后依次是
    # rarity,bait_mask,len_min,len_max,wgt_min,wgt_max,base,dart,power,period,weather
    am = re.search(r"RARITY_[A-Z]+", body)
    if not am:
        check(False, "[%02d] %s 缺少 rarity 字段（疑似错位未修复）" % (idx, name))
        continue
    tail = body[am.start():]
    toks = [t.strip() for t in re.split(r",", tail) if t.strip()]
    # toks[0]=rarity, [1]=bait_mask, [2]=len_min, [3]=len_max,
    # [4]=wgt_min, [5]=wgt_max, [6]=base, 之后 dart/power/period/weather
    check(len(toks) == 11,
          "[%02d] %s 锚点后字段数=11（实=%d: %s）" % (idx, name, len(toks), toks[:4]))

    if len(toks) < 7:
        continue
    c_rarity = RARITY_NUM.get(toks[0], None)
    try:
        c_bait = int(toks[1], 0)
        c_lenmin, c_lenmax = int(toks[2]), int(toks[3])
        c_wmin, c_wmax, c_base = int(toks[4]), int(toks[5]), int(toks[6])
    except Exception as e:
        check(False, "[%02d] %s 数值解析失败 %s" % (idx, name, e))
        continue

    a_rarity_num = {"COMMON": 0, "UNCOMMON": 1, "RARE": 2, "LEGEND": 3}.get(a_rarity, a_rarity)
    check(c_rarity == a_rarity_num,
          "[%02d] %s rarity C=%s 权威=%s" % (idx, name, c_rarity, a_rarity_num))
    check(c_bait == a_bait, "[%02d] %s bait_mask C=%s 权威=%s" % (idx, name, c_bait, a_bait))
    check(c_lenmin == a_lenmin and c_lenmax == a_lenmax,
          "[%02d] %s 体长 C=%d-%d 权威=%d-%d" % (idx, name, c_lenmin, c_lenmax, a_lenmin, a_lenmax))
    check(c_wmin == a_wmin and c_wmax == a_wmax,
          "[%02d] %s 体重 C=%d-%d 权威=%d-%d" % (idx, name, c_wmin, c_wmax, a_wmin, a_wmax))
    check(c_base == a_base, "[%02d] %s 基础分 C=%d 权威=%d" % (idx, name, c_base, a_base))
    check(c_rarity is not None and 0 <= c_rarity <= 3,
          "[%02d] %s rarity 在 0..3 内（防越界）" % (idx, name))

print()
if fails:
    print("=== FAILED %d 项 ===" % len(fails))
    for f in fails[:30]:
        print("  " + f)
    sys.exit(1)
print("=== ALL PASSED：C 鱼表与权威数据逐字段一致，无错位 ===")
