#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_mosquito_assets.py - 烘焙「别让蚊子活到第100关」240x320 板子美术资产并输出 LVGL v9 C 数组。

与 build/mosquito_ui/灯下拍蚊_水墨试玩版V3.html 同源坐标：
  试玩版 360x480 → 板子 240x320，缩放系数 S = 2/3。
  不透明全屏图 = RGB565；透明小精灵 = RGB565A8 最小包围盒。
  运行期禁止 LVGL 缩放，尺寸已在烘焙期确定。

输出：build/mosquito_art/*.png + assets/mosquito_assets.c / .h
"""
import math
import os
import random
import sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "mosquito_ui")
LANG = "zh"
ART = os.path.join(ROOT, "build", "mosquito_art")
OUT_C = os.path.join(ROOT, "assets", "mosquito_assets.c")
OUT_H = os.path.join(ROOT, "assets", "mosquito_assets.h")
KAI = r"C:/Windows/Fonts/simkai.ttf"
BRUSH = r"C:/Windows/Fonts/STXINGKA.TTF"  # 华文行楷，封面主标题毛笔字体


def set_lang(lang):
    """zh=中文默认构建；en=独立英文默认构建（资产与 C 数组分文件，不覆盖中文版）"""
    global LANG, ART, OUT_C, OUT_H
    LANG = lang
    if lang == "en":
        ART = os.path.join(ROOT, "build", "mosquito_art_en")
        OUT_C = os.path.join(ROOT, "assets", "mosquito_assets_en.c")
        OUT_H = os.path.join(ROOT, "assets", "mosquito_assets_en.h")
    else:
        ART = os.path.join(ROOT, "build", "mosquito_art")
        OUT_C = os.path.join(ROOT, "assets", "mosquito_assets.c")
        OUT_H = os.path.join(ROOT, "assets", "mosquito_assets.h")

S = 2.0 / 3.0
W, H = 240, 320
HUD = 33 * S
BAR = 72 * S
ARM_Y = 372 * S
BUMPS = [100 * S, 180 * S, 260 * S]
INK = (36, 31, 26)
INK_DEEP = (27, 23, 19)
RED = (197, 68, 47)
MIST = (122, 110, 92)
FONT = lambda px: ImageFont.truetype(KAI, max(8, int(round(px))))
BRUSH_FONT = lambda px: ImageFont.truetype(BRUSH, max(8, int(round(px))))


def P(x, y):
    return (x * S, y * S)


def quad(draw, p0, p1, p2, fill, width):
    pts = []
    for i in range(25):
        t = i / 24.0
        u = 1 - t
        x = u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0]
        y = u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1]
        pts.append((x, y))
    draw.line(pts, fill=fill, width=max(1, int(round(width))), joint="curve")


def cubic(draw, p0, p1, p2, p3, fill, width):
    pts = []
    for i in range(31):
        t = i / 30.0
        u = 1 - t
        x = u ** 3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t ** 3 * p3[0]
        y = u ** 3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t ** 3 * p3[1]
        pts.append((x, y))
    draw.line(pts, fill=fill, width=max(1, int(round(width))), joint="curve")


def make_paper():
    """复刻 V3 宣纸底：暖米渐变 + 水渍 + 纸纹 + 暗角"""
    im = Image.new("RGB", (W, H))
    px = im.load()
    for y in range(H):
        f = y / H
        for x in range(W):
            g = x / W * 0.18 + f * 0.82
            r = int(247 + (236 - 247) * g)
            gg = int(239 + (223 - 239) * g)
            b = int(220 + (195 - 220) * g)
            px[x, y] = (r, gg, b)
    over = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    od = ImageDraw.Draw(over)
    blobs = [
        (64 * S, 96 * S, 130 * S, (198, 180, 142, 51)),
        (300 * S, 310 * S, 150 * S, (184, 172, 140, 41)),
        (150 * S, 420 * S, 140 * S, (196, 174, 132, 36)),
        (255 * S, 52 * S, 110 * S, (170, 178, 164, 31)),
        (28 * S, 286 * S, 90 * S, (170, 185, 172, 26)),
    ]
    for cx, cy, r, col in blobs:
        for k in range(10, 0, -1):
            rr = r * k / 10
            a = int(col[3] * (1 - (k - 1) / 10) * 0.22)
            od.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), fill=(col[0], col[1], col[2], a))
    rng = random.Random(20261225)
    for _ in range(1800):
        x, y = rng.random() * W, rng.random() * H
        a = int((0.015 + rng.random() * 0.025) * 255)
        col = (110, 88, 52, a) if rng.random() > 0.45 else (255, 252, 242, int(a * 1.5))
        od.rectangle((x, y, x + 1 + rng.random() * 1.1, y + 1), fill=col)
    for _ in range(120):
        x, y = rng.random() * W, rng.random() * H
        a = int((0.03 + rng.random() * 0.05) * 255)
        quad(od, (x, y), (x + (rng.random() - .5) * 24, y + (rng.random() - .5) * 13),
             (x + (rng.random() - .5) * 42, y + (rng.random() - .5) * 16), (112, 90, 58, a), 0.7)
    im = Image.alpha_composite(im.convert("RGBA"), over)
    # 暗角
    vig = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    vd = ImageDraw.Draw(vig)
    for k in range(18, 0, -1):
        inset = k * 3
        a = int(0.16 * 255 * (1 - (k - 1) / 18) * 0.16)
        vd.rounded_rectangle((inset, inset, W - inset, H - inset), radius=20,
                             outline=(120, 92, 46, a), width=3)
    return Image.alpha_composite(im, vig).convert("RGB")


def draw_verse(draw, cx, y0, text, size, alpha):
    f = FONT(size * S)
    a = int(255 * alpha)
    for i, ch in enumerate(text):
        draw.text((cx, y0 + i * size * S * 1.08), ch, font=f,
                  fill=(INK_DEEP[0], INK_DEEP[1], INK_DEEP[2], a), anchor="mm")


def draw_seal(draw, cx, cy, size, alpha):
    a = alpha
    sz = size * S
    r = sz * 0.14
    draw.rounded_rectangle((cx - sz / 2, cy - sz / 2, cx + sz / 2, cy + sz / 2),
                           radius=r, fill=(RED[0], RED[1], RED[2], int(255 * a)))
    draw.rounded_rectangle((cx - sz / 2 + 1.6, cy - sz / 2 + 1.6,
                            cx + sz / 2 - 1.6, cy + sz / 2 - 1.6),
                           radius=r * 0.6, outline=(255, 246, 228, int(217 * a)), width=1)
    seal_txt = "!" if LANG == "en" else "啪"
    draw.text((cx, cy + sz * 0.04), seal_txt, font=FONT(size * S * 0.6),
              fill=(255, 243, 222, int(255 * a)), anchor="mm")


def draw_arm(draw):
    quad(draw, P(42, ARM_Y / S + 11), P(180, ARM_Y / S - 5), P(318, ARM_Y / S + 11),
         (60, 50, 40, 77), 2 * S)
    quad(draw, P(48, ARM_Y / S + 17), P(180, ARM_Y / S + 3), P(312, ARM_Y / S + 17),
         (60, 50, 40, 31), 1.1 * S)
    for bx in BUMPS:
        r = 7 * S
        draw.ellipse((bx - r, ARM_Y - 2 - r, bx + r, ARM_Y - 2 + r),
                     outline=(60, 50, 40, 38), width=1)


def draw_dot_layer():
    """已拍过节点的朱红小点 10x10 RGBA，中心 (5,5)"""
    im = Image.new("RGBA", (10, 10), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = 3.0
    d.ellipse((5 - r, 5 - r, 5 + r, 5 + r), fill=(RED[0], RED[1], RED[2], 217))
    return im


def draw_bump_layer(alpha_mul=1.0):
    """朱砂红疙瘩 26x26 RGBA，中心 (13,13)"""
    sz = 26
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    c = sz / 2
    for k in range(10, 0, -1):
        r = k * S * 1.5
        a = int(255 * 0.32 * alpha_mul * (1 - (k - 1) / 10) * 0.35)
        d.ellipse((c - r, c - r, c + r, c + r), fill=(RED[0], RED[1], RED[2], a))
    rx, ry = 5.2 * S, 4.8 * S
    d.ellipse((c - rx, c - ry, c + rx, c + ry), fill=(RED[0], RED[1], RED[2], int(255 * alpha_mul)))
    hr = 1.5 * S
    d.ellipse((c - 1.6 * S - hr, c - 1.7 * S - hr, c - 1.6 * S + hr, c - 1.7 * S + hr),
              fill=(255, 236, 224, int(140 * alpha_mul)))
    return im


COIL_SZ = 88  # 盘香包围盒边长（烘焙固件用 88，高清海报可覆盖）
K = 1.0       # 相对固件 S=2/3 的线宽倍率（高清海报覆盖）


def draw_coil(cx, cy, R, turns, prog, urgent=False):
    """盘香燃烧帧，包围盒 COIL_SZ x COIL_SZ，prog=0 未烧 / 1 烧尽"""
    sz = COIL_SZ
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    ox, oy = sz / 2 - cx, sz / 2 - cy
    N = 360
    pts = []
    for i in range(N + 1):
        t = i / N
        ang = math.pi * 0.75 + t * math.pi * 2 * turns
        rr = R * (0.10 + 0.90 * t)
        wob = (0.65 * math.sin(t * 37) + 0.35 * math.cos(t * 23)) * K
        pts.append((cx + math.cos(ang) * (rr + wob) + ox,
                    cy + math.sin(ang) * (rr + wob) * 0.86 + oy))
    burn = int(N * (1 - prog))
    w1 = max(1, int(round(K)))
    if burn < N:
        # 香灰淡虚线
        for i in range(burn, N, 5):
            j = min(N, i + 2)
            d.line([pts[i], pts[j]], fill=(90, 80, 70, 72), width=w1)
    if burn > 0:
        sub = pts[:burn + 1]
        d.line(sub, fill=(48, 42, 36, 224), width=max(1, int(round(3 * K))), joint="curve")
        d.line([(x + 0.8 * K, y + 0.6 * K) for x, y in sub], fill=(48, 42, 36, 70), width=w1)
    if prog < 0.999:
        e = pts[max(0, min(N, burn))]
        hr = (15 if urgent else 11) * S
        for k in range(6, 0, -1):
            r = hr * k / 6
            d.ellipse((e[0] - r, e[1] - r, e[0] + r, e[1] + r),
                      fill=(RED[0], RED[1], RED[2], int(255 * 0.62 * (1 - (k - 1) / 6) * 0.28)))
        er = (4.0 if urgent else 3.2) * S
        d.ellipse((e[0] - er, e[1] - er, e[0] + er, e[1] + er), fill=(RED[0], RED[1], RED[2], 255))
        sw = math.sin(prog * 14) * 5 * S
        cubic(d, (e[0], e[1] - 3 * S), (e[0] + 6 * S + sw, e[1] - 13 * S),
              (e[0] - 8 * S + sw, e[1] - 22 * S), (e[0] + 3 * S + sw * 1.4, e[1] - 34 * S),
              (90, 80, 70, 92 if urgent else 68), w1)
        cubic(d, (e[0] + 2 * S, e[1] - 3 * S), (e[0] - 4 * S - sw, e[1] - 12 * S),
              (e[0] + 9 * S - sw, e[1] - 20 * S), (e[0] - 2 * S - sw, e[1] - 30 * S),
              (90, 80, 70, 38), w1)
    return im


def draw_trail(draw, pts, upto, alpha, start=1, fade_early=False):
    upto = min(upto, len(pts) - 1)
    for i in range(max(1, start), upto + 1):
        a, b = pts[i - 1], pts[i]
        seg = (0.30 + 0.70 * (i - start) / max(1, upto - start)) if fade_early else 1.0
        mx = (a[0] + b[0]) / 2
        my = (a[1] + b[1]) / 2 + ((i % 2) * -7 + 7)
        quad(draw, a, (mx, my), b, (48, 42, 36, int(255 * alpha * seg * 0.52)), 2.5 * S)
        quad(draw, (a[0] + 1.5 * S, a[1] + 2.5 * S), (mx + 2 * S, my + 3 * S),
             (b[0] - 1 * S, b[1] + 3 * S), (48, 42, 36, int(255 * alpha * seg * 0.18)), 1.1 * S)


def draw_arrow(direction):
    """手绘墨箭头 20x20 RGBA，direction=-1 上 / +1 下"""
    im = Image.new("RGBA", (20, 20), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    s = -1 if direction < 0 else 1
    x, y = 10, 10
    quad(d, (x + 0.6 * S, y - s * 10 * S), (x - 1.4 * S, y), (x + 0.4 * S, y + s * 10 * S),
         (INK[0], INK[1], INK[2], 240), 2.6 * S)
    d.line([(x - 5.4 * S, y + s * 5 * S), (x + 0.4 * S, y + s * 11 * S),
            (x + 6.2 * S, y + s * 4.6 * S)], fill=(INK[0], INK[1], INK[2], 240), width=2)
    return im


def make_burst(p):
    """墨滴炸开 160x160 RGBA，p=0..1，中心 (80,80)"""
    sz = 160
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rng = random.Random(20261225)
    drops = []
    for i in range(20):
        a = rng.random() * math.pi * 2
        sp = 62 + rng.random() * 200
        drops.append((math.cos(a) * sp, math.sin(a) * sp - 18,
                      1.6 + rng.random() * 5.4, 0.55 + rng.random() * 0.4, rng.random() < 0.22))
    age = p * 0.85
    R = (14 + p * 42) * S
    for k in range(10, 0, -1):
        r = R * k / 10
        a = int(255 * 0.62 * (1 - p) * (1 - (k - 1) / 10) * 0.3)
        d.ellipse((80 - r, 80 - r, 80 + r, 80 + r), fill=(INK_DEEP[0], INK_DEEP[1], INK_DEEP[2], a))
    for i in range(7):
        a = i / 7 * math.pi * 2 + 0.4
        r1 = (7 + p * 14) * S
        r2 = (13 + p * 38) * S
        d.line([(80 + math.cos(a) * r1, 80 + math.sin(a) * r1),
                (80 + math.cos(a) * r2, 80 + math.sin(a) * r2)],
               fill=(INK_DEEP[0], INK_DEEP[1], INK_DEEP[2], int(255 * 0.32 * (1 - p))),
               width=max(1, int(round(1.4 * S))))
    for vx, vy, rr, op, is_red in drops:
        px = 80 + vx * S * age
        py = 80 + (vy * S * age + 120 * S * age * age)
        ang = math.atan2(vy + 240 * age, vx)
        rx = rr * S * (1 + p * 0.5) * (1 - p * 0.35)
        ry = rr * 1.28 * S * (1 - p * 0.35)
        col = RED if is_red else INK_DEEP
        # 用短粗线近似椭圆方向
        d.line([(px - math.cos(ang) * rx, py - math.sin(ang) * rx),
                (px + math.cos(ang) * rx, py + math.sin(ang) * rx)],
               fill=(col[0], col[1], col[2], int(255 * op * (1 - p * 0.92))),
               width=max(2, int(round(ry * 1.4))))
        d.ellipse((px - ry, py - ry, px + ry, py + ry),
                  fill=(col[0], col[1], col[2], int(255 * op * (1 - p * 0.92))))
    return im


def scale_sprite(fn, width_px):
    im = Image.open(os.path.join(SRC, fn)).convert("RGBA")
    w, h = im.size
    nh = int(round(width_px * h / w))
    im = im.resize((width_px, nh), Image.LANCZOS)
    bb = im.getbbox()
    if bb:
        im = im.crop(bb)
    return im


def paste_rgba(base_rgba, sprite, cx, cy):
    x = int(round(cx - sprite.width / 2))
    y = int(round(cy - sprite.height / 2))
    base_rgba.alpha_composite(sprite, (x, y))


def build_images():
    os.makedirs(ART, exist_ok=True)
    paper = make_paper()
    mosq_files = ["sp_kid_fly_s.png", "sp_m2.png", "sp_m3.png", "sp_m4.png"]
    mosqs = [scale_sprite(fn, 48) for fn in mosq_files]
    small_mosqs = [scale_sprite(fn, 36) for fn in mosq_files]
    front = scale_sprite("sp_kid_front_s.png", 32)
    bump = draw_bump_layer()
    dot = draw_dot_layer()
    coil_frames = []
    for k in range(16):
        coil_frames.append(draw_coil(290 * S, 336 * S, 40 * S, 3.0, k / 15.0, urgent=(k >= 12)))
    arrow_up, arrow_down = draw_arrow(-1), draw_arrow(1)
    bursts = [make_burst(p) for p in (0.18, 0.50, 0.82)]

    # 1) 游戏底图：宣纸 + 淡装饰 + 手背 + 靶位（盘香与蚊子动态叠加）
    bg = paper.convert("RGBA")
    bd = ImageDraw.Draw(bg)
    if LANG == "en":
        draw_seal(bd, 312 * S, 178 * S, 22, 0.16)
    else:
        draw_verse(bd, 312 * S, 82 * S, "墨影留痕", 19, 0.16)
        draw_seal(bd, 312 * S, 178 * S, 22, 0.16)
    draw_arm(bd)
    bg.convert("RGB").save(os.path.join(ART, "mq_bg.png"))

    # 2) 封面：完整水墨主视觉
    cover = paper.convert("RGBA")
    cd = ImageDraw.Draw(cover)
    if LANG == "en":
        draw_seal(cd, 312 * S, 178 * S, 22, 1.0)
    else:
        draw_verse(cd, 312 * S, 82 * S, "墨影留痕", 19, 1.0)
        draw_seal(cd, 312 * S, 178 * S, 22, 1.0)
    cover.alpha_composite(coil_frames[0], (int(290 * S - 44), int(300 * S - 44)))
    cd = ImageDraw.Draw(cover)
    if LANG == "en":
        # 英文手写毛笔标题（华文行楷英文斜体，三行，100 朱红点题）
        cx = W / 2
        cd.text((cx, 36), "Don't Let the", font=BRUSH_FONT(24), fill=INK_DEEP, anchor="mm")
        cd.text((cx, 70), "Mosquito", font=BRUSH_FONT(40), fill=INK_DEEP, anchor="mm")
        segs = [("Reach ", BRUSH_FONT(32), INK_DEEP),
                ("100", BRUSH_FONT(36), RED)]
        total = sum(f.getlength(t) for t, f, _ in segs)
        x = cx - total / 2
        for txt, f, col in segs:
            cd.text((x, 102), txt, font=f, fill=col, anchor="lm")
            x += f.getlength(txt)
        cd.text((cx, 125), "Trace the ink · Beat the incense",
                font=BRUSH_FONT(11), fill=MIST, anchor="mm")
    else:
        # 毛笔主标题：华文行楷，两行排布，「100」朱红点题
        cx = 152 * S
        cd.text((cx, 43), "别让蚊子", font=BRUSH_FONT(42), fill=INK_DEEP, anchor="mm")
        segs = [("活到第", BRUSH_FONT(32), INK_DEEP),
                ("100", BRUSH_FONT(36), RED),
                ("关", BRUSH_FONT(32), INK_DEEP)]
        total = sum(f.getlength(t) for t, f, _ in segs)
        x = cx - total / 2
        for txt, f, col in segs:
            cd.text((x, 84), txt, font=f, fill=col, anchor="lm")
            x += f.getlength(txt)
        cd.text((cx, 120), "飞完留下墨线 · 香尽前拍死蚊子", font=FONT(12), fill=MIST, anchor="mm")
    demo = [P(92, 302), P(134, 266), P(176, 292), P(212, 246)]
    draw_trail(cd, demo, 3, 0.9)
    paste_rgba(cover, front, 52 * S, 398 * S)
    paste_rgba(cover, bump, 84 * S, 412 * S)
    paste_rgba(cover, mosqs[0], 228 * S, 236 * S)
    cover.convert("RGB").save(os.path.join(ART, "mq_cover.png"))

    # 3) 结束页：宣纸 + 淡装饰 + 手背 + 三个红疙瘩
    over = paper.convert("RGBA")
    od = ImageDraw.Draw(over)
    if LANG == "en":
        draw_seal(od, 312 * S, 178 * S, 22, 0.45)
    else:
        draw_verse(od, 312 * S, 82 * S, "墨影留痕", 19, 0.45)
        draw_seal(od, 312 * S, 178 * S, 22, 0.45)
    draw_arm(od)
    for bx in BUMPS:
        paste_rgba(over, bump, bx, ARM_Y - 2)
    od = ImageDraw.Draw(over)
    if LANG == "en":
        od.text((W / 2, 112 * S), "BITTEN!", font=BRUSH_FONT(34), fill=RED, anchor="mm")
    else:
        od.text((W / 2, 112 * S), "被叮满啦", font=FONT(34), fill=RED, anchor="mm")
    over.convert("RGB").save(os.path.join(ART, "mq_over.png"))

    # 输出透明素材
    for i, m in enumerate(mosqs):
        m.save(os.path.join(ART, "mq_mosq_%d.png" % i))
    for i, m in enumerate(small_mosqs):
        m.save(os.path.join(ART, "mq_ms_%d.png" % i))
    front.save(os.path.join(ART, "mq_front.png"))
    bump.save(os.path.join(ART, "mq_bump.png"))
    dot.save(os.path.join(ART, "mq_dot.png"))
    for i, b in enumerate(bursts):
        b.save(os.path.join(ART, "mq_burst_%d.png" % i))
    for i, c in enumerate(coil_frames):
        c.save(os.path.join(ART, "mq_coil_%02d.png" % i))
    arrow_up.save(os.path.join(ART, "mq_arrow_up.png"))
    arrow_down.save(os.path.join(ART, "mq_arrow_down.png"))
    return mosqs, front, bump, dot, coil_frames, bursts, arrow_up, arrow_down


def c_array(vals, per_line=16):
    return "\n".join("    " + ",".join(str(v) for v in vals[i:i + per_line]) + ","
                     for i in range(0, len(vals), per_line))


def emit(parts, index, name, path, fmt):
    im = Image.open(path)
    if fmt == "rgb565":
        im = im.convert("RGB")
    else:
        im = im.convert("RGBA")
    tw, th = im.size
    rgb_data = []
    alpha_data = []
    for r, g, b, *rest in im.getdata():
        a = rest[0] if rest else 255
        v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        rgb_data.append(v & 0xFF)
        rgb_data.append((v >> 8) & 0xFF)
        if fmt == "rgb565a8":
            alpha_data.append(a & 0xFF)
    # LVGL v9 RGB565A8 为两平面：前 w*h*2 字节 RGB565，后 w*h 字节 A8（非逐像素交错）
    data = rgb_data + alpha_data
    cf = "LV_COLOR_FORMAT_RGB565" if fmt == "rgb565" else "LV_COLOR_FORMAT_RGB565A8"
    parts.append("/* ---- %s  %dx%d  %s ---- */" % (name, tw, th, fmt))
    parts.append("static const uint8_t %s_map[%d] = {" % (name, len(data)))
    parts.append(c_array(data))
    parts.append("};")
    parts.append("")
    parts.append("const lv_image_dsc_t %s_dsc = {" % name)
    parts.append("    .header.magic = LV_IMAGE_HEADER_MAGIC,")
    parts.append("    .header.cf = %s," % cf)
    parts.append("    .header.w = %d," % tw)
    parts.append("    .header.h = %d," % th)
    parts.append("    .header.stride = %d," % (tw * 2))
    parts.append("    .data_size = sizeof(%s_map)," % name)
    parts.append("    .data = %s_map," % name)
    parts.append("};")
    parts.append("")
    index.append((name, tw, th, fmt))
    return len(data)


