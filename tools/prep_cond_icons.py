#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 V18 五枚调料徽章（绿幕 2K，参考原有技能图标画风重做）抠成透明底，
归一化到 220x220，输出到 build/guichu_art/icons/，供 gen_guichu_assets.py
缩成 40x40 RGB565A8。

V18 画风锚点＝游戏原有技能/菜品徽章：圆角方形细金雕花框 + 深棕皮革底 +
写实厚涂食物主体（非 Q 版拟人）。色键沿用 normalize_guichu_icons.py 的
g-max(r,b) 方案，另做 despill 去绿边。
"""
from PIL import Image
import numpy as np
import os


def erode3(a):
    """3x3 最小值腐蚀（不依赖 cv2）。"""
    out = a.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            shifted = np.roll(np.roll(a, dy, axis=0), dx, axis=1)
            out = np.minimum(out, shifted)
    return out

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "guichu_art", "icons", "cond_new2")
OUT = os.path.join(ROOT, "build", "guichu_art", "icons")
CANVAS = 220
PAD = 6

# 源文件名 -> 输出文件名（与 gen_guichu_assets.py ICON_NAMES 对应）
PAIRS = [
    ("调料原味重做.png", "ico调料原味_透明.png"),
    ("调料麻辣重做.png", "ico调料麻辣_透明.png"),
    ("调料蜂蜜重做.png", "ico调料蜂蜜_透明.png"),
    ("调料青柠重做.png", "ico调料青柠_透明.png"),
    ("调料苦胆重做.png", "ico调料苦胆_透明.png"),
]


def chroma_key(im):
    arr = np.array(im.convert("RGB")).astype(np.float32)
    r, g, b = arr[:, :, 0], arr[:, :, 1], arr[:, :, 2]
    green_score = g - np.maximum(r, b)
    # 绿幕得分低=>不透明，高=>透明。阈值按采样 35~83 设定
    alpha = np.clip((55.0 - green_score) / 40.0 * 255.0, 0, 255)
    # despill：去掉主体边缘残留的绿色
    spill = np.clip(g - np.maximum(r, b), 0, None)
    mix = np.clip((255 - alpha) / 180.0, 0, 1)
    g2 = g - spill * mix * 0.95
    r2 = r - spill * mix * 0.25
    out = np.dstack([np.clip(r2, 0, 255), np.clip(g2, 0, 255), b, alpha]).astype(np.uint8)
    return Image.fromarray(out, "RGBA")


def normalize(im):
    bb = im.getchannel("A").getbbox()
    if not bb:
        raise RuntimeError("全透明，抠图失败")
    crop = im.crop(bb)
    # alpha 腐蚀 1px 去绿边
    ca = erode3(np.array(crop.getchannel("A")))
    crgba = np.array(crop)
    crgba[:, :, 3] = ca
    crop = Image.fromarray(crgba, "RGBA")
    bb2 = crop.getchannel("A").getbbox()
    if bb2:
        crop = crop.crop(bb2)
    cw, ch = crop.size
    scale = (CANVAS - 2 * PAD) / max(cw, ch)
    nw, nh = max(1, int(cw * scale)), max(1, int(ch * scale))
    crop = crop.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    canvas.paste(crop, ((CANVAS - nw) // 2, (CANVAS - nh) // 2))
    return canvas


def main():
    for src, dst in PAIRS:
        p = os.path.join(SRC, src)
        if not os.path.exists(p):
            raise SystemExit("缺少源文件: " + p)
        raw = chroma_key(Image.open(p))
        out = normalize(raw)
        op = os.path.join(OUT, dst)
        out.save(op)
        print("%s -> %s  bbox=%s" % (src, dst, raw.getchannel("A").getbbox()))
    print("完成 5 枚调料图标透明底")


if __name__ == "__main__":
    main()
