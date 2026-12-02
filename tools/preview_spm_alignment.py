#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""按 main/spm.c 源码坐标渲染《十八平米》固件 UI 预览，和演示版并排出对比图。

用途：界面改动后的电脑端对比图（项目铁律：先出图给用户确认再烧录）。
坐标、配色、文案与 spm.c 的 build_ui()/build_text() 一一对应，改源码后同步改这里。
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "spm", "spm_alignment_compare.png")
FONT_PATH = os.path.join(ROOT, "assets", "fonts", "SourceHanSansCN-Normal.otf")
BG = os.path.join(ROOT, "build", "spm", "spm_room_empty.png")
CAT = os.path.join(ROOT, "build", "spm", "spm_cat_open_small.png")

F16 = ImageFont.truetype(FONT_PATH, 16)
F14 = ImageFont.truetype(FONT_PATH, 14)
CREAM = (0xED, 0xE5, 0xD4)
GOLD = (0xE8, 0xB2, 0x60)
GREEN = (0x9D, 0xB5, 0xA0)


def draw_screen(scene_lines, opts_lines, hint, energy=5, money=320, night=1,
                rent_left=6, rent_gap=180, warn=None):
    im = Image.open(BG).convert("RGB").resize((240, 320), Image.LANCZOS)
    d = ImageDraw.Draw(im, "RGBA")
    # 顶栏（源码 topbar 0,0 240x62 深棕黑）
    d.rectangle([0, 0, 239, 61], fill=(0x0E, 0x0C, 0x09, 255))
    d.text((8, 3), "第 %d 夜      ¥ %d" % (night, money), font=F16, fill=GOLD)
    d.text((8, 24), "●" * energy + "○" * (5 - energy), font=F14, fill=CREAM)
    bar = "■" * 6 + "·" * 4
    d.text((8, 43), "交租 %d 夜 · %s · 差 ¥%d" % (rent_left, bar, rent_gap), font=F14, fill=GREEN)
    # 猫（源码 156,64 76x143）
    cat = Image.open(CAT).convert("RGBA").resize((76, 143), Image.LANCZOS)
    im.paste(cat, (156, 64), cat)
    # 面板（源码 6,118 228x156 深棕金边）
    d.rounded_rectangle([6, 118, 233, 273], radius=8, fill=(0x18, 0x14, 0x10, 255),
                        outline=(0xC0, 0x8A, 0x3E, 255), width=2)
    y = 126
    for ln in scene_lines:
        d.text((18, y), ln, font=F16, fill=GOLD)
        y += 20
    y = 126 + 52
    for ln in opts_lines:
        d.text((18, y), ln, font=F14, fill=CREAM)
        y += 18
    if warn:
        d.text((8, 264), warn, font=F14, fill=GOLD)
    d.text((8, 288), hint, font=F14, fill=GREEN)
    return im


def main():
    day = draw_screen(
        ["白天 · 今天做点什么"],
        ["▶ 零散工 ¥+120 心力-2", "  接私活 ¥+220 心力-3 (需关系)", "  歇一天 ¥+0 心力+2"],
        "◁ 选  ○ 确认  ▷ 账本")
    diary = draw_screen(
        ["收尾 · 一张日记卡", "写下今晚的一句话。"],
        ["▶ 今天也没赢，但没输。", "  账还没算完，猫先睡了。", "  有人回了句话，灯就没那么暗。"],
        "◁▷ 换一句   ○ 落下这页")
    morning = draw_screen(
        ["醒来 · 第 2 夜"],
        ["日子照旧，猫还醒着。", "", "第 1 期账本 · 交上了", "挣 ¥360 花 ¥60 房租 ¥500"],
        "○ 过今天   ▷ 看账本", money=280, night=2)
    scale = 2
    panels = [("白天", day), ("日记卡", diary), ("醒来+账本", morning)]
    pad = 24
    cw, ch = day.width, day.height
    w = sum(cw * scale for _, _ in panels) + pad * (len(panels) + 1)
    h = ch * scale + pad * 2 + 30
    out = Image.new("RGB", (w, h), (0xF5, 0xF2, 0xEC))
    d = ImageDraw.Draw(out)
    d.text((pad, 8), "固件 UI 对齐预览（按 main/spm.c 源码坐标渲染）—— 与演示版逐项对照", font=F16, fill=(0x33, 0x33, 0x33))
    x = pad
    for name, im in panels:
        big = im.resize((im.width * scale, im.height * scale), Image.LANCZOS)
        out.paste(big, (x, pad + 30))
        d.text((x + 4, pad + 30 + big.height + 4), name, font=F14, fill=(0x33, 0x33, 0x33))
        x += big.width + pad
    out.save(OUT)
    print("saved", OUT, out.size)


if __name__ == "__main__":
    main()
