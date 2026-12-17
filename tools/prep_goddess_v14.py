#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""V14 固件资源准备：从 V13 立绘裁女神头像 + 生成透明底 logo 标题。
输出都放 build/guichu_cover_v13/style_test/，供 gen_guichu_assets.py 烘焙。
"""
import os, sys
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from logo_title import logo_text

D = os.path.join(ROOT, "build", "guichu_cover_v13", "style_test")

# 1) 女神头像：从站立立绘裁脸部特写（40x40，对齐现有对手头像风格）
src = Image.open(os.path.join(D, "女神新画风_透明.png")).convert("RGBA")
face = src.crop((205, 260, 395, 450)).resize((40, 40), Image.LANCZOS)
face.save(os.path.join(D, "face_goddess.png"))

# 2) 透明底 logo 标题（240x24，选对手页/封面下方标题条用大字 logo）
logo = Image.new("RGBA", (240, 24), (0, 0, 0, 0))
logo_text(logo, "暴食女神的阴谋", 120, 1, size=16, tracking=-2, outer_w=4, inner_w=1)
logo.save(os.path.join(D, "logo_title.png"))

print("已生成 face_goddess.png(40x40) + logo_title.png(240x24)")
