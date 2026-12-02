#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""《星陨》固件中文点阵字库生成器。

从 main/starfall.c 源码里扫描所有出现的汉字（注释也算，多几个无所谓），
用系统微软雅黑烘成 12x12 单色点阵，生成 main/starfall_cjk.h。
只含本游戏实际用字，约 100 字 × 24 字节 ≈ 2.4KB，无 PSRAM 也能放。

用法： python tools/gen_starfall_font.py
产物： main/starfall_cjk.h
      build/star_ui/中文点阵预览.png  （点阵质量自检，不是界面预览）
改中文文案后必须重跑本脚本，否则真机缺字画空格。
"""
import os
import re
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "main", "starfall.c")
OUT = os.path.join(ROOT, "main", "starfall_cjk.h")
PREVIEW = os.path.join(ROOT, "build", "star_ui", "中文点阵预览.png")
FONT = r"C:\Windows\Fonts\msyh.ttc"
CELL = 12
THRESH = 150   # 110 抗锯齿灰边收进来糊成一团；150 笔画清晰且不丢笔


def collect_chars(src_text):
    """取源码里所有 CJK 字符（含注释），去重排序。"""
    cps = set()
    for ch in src_text:
        cp = ord(ch)
        if 0x4E00 <= cp <= 0x9FFF or 0x3000 <= cp <= 0x303F or 0xFF00 <= cp <= 0xFFEF:
            cps.add(cp)
    return sorted(cps)


def render_glyph(font, cp):
    img = Image.new("L", (CELL, CELL), 0)
    d = ImageDraw.Draw(img)
    d.text((0, -2), chr(cp), font=font, fill=255)
    rows = []
    for y in range(CELL):
        hi = lo = 0
        for x in range(CELL):
            if img.getpixel((x, y)) > THRESH:
                if x < 8:
                    hi |= 1 << (7 - x)
                else:
                    lo |= 1 << (7 - (x - 8))
        rows.extend((hi, lo))
    return rows


def main():
    src = open(SRC, encoding="utf-8").read()
    cps = collect_chars(src)
    if not cps:
        raise RuntimeError("starfall.c 未扫描到汉字——文案还没改成中文？")
    font = ImageFont.truetype(FONT, CELL)
    glyphs = [(cp, render_glyph(font, cp)) for cp in cps]

    lines = [
        "/* 自动生成，勿手改。改 main/starfall.c 中文文案后重跑 tools/gen_starfall_font.py */",
        "#ifndef STARFALL_CJK_H", "#define STARFALL_CJK_H", "",
        "typedef struct { unsigned short cp; unsigned char rows[%d]; } CjkGlyph;" % (CELL * 2),
        "static const CjkGlyph CJK_GLYPHS[] = {",
    ]
    for cp, rows in glyphs:
        body = ",".join("0x%02X" % v for v in rows)
        lines.append("    {0x%04X, {%s}},  /* %s */" % (cp, body, chr(cp)))
    lines += [
        "};",
        "#define CJK_N ((int)(sizeof(CJK_GLYPHS)/sizeof(CJK_GLYPHS[0])))",
        "#endif", "",
    ]
    open(OUT, "w", encoding="utf-8").write("\n".join(lines))

    # 点阵自检图：把所有字按 16 列排开，肉眼确认没糊成一团
    cols = 16
    rows_n = (len(glyphs) + cols - 1) // cols
    sheet = Image.new("L", (cols * CELL, rows_n * CELL), 0)
    for i, (cp, rows) in enumerate(glyphs):
        ox, oy = (i % cols) * CELL, (i // cols) * CELL
        for y in range(CELL):
            hi, lo = rows[y * 2], rows[y * 2 + 1]
            for x in range(8):
                if hi & (1 << (7 - x)):
                    sheet.putpixel((ox + x, oy + y), 255)
            for x in range(4):
                if lo & (1 << (7 - x)):
                    sheet.putpixel((ox + 8 + x, oy + y), 255)
    os.makedirs(os.path.dirname(PREVIEW), exist_ok=True)
    sheet.resize((sheet.width * 3, sheet.height * 3), Image.NEAREST).save(PREVIEW)
    print("glyphs=%d bytes=%d out=%s preview=%s" %
          (len(glyphs), len(glyphs) * (CELL * 2 + 2), OUT, PREVIEW))


if __name__ == "__main__":
    main()
