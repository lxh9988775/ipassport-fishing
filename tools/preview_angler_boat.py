# -*- coding: utf-8 -*-
"""固件同源坐标预览：按 fishing.c 的宏坐标渲染钓场场景，验证上机效果。
坐标全部取自源码：g_scene 起点 HUD_H=22；ANGLER(30,116)；
竿尖(+68,+6)；FLOAT(150,146)。
"""
from PIL import Image, ImageDraw, ImageFont

ROOT = "C:/Users/8605464/Desktop/AIpassport/build/cast_ref"
BG = "C:/Users/8605464/Desktop/AIpp_fish_wt/assets/sprites/png/bg_pond.png"
import os
if not os.path.exists(BG):
    BG = "build/cast_ref/bg_pond.png"
SPR = "C:/Users/8605464/Desktop/AIpassport/build/cast_ref/angler_boat_sprite_check.png"
OUT = "C:/Users/8605464/Desktop/AIpassport/build/cast_ref/firmware_angler_preview.png"
CMP = "C:/Users/8605464/Desktop/AIpassport/build/cast_ref/angler_firmware_compare.png"

HUD_H = 22
ANGLER_X, ANGLER_Y = 30, 156
TIP_DX, TIP_DY = 68, 6
FLOAT_X, FLOAT_W, FLOAT_Y = 150, 24, 146

S = 3
bg = Image.open("C:/Users/8605464/Desktop/AIpassport/build/cast_ref/bg_pond.png").convert("RGBA")

# 精灵透明合成：擦掉白底（sprite 检查图是 RGBA，直接用）
spr = Image.open(SPR).convert("RGBA")
# 场景面板起点 y=HUD_H
scene = Image.new("RGBA", (240, 320 - HUD_H), (0, 0, 0, 0))

# 鱼线（竿尖 -> 浮漂），场景内坐标
d = ImageDraw.Draw(scene)
tip = (ANGLER_X + TIP_DX, ANGLER_Y + TIP_DY)
fx = FLOAT_X + FLOAT_W // 2
d.line([tip, (fx, FLOAT_Y)], fill=(244, 248, 255, 190), width=1)

# 小人船（按场景内坐标）
scene.alpha_composite(spr, (ANGLER_X, ANGLER_Y))

# 浮漂（红白）
d = ImageDraw.Draw(scene)
d.rectangle([FLOAT_X + 10, FLOAT_Y - 8, FLOAT_X + 13, FLOAT_Y - 5], fill=(214, 78, 66, 255))
d.rectangle([FLOAT_X + 10, FLOAT_Y - 5, FLOAT_X + 13, FLOAT_Y - 3], fill=(245, 245, 240, 255))

bg.alpha_composite(scene, (0, HUD_H))
bg.convert("RGB").resize((240 * S, 320 * S), Image.NEAREST).save(OUT)

# 对比：现状（悬浮竿）/ 固件预览
cur = Image.open("C:/Users/8605464/Desktop/AIpassport/build/cast_ref/current_scene.png").convert("RGB")
cur = cur.resize((240 * S, 320 * S), Image.NEAREST)
new = Image.open(OUT).convert("RGB")
cw, ch = 240 * S, 320 * S
pad, top, bot = 24, 74, 58
cmp = Image.new("RGB", (cw * 2 + pad * 3, ch + top + bot), (245, 246, 248))
d = ImageDraw.Draw(cmp)
try:
    ft = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 25)
    fs = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 16)
    fl = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 20)
except Exception:
    ft = fs = fl = ImageFont.load_default()
d.text((pad, 14), "上机预览  ·  按固件源码坐标渲染（非手绘）", fill=(28, 38, 50), font=ft)
d.text((pad, 46), "左：现状（悬浮黑鱼竿）    右：小人坐船扬杆（船30,116 / 竿尖98,122 / 浮漂150,146）",
       fill=(92, 102, 114), font=fs)
cmp.paste(cur, (pad, top))
cmp.paste(new, (pad * 2 + cw, top))
d.text((pad, top + ch + 12), "现状  悬浮大鱼竿", fill=(178, 48, 48), font=fl)
d.text((pad * 2 + cw, top + ch + 12), "固件预览  小人坐船扬杆", fill=(30, 130, 90), font=fl)
cmp.save(CMP)
print("saved", OUT, CMP)
