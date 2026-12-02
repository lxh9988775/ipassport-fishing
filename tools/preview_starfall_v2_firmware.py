#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""固件同源预览：直接解析 starfall.c 绘制公式 + starfall_cjk.h 点阵表出图。

中文字符不是用系统字体随便画，而是读固件实际烧进去的 12x12 点阵数组，
逐像素画出来；ASCII 走固件 5x7 FONT。这样预览=真机画面（方向仍由真机自检决定）。
仅用于烧录前对比，标注"固件源码坐标预览"，不冒充真机截图。
"""
import os, re
from PIL import Image, ImageDraw, ImageFont

ROOT = r"C:\Users\8605464\Desktop\AIpassport"
OUT = os.path.join(ROOT, "build", "star_ui", "固件预览_关卡版.png")
os.makedirs(os.path.dirname(OUT), exist_ok=True)
W, H = 320, 240

# ---- 与固件同源校验 ----
SRC = open(os.path.join(ROOT, "main", "starfall.c"), encoding="utf-8").read()
CJK_H = os.path.join(ROOT, "main", "starfall_cjk.h")
if not os.path.exists(CJK_H):
    raise RuntimeError("缺 main/starfall_cjk.h —— 先跑 tools/gen_starfall_font.py")
if "static const DirCfg DIRS[4]" not in SRC or "static void set_dir(int d)" not in SRC:
    raise RuntimeError("starfall.c 缺 DIRS[4]/set_dir")
if "SCR_DIRTEST" not in SRC or 'nvs_get_i32(h, "dirlock"' not in SRC:
    raise RuntimeError("starfall.c 缺方向自检页/锁定机制")
if '#include "starfall_cjk.h"' not in SRC:
    raise RuntimeError("starfall.c 未引入中文字库")
DIR_TAG = "ORIENTATION: on-device self-test (DIR 0..3), CJK 12x12 dot matrix"

def c565(r, g, b):
    # 固件 C565 先算自然 RGB565 v 再交换字节；SPI 大端发送抵消交换，屏幕显示自然色。
    return (r & 0xF8, g & 0xFC, b & 0xF8)

CY = c565(0, 229, 255); MG = c565(255, 46, 136); GD = c565(255, 210, 63)
GR = c565(57, 255, 136); WH = c565(234, 246, 255); DIM = c565(7, 11, 26)
VT = c565(176, 107, 255); RD = c565(255, 90, 90)
PANEL = c565(14, 22, 48); GRID = c565(26, 36, 68); FAINT = c565(126, 144, 184)

# ---- 解析固件 5x7 英文字库 ----
font_block = re.search(r"static const uint8_t FONT\[64\]\[5\] = \{(.*?)\n\};", SRC, re.S).group(1)
FONT = []
for m in re.finditer(r"\{([^}]*)\}", font_block):
    FONT.append([int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+", m.group(1))])
assert len(FONT) == 64, len(FONT)

# ---- 解析固件 12x12 中文字库 ----
cjk_src = open(CJK_H, encoding="utf-8").read()
CJK = {}
for cp_s, rows_s in re.findall(r"\{0x([0-9A-Fa-f]{4}), \{([^}]*)\}\}", cjk_src):
    vals = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", rows_s)]
    if len(vals) == 24:
        CJK[int(cp_s, 16)] = vals
assert len(CJK) > 100, len(CJK)

def px(d, x, y, c):
    if 0 <= x < W and 0 <= y < H:
        d.point((x, y), fill=c)

def rect(d, x, y, w, h, c):
    if w <= 0 or h <= 0: return
    d.rectangle([x, y, x + w - 1, y + h - 1], fill=c)

def glyph_ascii(d, ch, x, y, c, s):
    o = ord(ch) - 32
    if not (0 <= o < 64): return 6 * s
    g = FONT[o]
    for col in range(5):
        for bit in range(7):
            if g[col] & (1 << bit):
                rect(d, x + col * s, y + bit * s, s, s, c)
    return 6 * s

def glyph_cjk(d, cp, x, y, c, s):
    rows = CJK.get(cp)
    if rows is None:
        rect(d, x, y, 12 * s, 12 * s, c)   # 缺字实心块（与固件一致）
        return 13 * s
    for r in range(12):
        hi, lo = rows[r * 2], rows[r * 2 + 1]
        for col in range(8):
            if hi & (1 << (7 - col)): rect(d, x + col * s, y + r * s, s, s, c)
        for col in range(4):
            if lo & (1 << (7 - col)): rect(d, x + (8 + col) * s, y + r * s, s, s, c)
    return 13 * s

def text_w(s, scale):
    w = 0
    for ch in s:
        w += 6 * scale if ord(ch) < 128 else 13 * scale
    return w - scale if w else 0

def text(d, s, x, y, c, scale=1):
    cx = x
    for ch in s:
        cx += glyph_ascii(d, ch, cx, y, c, scale) if ord(ch) < 128 else glyph_cjk(d, ord(ch), cx, y, c, scale)

def text_center(d, s, y, c, scale=1):
    text(d, s, (W - text_w(s, scale)) // 2, y, c, scale)

def c565_label(sz=11, bold=False):
    for p in (r"C:\Windows\Fonts\consolab.ttf" if bold else r"C:\Windows\Fonts\consola.ttf",
              r"C:\Windows\Fonts\arial.ttf"):
        if os.path.exists(p):
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()

def menu_bg():
    im = Image.new("RGB", (W, H), DIM); d = ImageDraw.Draw(im)
    return im, d

def draw_dirtest():
    im, d = menu_bg()
    for x0, y0, col in ((6, 6, CY), (W-24, 6, RD), (6, H-24, GR), (W-24, H-24, GD)):
        rect(d, x0, y0, 18, 18, col)
    text_center(d, "方向自检", 30, WH, 2)
    text_center(d, "上方", 60, CY, 3)
    text_center(d, "下方", 176, MG, 2)
    text_center(d, "DIR 1/3  S+MY", 108, GD, 2)
    text_center(d, "短按OK=切换方向", 138, WH, 1)
    text_center(d, "长按OK=锁定并进入游戏", 158, GR, 1)
    text_center(d, "看到上方二字正立即为正确方向", 206, FAINT, 1)
    return im

def draw_title():
    im, d = menu_bg()
    text_center(d, "星陨", 30, CY, 3)
    text_center(d, "关卡远征", 70, MG, 1)
    text(d, "选择", 130, 92, DIM, 1)
    for i in range(4):
        x = 6 + i * 79; sel = (i == 1)
        rect(d, x, 106, 76, 22, c565(40,34,10) if sel else PANEL)
        for yy in range(106, 128):
            px(d, x, yy, GD if sel else DIM); px(d, x+75, yy, GD if sel else DIM)
        for xx in range(76):
            px(d, x+xx, 106, GD if sel else DIM); px(d, x+xx, 127, GD if sel else DIM)
        lb = "方向设置" if i == 3 else ("巡航","风暴","绝境")[i]
        text(d, lb, x + (76 - text_w(lb,1))//2, 112, GD if sel else DIM, 1)
    text_center(d, "上下选择  OK确认", 146, WH, 1)
    text(d, "最高 ", 90, 180, GD, 1); text(d, "3200", 140, 180, GD, 1)
    text_center(d, "五关任务  三档难度", 208, FAINT, 1)
    return im

def draw_lvlsel():
    im, d = menu_bg()
    text_center(d, "选择关卡", 20, CY, 2)
    names = ["碎片带", "引力区", "残骸带", "流星雨", "核心风暴"]
    times = [60, 55, 50, 50, 75]
    for i in range(5):
        y = 52 + i*28; sel = (i == 0)
        col = GD if sel else WH
        if sel:
            rect(d, 36, y-2, 248, 24, c565(26,24,10))
            for yy in range(y-2, y+22):
                px(d, 36, yy, GD); px(d, 283, yy, GD)
            for xx in range(248):
                px(d, 36+xx, y-2, GD); px(d, 36+xx, y+21, GD)
        text(d, "L%02d" % (i+1), 44, y+5, col, 1)
        text(d, names[i], 84, y+5, col, 1)
        text(d, "%d秒" % times[i], 216, y+5, col, 1)
    text_center(d, "上下选关卡  OK开始", 206, WH, 1)
    return im

def draw_screen():
    im, d = menu_bg()
    for y in range(0, H, 4): rect(d, W-6, y, 6, 1, CY)
    rect(d, 0, 0, W, 28, DIM)
    text(d, "L01", 6, 5, CY, 1)
    text(d, "碎片带", 6, 16, WH, 1)
    text(d, "时间 ", 118, 5, WH, 1)
    text(d, "48.3", 154, 5, GD, 1)
    rect(d, 118, 17, 90, 6, GRID)
    rect(d, 118, 17, int(90*48.3/60), 6, CY)
    text(d, "星核", 218, 5, GD, 1)
    text(d, "5", 252, 5, GD, 1)
    text(d, "/", 266, 5, FAINT, 1)
    text(d, "8", 275, 5, GD, 1)
    text(d, "分数 ", 218, 17, WH, 1)
    text(d, "1240", 252, 17, WH, 1)
    text(d, "x7", 118, 30, MG, 2)
    rect(d, 0, H-24, W, 24, DIM)
    for i in range(3): rect(d, 8+i*12, H-17, 9, 8, GR if i < 2 else GRID)
    text(d, "脉冲", 72, H-17, MG, 1)
    rect(d, 110, H-17, 100, 7, GRID)
    rect(d, 110, H-17, 100, 7, MG)
    text(d, "就绪 -2.5秒", 220, H-17, MG, 1)
    # 飞船
    sx, sy = 44, 120
    for yy in range(-9, 10):
        w = 9 - abs(yy)
        if w >= 0: d.line([sx-w, sy+yy, sx+w, sy+yy], fill=CY)
    rect(d, sx-1, sy-2, 7, 4, WH)
    # 敌机
    for ex, ey, kind, col in ((250,66,0,GD),(262,130,1,CY),(238,186,2,MG)):
        if kind == 0:
            d.polygon([(ex-10,ey+2),(ex-4,ey-7),(ex+4,ey-7),(ex+10,ey+2),(ex+6,ey+7),(ex-6,ey+7)], outline=col)
        else:
            d.polygon([(ex-9,ey),(ex,ey-9),(ex+9,ey),(ex,ey+9)], outline=col)
    for bx in (70, 96, 122): rect(d, bx-6, sy-1, 12, 3, CY)
    for ex, ey in ((180,90),(196,150)): rect(d, ex-2, ey-2, 5, 5, MG)
    for kx, ky in ((150,60),(170,175)): rect(d, kx-3, ky-3, 6, 6, GD)
    text_center(d, "L01 碎片带", 60, CY, 2)
    return im

imgs = [draw_dirtest(), draw_title(), draw_lvlsel(), draw_screen()]
labels = ["方向自检首屏 / DIR TEST", "标题页 / 难度+方向设置", "关卡选择 / MISSIONS", "L01 游玩 HUD"]
canvas = Image.new("RGB", (W, H*len(imgs) + 26*len(imgs)), (4, 6, 13))
d = ImageDraw.Draw(canvas)
for i, (im, lb) in enumerate(zip(imgs, labels)):
    y = i*(H+26)
    d.text((8, y+5), lb + "  (firmware source coords - " + DIR_TAG + ")", font=c565_label(10, True), fill=GD)
    canvas.paste(im, (0, y+26))
canvas.save(OUT)
print("wrote", OUT, canvas.size, "glyphs", len(CJK))
