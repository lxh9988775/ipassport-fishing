#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 build/guichu_art/*.png 转成 ESP32-C3 可编译的 LVGL v9 图片 C 数组。

沿用 mage 线验证过的 RGB565A8 格式：
  RGB565 色平面 w*h*2 字节（小端，stride=w*2）+ A8 透明度平面 w*h 字节。
  header.cf = LV_COLOR_FORMAT_RGB565A8, 真透明无黑底。
  不透明全屏背景用纯 RGB565（省 1/3 内存，且规避整屏半透明发烫铁律）。

尺寸按板子 240x320 定，烘焙期缩好，运行期禁止 LVGL 缩放。
输出：assets/guichu_assets.c + assets/guichu_assets.h
"""
import os
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "guichu_art")
ICON = os.path.join(SRC, "icons")
COVER_DIR = os.path.join(ROOT, "build", "guichu_cover_v13")   # V13：手绘赛璐璐女神+游戏真实酒馆背景+logo大字
SET_ICO_DIR = os.path.join(ROOT, "build", "guichu_cover_v11", "icons_set")  # 设置图标沿用V11三枚（暗紫宝石底+金边）
GODDESS_DIR = os.path.join(COVER_DIR, "style_test")           # V13 女神立绘/头像/logo标题
OUT_C = os.path.join(ROOT, "assets", "guichu_assets.c")
OUT_H = os.path.join(ROOT, "assets", "guichu_assets.h")

# 不透明全屏背景：纯 RGB565，1:1 满屏
# gc_cover = V11 新封面（艺术字标题+粉发JK立绘+酒柜+底部两按钮美术），整屏不透明置顶显示
OPAQUE = [
    ("gc_bg", "酒馆背景_clean.png", 240, 320, SRC),
    ("gc_cover", "cover_final.png", 240, 320, COVER_DIR),
]

# 设置页新图标（暗紫宝石底+金描边），40x40 RGB565A8
SET_ICONS = [
    ("gc_set_blackout", "set_黑屏.png", 40, 40, SET_ICO_DIR),
    ("gc_set_volume",  "set_音量.png", 40, 40, SET_ICO_DIR),
    ("gc_set_bright",  "set_亮度.png", 40, 40, SET_ICO_DIR),
]

# 透明立绘/表情：RGB565A8。板子上立绘约 156x214（原 600x822 等比缩）
ALPHA = [
    ("gc_hero_stand", "JK主立绘_透明.png", 156, 214, SRC),
    ("gc_hero_puff",  "JK吃撑_透明.png",  156, 214, SRC),
    ("gc_hero_smug",  "JK得意_透明.png",  156, 214, SRC),
    ("gc_huo_stand",  "旺火立绘_透明.png", 156, 214, SRC),
    ("gc_huo_puff",   "旺火吃撑_透明.png", 156, 214, SRC),
    ("gc_huo_smug",   "旺火得意_透明.png", 156, 214, SRC),
    ("gc_tang_stand", "老汤立绘_透明.png", 156, 214, SRC),
    ("gc_tang_puff",  "老汤吃撑_透明.png", 156, 214, SRC),
    ("gc_tang_smug",  "老汤得意_透明.png", 156, 214, SRC),
    ("gc_hua_stand",  "滑头立绘_透明.png", 156, 214, SRC),
    ("gc_hua_puff",   "滑头吃撑_透明.png", 156, 214, SRC),
    ("gc_hua_smug",   "滑头得意_透明.png", 156, 214, SRC),
    ("gc_kanban",     "看板娘_透明.png",   156, 214, SRC),
    # V14 隐藏Boss：暴食女神三态（手绘日系，与4位对手同画风）
    ("gc_goddess_stand", "女神新画风_透明.png",   156, 214, GODDESS_DIR),
    ("gc_goddess_puff",  "女神撑新画风_透明.png", 156, 214, GODDESS_DIR),
    ("gc_goddess_smug",  "女神傲新画风_透明.png", 156, 214, GODDESS_DIR),
]

# logo 大字标题（透明底，240x24，选对手页顶部显示）
LOGO = [
    ("gc_logo_title", "logo_title.png", 240, 24, GODDESS_DIR),
]

# 头像：不透明圆形裁切区，RGB565A8（保留圆外透明）
FACES = [
    ("gc_face_huan", "face_huan.png", 40, 40, SRC),
    ("gc_face_huo",  "face_huo.png",  40, 40, SRC),
    ("gc_face_tang", "face_tang.png", 40, 40, SRC),
    ("gc_face_hua",  "face_hua.png",  40, 40, SRC),
    ("gc_face_goddess", "face_goddess.png", 40, 40, GODDESS_DIR),  # V14 隐藏Boss女神头像
]

# 图标：RGB565A8，40x40（选中牌 38、菜 34，统一 40 留余量）
ICON_NAMES = [
    ("gc_ico_mirror", "ico看穿_透明.png"),
    ("gc_ico_dump",   "ico砸杯_透明.png"),
    ("gc_ico_kiss",   "ico醉吻_透明.png"),
    ("gc_ico_heal",   "ico清口_透明.png"),
    ("gc_ico_chili",  "ico魔鬼椒_透明.png"),
    ("gc_ico_soup",   "ico清汤_透明.png"),
    ("gc_ico_meat",   "ico红烧肉_透明.png"),
    ("gc_ico_chicken","ico炸鸡_透明.png"),   # 黄金炸鸡专属，避免与红烧肉图标重复
    ("gc_ico_trophy", "ico奖杯_透明.png"),
    ("gc_ico_star",   "ico升星_透明.png"),
    ("gc_ico_limit",  "ico极限_透明.png"),
    ("gc_ico_fierce", "ico对手更凶_透明.png"),
    # V17 调料专属徽章（金框+深棕底+卡通主体，与技能卡同风格）
    ("gc_ico_cond_plain", "ico调料原味_透明.png"),
    ("gc_ico_cond_spicy", "ico调料麻辣_透明.png"),
    ("gc_ico_cond_honey", "ico调料蜂蜜_透明.png"),
    ("gc_ico_cond_lime",  "ico调料青柠_透明.png"),
    ("gc_ico_cond_bitter","ico调料苦胆_透明.png"),
]
ICONS_40 = [(n, f, 40, 40, ICON) for n, f in ICON_NAMES]


def c_array_of(vals, per_line=16):
    out = []
    for i in range(0, len(vals), per_line):
        out.append("    " + ",".join(str(v) for v in vals[i:i + per_line]) + ",")
    return "\n".join(out)


def load_rgba(path, tw, th):
    if not os.path.exists(path):
        raise FileNotFoundError("素材缺失: " + path)
    im = Image.open(path)
    if im.mode not in ("RGBA", "LA") and "transparency" not in im.info:
        im = im.convert("RGB").convert("RGBA")
    im = im.convert("RGBA")
    if im.size != (tw, th):
        im = im.resize((tw, th), Image.LANCZOS)
    return list(im.getdata())


def emit(parts, index, name, pixels, tw, th, fmt):
    byte_vals = []
    if fmt == "rgb565":
        for (r, g, b, a) in pixels:
            v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            byte_vals.append(v & 0xFF)
            byte_vals.append((v >> 8) & 0xFF)
        cf = "LV_COLOR_FORMAT_RGB565"
        data_size = tw * th * 2
    elif fmt == "rgb565a8":
        alpha_vals = []
        for (r, g, b, a) in pixels:
            v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            byte_vals.append(v & 0xFF)
            byte_vals.append((v >> 8) & 0xFF)
            alpha_vals.append(a & 0xFF)
        byte_vals.extend(alpha_vals)
        cf = "LV_COLOR_FORMAT_RGB565A8"
        data_size = tw * th * 3
    else:
        raise ValueError(fmt)

    parts.append("/* ---- %s  %dx%d  %s ---- */" % (name, tw, th, fmt))
    parts.append("static const uint8_t %s_map[%d] = {" % (name, data_size))
    parts.append(c_array_of(byte_vals, 16))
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
    return data_size


def main():
    parts = [
        "/* 本文件由 tools/gen_guichu_assets.py 自动生成，请勿手改。",
        " * 源素材：build/guichu_art（与 UI 设计稿 V4 同批 PNG）。",
        " * 不透明背景=RGB565；需透明立绘/图标/头像=RGB565A8（LVGL v9.5 原生真透明）。",
        " * 尺寸在烘焙期缩到板子实际显示大小，运行期禁止 LVGL 缩放。",
        " */",
        '#include "guichu_assets.h"',
        "",
    ]
    index = []
    total = 0
    for name, f, tw, th, base in OPAQUE:
        total += emit(parts, index, name, load_rgba(os.path.join(base, f), tw, th), tw, th, "rgb565")
    for name, f, tw, th, base in ALPHA + FACES + ICONS_40 + SET_ICONS + LOGO:
        total += emit(parts, index, name, load_rgba(os.path.join(base, f), tw, th), tw, th, "rgb565a8")

    with open(OUT_C, "w", encoding="utf-8") as fp:
        fp.write("\n".join(parts) + "\n")

    hparts = [
        "/* 本文件由 tools/gen_guichu_assets.py 自动生成，请勿手改。 */",
        "#ifndef GUICHU_ASSETS_H",
        "#define GUICHU_ASSETS_H",
        '#include "lvgl.h"',
        "",
    ]
    for name, tw, th, fmt in index:
        hparts.append("extern const lv_image_dsc_t %s_dsc;" % name)
    hparts.append("")
    hparts.append("#endif")
    with open(OUT_H, "w", encoding="utf-8") as fp:
        fp.write("\n".join(hparts) + "\n")

    print("生成 %d 张贴图，C 数组约 %.2f MB" % (len(index), total / 1024 / 1024))
    print("输出:", OUT_C, OUT_H)


if __name__ == "__main__":
    main()
