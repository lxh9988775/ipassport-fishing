#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
make_mosquito_cover.py - 生成《别让蚊子活到第100关》社区封面（1152x1536, 3:4）

与 tools/gen_mosquito_assets.py 同源绘制：华文行楷毛笔标题、宣纸肌理、
竖排「墨影留痕」+朱印「啪」、童画水墨小蚊子、墨线示例轨迹、手绘盘香，
无绿瓶；下方补玩法介绍面板与底栏，构图与固件封面 1:1 对应。
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_mosquito_assets as ga
from PIL import Image, ImageDraw

OUT = os.path.join(ga.ROOT, "build", "mosquito_cover")
os.makedirs(OUT, exist_ok=True)

Z = 4.8                 # 240x320 -> 1152x1536
ga.S = Z * (2.0 / 3.0)  # 与固件同源：Web 360x480 坐标 -> 高清封面
ga.W, ga.H = int(240 * Z), int(320 * Z)
ga.K = Z                # 相对固件 S=2/3 的线宽倍率
ga.COIL_SZ = int(88 * Z)
S, W, H = ga.S, ga.W, ga.H
FONT, BRUSH = ga.FONT, ga.BRUSH_FONT
INK, INK_DEEP, RED, MIST = ga.INK, ga.INK_DEEP, ga.RED, ga.MIST


