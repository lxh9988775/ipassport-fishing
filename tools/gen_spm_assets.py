#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""《十八平米》固件美术资源生成器。

产物：assets/spm/spm_assets.c / .h —— 全 Flash 常量图，零运行期 RAM 拷贝。

格式（LVGL v9 / RGB565 16 位色深）：
  * 空屋背景：RGB565，uint16 小端，240x320，静态不透明，直接 memcpy 零混合。
  * 猫层（睁眼/闭眼）：RGB565A8 透明图。LVGL v9 顺序为 RGB565 平面 + alpha 平面；
    猫裁到最小包围盒（约 120x226），单帧 alpha 混合 ~27k 像素，C3 单核可承受。
    睁眼/闭眼两张同尺寸，运行时只 lv_img_set_src 切 src，不改尺寸不重建。

源素材来自 build/spm/（由唯一猫母版派生，禁止重新生图/第二张脸）：
  spm_room_empty.png  空屋夜色底（母版模糊压暗重建，无猫形）
  spm_cat_open_small.png / spm_cat_blink_small.png  猫睁眼/闭眼帧

改这些图后重跑本脚本即可，不需要动固件 C 代码。
"""
import os
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "spm")
OUT_DIR = os.path.join(ROOT, "assets", "spm")
OUT_C = os.path.join(OUT_DIR, "spm_assets.c")
OUT_H = os.path.join(OUT_DIR, "spm_assets.h")

W, H = 240, 320
# 猫裁切后的显示尺寸（保持原比例 138:260 ≈ 0.531）
# 猫缩小到门口场景尺寸：演示版里猫是房间中的小猫，不是占满上半屏的大头。
# 缩小还能减少 RGB565A8 透明层的像素数，降低 C3 的 alpha 混合开销。
CAT_W, CAT_H = 76, 143


def pack_rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def emit_dsc(f, name, cf, w, h, data_name):
    stride = w * 2  # RGB565A8 的 stride 按色彩平面字节计算
    # LVGL v9 图片解码/缓存依赖 data_size；缺字段=0 会导致图片被判无效、整图不绘制。
    # 余烬线 ember_assets.c 的每个 dsc 都显式写了 .data_size，本线此前漏掉 → 真机只剩默认主题框。
    data_size = w * h * (3 if cf == "RGB565A8" else 2)
    f.write("const lv_image_dsc_t %s = {\n" % name)
    f.write("    .header.magic = LV_IMAGE_HEADER_MAGIC,\n")
    f.write("    .header.cf = LV_COLOR_FORMAT_%s,\n" % cf)
    f.write("    .header.w = %d, .header.h = %d,\n" % (w, h))
    f.write("    .header.stride = %d,\n" % stride)
    f.write("    .data_size = %d,\n" % data_size)
    f.write("    .data = %s,\n" % data_name)
    f.write("};\n\n")


def emit_bg(f):
    im = Image.open(os.path.join(SRC, "spm_room_empty.png")).convert("RGB").resize((W, H), Image.LANCZOS)
    px = im.load()
    f.write("static const uint8_t spm_bg_map[%d] = {\n" % (W * H * 2))
    for y in range(H):
        f.write("    ")
        for x in range(W):
            v = pack_rgb565(*px[x, y])
            f.write("0x%02X,0x%02X," % (v & 0xFF, v >> 8))
        f.write("\n")
    f.write("};\n\n")
    emit_dsc(f, "spm_bg_dsc", "RGB565", W, H, "spm_bg_map")
    return W * H * 2


def emit_cat(f, src_name, map_name, dsc_name):
    im = Image.open(os.path.join(SRC, src_name)).convert("RGBA")
    # 裁掉四周全透明边（用 alpha 通道 bbox）
    a = im.getchannel("A")
    bb = a.getbbox()
    if bb:
        im = im.crop(bb)
    im = im.resize((CAT_W, CAT_H), Image.LANCZOS)
    px = im.load()
    # RGB565 平面（小端 uint16），随后 alpha 平面（每像素 1 字节）
    f.write("static const uint8_t %s[%d] = {\n" % (map_name, CAT_W * CAT_H * 3))
    f.write("    /* RGB565 plane */\n")
    for y in range(CAT_H):
        f.write("    ")
        for x in range(CAT_W):
            r, g, b, _ = px[x, y]
            v = pack_rgb565(r, g, b)
            f.write("0x%02X,0x%02X," % (v & 0xFF, v >> 8))
        f.write("\n")
    f.write("    /* Alpha plane */\n")
    for y in range(CAT_H):
        f.write("    ")
        for x in range(CAT_W):
            f.write("0x%02X," % px[x, y][3])
        f.write("\n")
    f.write("};\n\n")
    emit_dsc(f, dsc_name, "RGB565A8", CAT_W, CAT_H, map_name)
    return CAT_W * CAT_H * 3


def emit_none(f):
    """1x1 全透明 RGB565A8 图：猫走结局时切到它，代替 LV_OBJ_FLAG_HIDDEN。
    本工程真机上 HIDDEN 先隐藏再恢复会导致对象永久不绘制（余烬线踩过），
    可靠路径是 lv_img_set_src 切 1x1 图。"""
    f.write("static const uint8_t spm_none_map[3] = {0x00, 0x00, 0x00};\n")
    emit_dsc(f, "spm_none_dsc", "RGB565A8", 1, 1, "spm_none_map")


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    total = 0
    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write("/* 《十八平米》固件美术资源（生成文件，勿手改；改图重跑 tools/gen_spm_assets.py） */\n")
        f.write('#include "lvgl.h"\n\n')
        total += emit_bg(f)
        total += emit_cat(f, "spm_cat_open_small.png", "spm_cat_open_map", "spm_cat_open_dsc")
        total += emit_cat(f, "spm_cat_blink_small.png", "spm_cat_blink_map", "spm_cat_blink_dsc")
        emit_none(f)
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write("/* 《十八平米》固件美术资源声明（生成文件） */\n#pragma once\n")
        f.write('#include "lvgl.h"\n\n')
        f.write("extern const lv_image_dsc_t spm_bg_dsc;\n")
        f.write("extern const lv_image_dsc_t spm_cat_open_dsc;\n")
        f.write("extern const lv_image_dsc_t spm_cat_blink_dsc;\n")
        f.write("extern const lv_image_dsc_t spm_none_dsc;\n")
    print("生成 %s / %s" % (OUT_C, OUT_H))
    print("Flash 图数据约 %.0f KB (bg %.0f + 猫两帧 %.0f)" % (
        total / 1024, W * H * 2 / 1024, total / 1024 - W * H * 2 / 1024))


if __name__ == "__main__":
    main()
