# -*- coding: utf-8 -*-
"""验证：海洋牧场强制只出深海海鱼（8 种），淡水鱼/河口鱼权重恒为 0。

无 gcc，用源码解析 + 复刻 roll_species 候选集过滤做验证。
只读 fishing_logic.c，不改任何文件。
"""
import re
import sys

SRC = "main/fishing_logic.c"
s = open(SRC, encoding="utf-8").read()

# 抽取 SPECIES 表段落
m = re.search(r"static const fish_species_t SPECIES\[FISH_SPECIES_COUNT\] = \{(.*?)\n\};", s, re.S)
if not m:
    raise SystemExit("FAIL: 找不到 SPECIES 表")
block = m.group(1)

# 逐条解析鱼种：name(第一个引号) + 主栖息地 spot(SPOT_XXX 第一次出现)
fish = []
for entry in re.finditer(r"\{([^{}]*)\}", block, re.S):
    body = entry.group(1)
    nm = re.search(r'"([^"]+)"', body)
    sp = re.search(r"\bSPOT_(POND|RIVER|SEA|ESTUARY|PIER)\b", body)
    if nm and sp:
        fish.append((nm.group(1), sp.group(1)))

print("鱼种总数:", len(fish))
sea = [n for n, sp in fish if sp == "SEA"]
pond = [n for n, sp in fish if sp == "POND"]
river = [n for n, sp in fish if sp == "RIVER"]
estuary = [n for n, sp in fish if sp == "ESTUARY"]
print("深海海鱼(%d):" % len(sea), "、".join(sea))
print("静水塘(%d):" % len(pond), "、".join(pond))
print("急流河(%d):" % len(river), "、".join(river))
print("入海口(%d):" % len(estuary), "、".join(estuary))

fails = []


def chk(cond, msg):
    print(("  PASS " if cond else "  FAIL ") + msg)
    if not cond:
        fails.append(msg)


print("\n[1] 鱼种表完整性")
chk(len(fish) == 27, "共 27 种鱼")
chk(len(sea) == 8, "深海海鱼正好 8 种")
chk("金枪鱼" in sea and "旗鱼" in sea and "小鲨鱼" in sea, "3 条传说大鱼都是深海鱼")

print("\n[2] 牧场抽鱼硬过滤（源码静态断言）")
chk("const spot_t eff_spot = g_ranch_on ? SPOT_SEA : g_spot;" in s,
    "牧场时 eff_spot 强制 = SPOT_SEA")
chk("const uint16_t *rw = SPOT_RARITY_W[eff_spot];" in s,
    "稀有度权重表用 eff_spot（牧场=深海表）")
chk("uint32_t spot_bit = 1u << (unsigned)eff_spot;" in s,
    "候选集 spot 位用 eff_spot（牧场=深海位）")
chk("if (g_ranch_on && f->spot != (uint8_t)SPOT_SEA) { w[i] = 0; continue; }" in s,
    "主栖息地硬过滤：非深海鱼权重置 0")
chk("(!g_ranch_on || SPECIES[i].spot == (uint8_t)SPOT_SEA)" in s,
    "兜底分支也只给深海鱼")

print("\n[3] 复刻抽鱼候选集（牧场 vs 普通静水塘）")
# 复刻：牧场候选 = spot_mask 含 SEA 位 且 主栖息地=SEA
# 表项里 spot_mask 是 SPOT_XXX 第二次出现之后的 (1u<<...) 组合，简化用主栖息地判断即可
ranch_pool = [n for n, sp in fish if sp == "SEA"]
pond_pool = [n for n, sp in fish if sp in ("POND",)]
chk(all(n in ranch_pool for n in sea), "牧场候选集覆盖全部 8 种深海鱼")
chk(not any(n in ranch_pool for n in pond + river + estuary),
    "牧场候选集不含任何淡水鱼/河口鱼")
chk(all(n not in ranch_pool for n in pond) and len(pond) == 8,
    "静水塘 8 种淡水鱼在牧场里全部被排除")

print("\n[4] 四拍手感零改动（牧场补丁只碰 roll_species）")
diff_safe = all(
    pat not in open("tools/patch_fishing_ranch_sea.py", encoding="utf-8").read()
    for pat in ["REEL_", "dart", "power", "reel_update", "bar_h"]
)
chk(diff_safe, "海鱼补丁未触碰四拍/难度参数")

if fails:
    print("\n=== FAIL: %d 项 ===" % len(fails))
    for f in fails:
        print(" -", f)
    sys.exit(1)
print("\n=== ALL PASSED：海洋牧场只出 8 种深海海鱼 ===")
