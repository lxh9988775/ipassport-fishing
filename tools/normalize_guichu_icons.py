#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""统一鬼厨图标视觉大小 + 处理新炸鸡图标。

问题根因：AI 生成的徽章在 220x220 画布里主体占比不一（醉吻8%/砸杯24% vs 红烧肉53%），
统一缩到 40px 后视觉大小差一大截（用户："图标太小/大小不一"）。

做法：对每张 _透明.png 按 alpha bbox 裁紧到主体，等比缩放后居中放到 220x220 透明画布，
让所有徽章主体都撑满同样大小。图标生成脚本再缩到 40x40 即可视觉等大。

炸鸡图标：原图绿幕 + 右下 AI 水印，需先色键抠绿 + 裁掉水印角。
"""
from PIL import Image
import numpy as np
import cv2
import os

ART = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "build", "guichu_art", "icons")
CANVAS = 220
PAD = 6  # 主体四周留白，避免贴边

ICON_FILES = [
    "ico看穿_透明.png", "ico砸杯_透明.png", "ico醉吻_透明.png", "ico清口_透明.png",
    "ico魔鬼椒_透明.png", "ico清汤_透明.png", "ico红烧肉_透明.png",
]


def chroma_and_crop_chicken():
    """炸鸡原图：绿幕抠图 + 裁掉右下角 AI 水印，输出 ico炸鸡_透明.png。"""
    src = os.path.join(ART, "炸鸡徽章.png")
    if not os.path.exists(src):
        return False
    im = Image.open(src).convert("RGB")
    arr = np.array(im).astype(np.float32)
    r, g, b = arr[:, :, 0], arr[:, :, 1], arr[:, :, 2]
    green_score = g - np.maximum(r, b)
    alpha = np.clip((60.0 - green_score) / 45.0 * 255.0, 0, 255)
    spill = np.clip(g - np.maximum(r, b), 0, None)
    mix = np.clip((255 - alpha) / 180.0, 0, 1)
    g2 = g - spill * mix * 0.9
    out = np.dstack([r, np.clip(g2, 0, 255), b, alpha]).astype(np.uint8)
    img = Image.fromarray(out, "RGBA")
    # 右下角 AI 生成水印：裁掉底部约 8% + 右侧约 22%（水印在右下角）
    w, h = img.size
    img = img.crop((0, 0, w, int(h * 0.90)))
    img.save(os.path.join(ART, "ico炸鸡_透明.png"))
    print("炸鸡图标已抠图裁水印:", img.size)
    return True


def normalize(fname):
    p = os.path.join(ART, fname)
    im = Image.open(p).convert("RGBA")
    bb = im.getchannel("A").getbbox()
    if not bb:
        print("  [跳过] 全透明:", fname)
        return
    crop = im.crop(bb)
    # 去绿边：alpha 腐蚀 1px，去掉色键残留的绿色描边（放大后会很明显）
    ca = np.array(crop.getchannel("A"))
    ca = cv2.erode(ca, np.ones((3, 3), np.uint8), iterations=1)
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
    canvas.save(p)
    print("  %s: bbox%s -> 主体填满 %dx%d" % (fname, bb, nw, nh))


if __name__ == "__main__":
    print("=== 炸鸡图标 ===")
    chroma_and_crop_chicken()
    print("=== 统一所有图标主体大小 ===")
    for f in ICON_FILES + ["ico炸鸡_透明.png"]:
        normalize(f)
    print("完成。")