def main():
    lang = "en" if "--lang" in sys.argv and sys.argv[sys.argv.index("--lang") + 1] == "en" else "zh"
    set_lang(lang)
    build_images()
    names = []
    # 不透明全屏图（RGB565，运行期零 alpha 混合）
    names += [("mq_bg", "mq_bg.png", "rgb565"),
              ("mq_cover", "mq_cover.png", "rgb565"),
              ("mq_over", "mq_over.png", "rgb565")]
    # 透明小精灵（RGB565A8）
    names += [("mq_mosq_%d" % i, "mq_mosq_%d.png" % i, "rgb565a8") for i in range(4)]
    names += [("mq_ms_%d" % i, "mq_ms_%d.png" % i, "rgb565a8") for i in range(4)]
    names += [("mq_front", "mq_front.png", "rgb565a8"),
              ("mq_bump", "mq_bump.png", "rgb565a8"),
              ("mq_dot", "mq_dot.png", "rgb565a8")]
    names += [("mq_burst_%d" % i, "mq_burst_%d.png" % i, "rgb565a8") for i in range(3)]
    names += [("mq_coil_%02d" % i, "mq_coil_%02d.png" % i, "rgb565a8") for i in range(16)]
    names += [("mq_arrow_up", "mq_arrow_up.png", "rgb565a8"),
              ("mq_arrow_down", "mq_arrow_down.png", "rgb565a8")]

    parts = [
        "/* 本文件由 tools/gen_mosquito_assets.py 自动生成，请勿手改。",
        " * 与 build/mosquito_ui/灯下拍蚊_水墨试玩版V3.html 同源坐标（360x480 → 240x320）。",
        " * 不透明全屏底=RGB565；透明小精灵=RGB565A8 最小包围盒；运行期禁止缩放。",
        " */",
        '#include "mosquito_assets.h"',
        "",
    ]
    index, total = [], 0
    for name, fn, fmt in names:
        total += emit(parts, index, name, os.path.join(ART, fn), fmt)
    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write("\n".join(parts) + "\n")
    hparts = ["/* 本文件由 tools/gen_mosquito_assets.py 自动生成，请勿手改。 */",
              "#ifndef MOSQUITO_ASSETS_H", "#define MOSQUITO_ASSETS_H",
              '#include "lvgl.h"', ""]
    for name, tw, th, fmt in index:
        hparts.append("extern const lv_image_dsc_t %s_dsc;" % name)
    hparts += ["", "#endif"]
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write("\n".join(hparts) + "\n")
    print("生成 %d 张贴图，C 数组 %.2f MB" % (len(index), total / 1024 / 1024))
    print("输出:", OUT_C, OUT_H)


if __name__ == "__main__":
    main()
