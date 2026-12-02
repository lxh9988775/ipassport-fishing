#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""星陨关卡版固件静态核对：从 starfall.c 抽参数，与试玩 HTML 逐项对齐。"""
import io
import os
import re

ROOT = r"C:\Users\8605464\Desktop\AIpassport"
C = os.path.join(ROOT, "main", "starfall.c")
HTML = os.path.join(ROOT, "build", "star_ui", "星陨_关卡版试玩.html")
c = io.open(C, encoding="utf-8").read()
h = io.open(HTML, encoding="utf-8").read()

fails = []
def ck(cond, msg):
    print(("  OK  " if cond else "  FAIL") + " " + msg)
    if not cond:
        fails.append(msg)

print("STARFALL firmware gates")
# 分辨率/横屏/分段/DMA
ck('#define SCR_W 320' in c and '#define SCR_H 240' in c, "landscape 320x240")
ck('static const DirCfg DIRS[4]' in c and c.count('true,  false, false') >= 1,
   "orientation DIRS[4] table present")
ck('static void set_dir(int d)' in c and 'esp_lcd_panel_mirror(panel, DIRS[d].mirror_x, DIRS[d].mirror_y)' in c,
   "set_dir applies swap_xy + mirror")
ck('SCR_DIRTEST' in c and '"dirlock"' in c and 'dir_lock()' in c,
   "on-device orientation self-test + lock")
ck('#define WIN_H 80' in c and 'SCR_W * WIN_H * 2' in c, "segmented fb 320*80*2")
ck('on_color_trans_done' in c and 'xSemaphoreTake(s_xfer_done' in c, "DMA sync kept")

# 五关配置（goal,need,time,rate）—— 与试玩逐项核对
lvl_re = re.compile(r'\{GOAL_(\w+),\s*(\d+),\s*(\d+),\s*([\d.]+)f,')
fw = lvl_re.findall(c)
exp = [('CORE','8','60','1.25'),('ANCHOR','3','55','1.15'),('KILL','20','50','1.75'),
       ('CORE','14','50','2.00'),('BOSS','1','75','0.75')]
ck(len(fw) == 5, "five levels found (%d)" % len(fw))
for i, e in enumerate(exp):
    ck(i < len(fw) and fw[i][:4] == e, "L%02d goal/need/time/rate %s" % (i+1, e))
    goal_js = {'CORE':'cores','ANCHOR':'anchors','KILL':'kills','BOSS':'boss'}[e[0]]
    pat = "goal:'%s',need:%s" % (goal_js, e[1]) if goal_js != 'boss' else "goal:'boss',need:1"
    ck(pat in h, "L%02d matches playable (%s)" % (i+1, pat))

# 三档难度
d_re = re.compile(r'\{"(巡航|风暴|绝境)",\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*(\d+)\}')
df = d_re.findall(c)
edf = [('巡航','1.25','0.78','0.72','0.8','4'),('风暴','1.00','1.00','1.00','1.0','3'),
       ('绝境','0.85','1.28','1.45','1.5','2')]
ck(len(df) == 3, "three difficulties found (%d)" % len(df))
for i, e in enumerate(edf):
    ck(i < len(df) and df[i] == e, "difficulty %s params" % e[0])

# 时间机制
ck('#define PULSE_TIME 2.5f' in c, "pulse costs 2.5s")
ck('if (PULSE_TIME > G.time' in c, "pulse blocked when time < 2.5s")
ck('G.time -= dt' in c and '时间耗尽' in c, "countdown + timeout fail")
ck('G.time * 15.0f' in c, "leftover time scored 15/s")

# 成长/解锁
for name in ('UP_FIRE', 'UP_ENERGY', 'UP_ARMOR', 'UP_TIME'):
    ck(name in c, "upgrade %s" % name)
ck('if (G.level >= 4) { G.screen = SCR_RESULT' in c, "final result after L05")
ck('int un = G.level + 2; if (un > G.unlocked)' in c, "unlock only on clear")
ck('save_score(); G.screen = SCR_OVER' in c, "fail does not unlock")

# 三键
ck('if (mv < 150) return 0' in c and 'if (mv < 447) return 1' in c, "up/down key mapping")
ck('just && k == 2) do_pulse()' in c, "OK pulse")
ck('fire();' in c and 'G.fireCD' in c, "auto fire")

# 中文字库：点阵头已引入；ASCII 字体仍在；不依赖 LVGL
ck('#include "starfall_cjk.h"' in c and 'CJK_GLYPHS' in c, "12x12 CJK font linked")
ck('const char *gn = L->goal == GOAL_CORE ? "星核"' in c, "HUD labels in Chinese")
ck('text_center("星陨", 30, CY, 3)' in c, "title in Chinese")
ck('gen_font' not in c and 'lv_' not in c, "no LVGL dependency")

if fails:
    print("FAILED %d gates:" % len(fails))
    for f in fails:
        print("  - " + f)
    raise SystemExit(1)
print("ALL GATES PASSED")
