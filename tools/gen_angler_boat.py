#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把「小人坐船扬杆」像素素材烘焙成固件 sprite（ARGB8888，最小包围盒）。

素材是一次性生成的纯白底 16bit 像素图，这里做：抠白底 -> 缩到 76x52 ->
LVGL 内存序 B,G,R,A 的 C 数组。仅产资源，不碰玩法。
"""
import os
import sys
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "fishing")
SRC = ("C:/Users/8605464/Desktop/AIpassport/generated-images/"
       "16_bit_pixel_art_game_sprite___2026-12-02T06-41-47.png")
W, H = 76, 52


def argb8888_bytes(img):
    a = np.asarray(img.convert("RGBA"))
    return a[..., [2, 1, 0, 3]].tobytes()  # LVGL 内存序 B,G,R,A


def fmt_bytes(data, per_line=16):
    return "\n".join(
        "    " + ", ".join("0x%02X" % b for b in data[i:i + per_line]) + ","
        for i in range(0, len(data), per_line)
    )


def main():
    os.makedirs(OUT, exist_ok=True)
    im = Image.open(SRC).convert("RGBA")
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            m = min(r, g, b)
            if m > 245:
                px[x, y] = (r, g, b, 0)
            elif m > 205:
                px[x, y] = (r, g, b, int((255 - m) * 2.4))
    im = im.crop(im.getbbox())
    im = im.resize((W, H), Image.NEAREST)

    data = argb8888_bytes(im)
    cname = "angler_boat_map"
    body = [
        "// 本文件由 tools/gen_angler_boat.py 自动生成，请勿手工编辑。",
        "// 小人坐船扬杆 sprite（76x52，ARGB8888，最小包围盒透明图）",
        '#include "lvgl.h"', '#include "sonar_assets.h"', "",
        "static const uint8_t %s[] = {" % cname,
        fmt_bytes(data),
        "};", "",
        "const lv_image_dsc_t angler_boat = {",
        "    .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "    .header.cf = LV_COLOR_FORMAT_ARGB8888,",
        "    .header.w = %d," % W,
        "    .header.h = %d," % H,
        "    .header.stride = %d," % (W * 4),
        "    .data_size = sizeof(%s)," % cname,
        "    .data = %s," % cname,
        "};", "",
    ]
    with open(os.path.join(OUT, "angler_boat.c"), "w", encoding="utf-8", newline="\n") as fp:
        fp.write("\n".join(body))

    # header 追加 extern
    hp = os.path.join(OUT, "sonar_assets.h")
    txt = open(hp, encoding="utf-8").read()
    if "extern const lv_image_dsc_t angler_boat;" not in txt:
        txt = txt.replace("extern const lv_image_dsc_t sonar_bg;",
                          "extern const lv_image_dsc_t angler_boat;\nextern const lv_image_dsc_t sonar_bg;", 1)
        open(hp, "w", encoding="utf-8", newline="\n").write(txt)

    im.save("C:/Users/8605464/Desktop/AIpassport/build/cast_ref/angler_boat_sprite_check.png")
    print("angler_boat: %d bytes (%dx%d ARGB8888)" % (len(data), W, H))


if __name__ == "__main__":
    sys.exit(main())