def main(with_intro=False, lang="zh"):
    ga.set_lang(lang)
    cover = ga.make_paper().convert("RGBA")
    d = ImageDraw.Draw(cover)
    if lang == "en":
        ga.draw_seal(d, 312 * S, 178 * S, 22, 1.0)
    else:
        ga.draw_verse(d, 312 * S, 82 * S, "墨影留痕", 19, 1.0)
        ga.draw_seal(d, 312 * S, 178 * S, 22, 1.0)

    coil = ga.draw_coil(290 * S, 336 * S, 40 * S, 3.0, 0.0)
    cover.alpha_composite(coil, (int(290 * S - ga.COIL_SZ / 2),
                                 int(300 * S - ga.COIL_SZ / 2)))
    d = ImageDraw.Draw(cover)

    # 毛笔主标题（与固件封面 1:1 排布）
    cx = 152 * S  # Web 空间坐标换算到板子，再放大 Z 倍
    if lang == "en":
        ecx = W / 2
        d.text((ecx, 36 * Z), "Don't Let the", font=BRUSH(24 * Z), fill=INK_DEEP, anchor="mm")
        d.text((ecx, 70 * Z), "Mosquito", font=BRUSH(40 * Z), fill=INK_DEEP, anchor="mm")
        segs = [("Reach ", BRUSH(32 * Z), INK_DEEP),
                ("100", BRUSH(36 * Z), RED)]
        total = sum(f.getlength(t) for t, f, _ in segs)
        x = ecx - total / 2
        for txt, f, col in segs:
            d.text((x, 102 * Z), txt, font=f, fill=col, anchor="lm")
            x += f.getlength(txt)
        d.text((ecx, 125 * Z), "Trace the ink · Beat the incense",
               font=BRUSH(11 * Z), fill=MIST, anchor="mm")
    else:
        d.text((cx, 43 * Z), "别让蚊子", font=BRUSH(42 * Z), fill=INK_DEEP, anchor="mm")
        segs = [("活到第", BRUSH(32 * Z), INK_DEEP),
                ("100", BRUSH(36 * Z), RED),
                ("关", BRUSH(32 * Z), INK_DEEP)]
        total = sum(f.getlength(t) for t, f, _ in segs)
        x = cx - total / 2
        for txt, f, col in segs:
            d.text((x, 84 * Z), txt, font=f, fill=col, anchor="lm")
            x += f.getlength(txt)
        d.text((cx, 120 * Z), "飞完留下墨线 · 香尽前拍死蚊子",
               font=FONT(12 * Z), fill=MIST, anchor="mm")

    demo = [ga.P(92, 302), ga.P(134, 266), ga.P(176, 292), ga.P(212, 246)]
    ga.draw_trail(d, demo, 3, 0.9)
    front = ga.scale_sprite("sp_kid_front_s.png", int(round(32 * Z)))
    mosq = ga.scale_sprite("sp_kid_fly_s.png", int(round(48 * Z)))
    bump = Image.open(os.path.join(ga.ART, "mq_bump.png")).convert("RGBA")
    bump = bump.resize((int(round(bump.width * Z)), int(round(bump.height * Z))), Image.LANCZOS)
    ga.paste_rgba(cover, front, 52 * S, 398 * S)
    ga.paste_rgba(cover, bump, 84 * S, 412 * S)
    ga.paste_rgba(cover, mosq, 228 * S, 236 * S)

    if with_intro:
        # 旧版：社区封面玩法介绍面板 + 底部墨色标语条（按用户要求已弃用）
        d = ImageDraw.Draw(cover)
        px0, py0, px1, py1 = 66 * Z, 222 * Z, 230 * Z, 294 * Z
        d.rounded_rectangle((px0, py0, px1, py1), radius=7 * Z,
                            fill=(247, 241, 226, 238),
                            outline=(INK[0], INK[1], INK[2], 198),
                            width=max(1, int(round(1.1 * ga.K))))
        d.text((148 * Z, 231 * Z), "玩法介绍", font=BRUSH(13 * Z), fill=RED, anchor="mm")
        d.line((76 * Z, 240 * Z, 220 * Z, 240 * Z), fill=(INK[0], INK[1], INK[2], 130),
               width=max(1, int(round(0.8 * ga.K))))
        rows = [
            "看它飞 · 记住墨线轨迹",
            "五轮全中 · 最后一下拍爆",
            "盘香烧尽前按 ↑ / ↓",
            "前三关有箭头 · 之后凭记忆",
            "10 关起轨迹时隐时现",
            "30 关后加速 · 冲第 100 关",
        ]
        for i, row in enumerate(rows):
            d.text((76 * Z, (247.5 + i * 8.2) * Z), row,
                   font=FONT(8.2 * Z), fill=INK, anchor="lm")
        d.rectangle((0, 298 * Z, W, H), fill=INK)
        d.text((W / 2, 309 * Z), "3 滴血 · 盘香倒计时 · 挑战榜留名",
               font=FONT(11 * Z), fill=(246, 238, 220), anchor="mm")
        stem = "cover_with_intro"
    else:
        # 干净版：上面副标题已是说明，下方全留白，与固件封面纯主视觉 1:1 同源
        stem = "cover_en" if lang == "en" else "cover_clean"

    final = cover.convert("RGB")
    p1 = os.path.join(OUT, stem + ".png")
    final.save(p1)
    p2 = os.path.join(OUT, stem + "_2x.png")
    final.resize((480, 640), Image.LANCZOS).save(p2)
    if not with_intro and lang == "zh":
        # 与固件封面同源对照（240x320 缩放对比）
        board = Image.open(os.path.join(ga.ART, "mq_cover.png")).convert("RGB")
        sheet = Image.new("RGB", (240 * 2 + 30, 320 + 44), (238, 232, 220))
        sd = ImageDraw.Draw(sheet)
        sd.text((10, 8), "左：固件封面 240x320（1:1）   右：干净版社区封面 480x640 缩至同尺寸",
                font=FONT(13), fill=INK)
        sheet.paste(board, (10, 34))
        sheet.paste(final.resize((240, 320), Image.LANCZOS), (260, 34))
        sheet.save(os.path.join(OUT, "compare_board_vs_community.png"))
    print("输出:", p1, final.size)
    print("输出:", p2, (480, 640))


if __name__ == "__main__":
    main(with_intro="--with-intro" in sys.argv,
         lang="en" if "--lang" in sys.argv and sys.argv[sys.argv.index("--lang") + 1] == "en" else "zh")
