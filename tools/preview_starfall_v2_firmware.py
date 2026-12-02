#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""固件同源坐标预览：按 starfall.c 的 C565 颜色 + 320x240 横屏绘制公式出图。
方向由真机自检页锁定（NVS dir 0..3），固件提供 DIRS[4] 四种 MADCTL 组合；
本脚本读取 DIRS 表确保与固件同源。源码坐标 = 用户选定正确方向后看到的画面。
仅用于烧录前对比，标注为"固件源码坐标预览"，不冒充真机截图。"""
import os, re
from PIL import Image, ImageDraw, ImageFont

ROOT = r"C:\Users\8605464\Desktop\AIpassport"
OUT = os.path.join(ROOT, "build", "star_ui", "固件预览_关卡版.png")
os.makedirs(os.path.dirname(OUT), exist_ok=True)
W, H = 320, 240

# ---- 与固件同源：读 DIRS 表 ----
SRC = open(os.path.join(ROOT, "main", "starfall.c"), encoding="utf-8").read()
if "static const DirCfg DIRS[4]" not in SRC or "static void set_dir(int d)" not in SRC:
    raise RuntimeError("starfall.c 缺 DIRS[4]/set_dir —— 自检页方向机制缺失")
if "SCR_DIRTEST" not in SRC or 'nvs_get_i32(h, "dirlock"' not in SRC:
    raise RuntimeError("starfall.c 缺方向自检页/锁定机制")
DIRS_N = len(re.findall(r"\{true,\s*(?:true|false),\s*(?:true|false),", SRC))
if DIRS_N != 4:
    raise RuntimeError("DIRS 表应有 4 种方向，实际 %d" % DIRS_N)
DIR_TAG = "ORIENTATION: 4 modes, locked on-device (DIR 0..3)"

def c565(r, g, b):
    # 固件 C565 先算自然 RGB565 v，再交换高低字节存进 framebuffer。
    # SPI 按大端发送时交换被抵消，屏幕实际显示的是自然 RGB565 v 的颜色。
    # 因此预览直接用 v 拆回 (r,g,b)，不能再拿交换后的 sw 去拆。
    return (r & 0xF8, g & 0xFC, b & 0xF8)

CY = c565(0, 229, 255); MG = c565(255, 46, 136); GD = c565(255, 210, 63)
GR = c565(57, 255, 136); WH = c565(234, 246, 255); DIM = c565(7, 11, 26)
VT = c565(176, 107, 255); RD = c565(255, 90, 90)
PANEL = c565(14, 22, 48); GRID = c565(26, 36, 68); FAINT = c565(126, 144, 184)

def font(sz=11, bold=False):
    for p in (r"C:\Windows\Fonts\consolab.ttf" if bold else r"C:\Windows\Fonts\consola.ttf",
              r"C:\Windows\Fonts\arial.ttf"):
        if os.path.exists(p):
            try: return ImageFont.truetype(p, sz)
            except Exception: pass
    return ImageFont.load_default()

def draw_screen():
    im = Image.new("RGB", (W, H), DIM); d = ImageDraw.Draw(im)
    # 右侧关卡色条（每4行1段，与 render 一致）
    for y in range(0, H, 4):
        d.rectangle([W-6, y, W-1, y], fill=CY)
    # HUD 顶栏
    d.rectangle([0, 0, W-1, 27], fill=DIM)
    f = font(11, True)
    d.text((6, 4), "L01", font=f, fill=CY)
    d.text((6, 15), "DEBRIS", font=font(10), fill=WH)
    d.text((118, 4), "TIME ", font=f, fill=WH)
    d.text((148, 4), "48.3", font=f, fill=GD)
    d.rectangle([118, 17, 207, 22], fill=GRID)
    d.rectangle([118, 17, int(118 + 90 * 48.3 / 60), 22], fill=CY)
    d.text((218, 4), "CORE", font=f, fill=GD)
    d.text((254, 4), "5", font=f, fill=GD)
    d.text((268, 4), "/", font=f, fill=FAINT)
    d.text((276, 4), "8", font=f, fill=GD)
    d.text((218, 17), "SCORE", font=font(10), fill=WH)
    d.text((254, 17), "1240", font=font(10), fill=WH)
    d.text((118, 30), "x7", font=font(16, True), fill=MG)
    # 底栏
    d.rectangle([0, H-24, W-1, H-1], fill=DIM)
    for i in range(3):
        d.rectangle([8+i*12, H-17, 8+i*12+8, H-10], fill=GR if i < 2 else GRID)
    d.text((72, H-18), "PULSE", font=font(9), fill=MG)
    d.rectangle([110, H-17, 209, H-11], fill=GRID)
    d.rectangle([110, H-17, 210, H-11], fill=MG)
    d.text((220, H-18), "READY -2.5S", font=font(9), fill=MG)
    d.text((280, H-8), "STORM", font=font(9), fill=FAINT)
    # 飞船（左侧）
    sx, sy = 44, 120
    for yy in range(-9, 10):
        w = 9 - abs(yy)
        if w >= 0: d.line([sx-w, sy+yy, sx+w, sy+yy], fill=CY)
    d.rectangle([sx-1, sy-2, sx+5, sy+1], fill=WH)
    # 敌机（从右向左）
    for ex, ey, kind, col in [(250, 66, 0, GD), (262, 130, 1, CY), (238, 186, 2, MG)]:
        if kind == 0:
            d.polygon([(ex-10,ey+2),(ex-4,ey-7),(ex+4,ey-7),(ex+10,ey+2),(ex+6,ey+7),(ex-6,ey+7)], outline=col)
        elif kind == 1:
            d.polygon([(ex-8,ey),(ex,ey-8),(ex+8,ey),(ex,ey+8)], outline=col)
        else:
            d.polygon([(ex-9,ey),(ex,ey-9),(ex+9,ey),(ex,ey+9)], outline=col)
    # 子弹 + 敌弹
    for bx in (70, 96, 122): d.rectangle([bx-6, sy-1, bx+5, sy+1], fill=CY)
    for ex, ey in (180, 90), (196, 150):
        d.rectangle([ex-2, ey-2, ex+2, ey+2], fill=MG)
    # 星核
    for kx, ky in ((150, 60), (170, 175)):
        d.rectangle([kx-3, ky-3, kx+2, ky+2], fill=GD)
    # banner
    f2 = font(18, True)
    d.text((W//2, 60), "L01 DEBRIS", font=f2, fill=CY, anchor="mm")
    return im

def draw_title():
    im = Image.new("RGB", (W, H), DIM); d = ImageDraw.Draw(im)
    d.text((W//2, 36), "STARFALL", font=font(30, True), fill=CY, anchor="mm")
    d.text((W//2, 64), "LEVEL RUN", font=font(12), fill=MG, anchor="mm")
    d.text((48, 96), "DIFFICULTY", font=font(11), fill=FAINT)
    for i, nm in enumerate(("CRUISE", "STORM", "ABYSS")):
        x = 40 + i*84; sel = (i == 1)
        d.rectangle([x, 110, x+77, 129], fill=c565(40,34,10) if sel else PANEL,
                    outline=GD if sel else FAINT)
        d.text((x+39, 119), nm, font=font(11, sel), fill=GD if sel else FAINT, anchor="mm")
    d.text((W//2, 152), "UP/DOWN SELECT   OK NEXT", font=font(11), fill=WH, anchor="mm")
    d.text((W//2, 180), "HI 3200", font=font(11), fill=GD, anchor="mm")
    d.text((W//2, 208), "5 MISSIONS - 3 DIFFICULTIES", font=font(10), fill=FAINT, anchor="mm")
    return im

def draw_lvlsel():
    im = Image.new("RGB", (W, H), DIM); d = ImageDraw.Draw(im)
    d.text((W//2, 24), "SELECT MISSION", font=font(20, True), fill=CY, anchor="mm")
    names = ["DEBRIS", "GRAVITY", "WRECK", "METEOR", "CORE STORM"]
    times = [60, 55, 50, 50, 75]
    for i in range(5):
        y = 52 + i*28; sel = (i == 0)
        if sel:
            d.rectangle([36, y-2, 283, y+21], fill=c565(26,24,10), outline=GD)
        col = GD if sel else WH
        d.text((44, y+10), "L%02d" % (i+1), font=font(11), fill=col)
        d.text((84, y+10), names[i], font=font(11), fill=col)
        d.text((216, y+10), "T%d" % times[i], font=font(10), fill=col)
    d.text((W//2, 206), "UP/DOWN SELECT   OK START", font=font(11), fill=WH, anchor="mm")
    return im

def draw_dirtest():
    """方向自检页（真机开机第一屏，除非已锁定）。与 C 的 draw_dirtest 同坐标。"""
    im = Image.new("RGB", (W, H), DIM); d = ImageDraw.Draw(im)
    for x0, y0, col in ((6, 6, CY), (W-24, 6, RD), (6, H-24, GR), (W-24, H-24, GD)):
        d.rectangle([x0, y0, x0+17, y0+17], fill=col)
    d.text((W//2, 30), "ORIENTATION TEST", font=font(20, True), fill=WH, anchor="mm")
    d.text((W//2, 60), "TOP", font=font(40, True), fill=CY, anchor="mm")
    d.text((W//2, 108), "DIR 1/3  S+MY", font=font(20, True), fill=GD, anchor="mm")
    d.text((W//2, 140), "OK=CHANGE DIR", font=font(11), fill=WH, anchor="mm")
    d.text((W//2, 154), "HOLD OK=LOCK & PLAY", font=font(11), fill=GR, anchor="mm")
    d.text((W//2, 176), "BOTTOM", font=font(20, True), fill=MG, anchor="mm")
    d.text((W//2, 206), "S=swap MX=mirror-x MY=mirror-y", font=font(10), fill=FAINT, anchor="mm")
    return im

imgs = [draw_dirtest(), draw_title(), draw_lvlsel(), draw_screen()]
labels = ["DIR TEST - first boot (device orientation)", "TITLE - difficulty select", "MISSION select", "L01 gameplay HUD"]
canvas = Image.new("RGB", (W, H*len(imgs) + 26*len(imgs)), (4, 6, 13))
d = ImageDraw.Draw(canvas)
for i, (im, lb) in enumerate(zip(imgs, labels)):
    y = i*(H+26)
    d.text((8, y+5), lb + "  (firmware source coords - " + DIR_TAG + ")", font=font(10, True), fill=GD)
    canvas.paste(im, (0, y+26))
canvas.save(OUT)
print("wrote", OUT, canvas.size)
