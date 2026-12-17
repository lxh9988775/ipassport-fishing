# -*- coding: utf-8 -*-
"""暴食女神的阴谋 · V11 封面合成 + 设置图标重做
- 封面主视觉来自 AI 生成图（build/guichu_cover_v11/暴食封面主视觉.png）
- 标题艺术字代码绘制（中文绝不让 AI 画），烘进顶部留白带
- 底部压暗渐变 + 两枚精致按钮
- 三枚设置图标（黑屏/音量/亮度）PIL 矢量精绘，暗紫宝石底 + 金描边，与封面同风格

输出：
  build/guichu_cover_v11/cover_final.png       240x320 封面
  build/guichu_cover_v11/icons_set/*.png       设置图标（96px 源）
"""
import os
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, "build", "guichu_cover_v11")
ICON_D = os.path.join(D, "icons_set")
os.makedirs(ICON_D, exist_ok=True)
W, H = 240, 320

FONT_CAND = [
    "C:/Windows/Fonts/FZSTK.TTF",      # 方正舒体
    "C:/Windows/Fonts/STXINWEI.TTF",   # 华文新魏
    "C:/Windows/Fonts/msyhbd.ttc",
    "C:/Windows/Fonts/simhei.ttf",
]
def font(sz):
    for p in FONT_CAND:
        if os.path.exists(p):
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()

def font_en(sz):
    # 小尺寸哥特体会糊成一坨，改用清晰衬线斜体
    p = "C:/Windows/Fonts/timesi.ttf"
    if os.path.exists(p): return ImageFont.truetype(p, sz)
    p = "C:/Windows/Fonts/times.ttf"
    if os.path.exists(p): return ImageFont.truetype(p, sz)
    return font(sz)

def gradient_text(img, text, f, cx, top, c_top, c_bot, stroke=4, stroke_col=(92, 24, 64), shadow=True):
    """在 img 上画居中艺术字：投影 + 描边 + 纵向渐变填充"""
    base = ImageDraw.Draw(img)
    bb = base.textbbox((0, 0), text, font=f)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    x = cx - tw // 2
    # 文本层尺寸
    pad = stroke + 4
    layer = Image.new("RGBA", (tw + pad * 2, th + pad * 2), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ox, oy = pad - bb[0], pad - bb[1]
    if shadow:
        ld.text((ox + 3, oy + 3), text, font=f, fill=(20, 6, 16, 220), stroke_width=stroke, stroke_fill=(20, 6, 16, 220))
    ld.text((ox, oy), text, font=f, fill=stroke_col, stroke_width=stroke, stroke_fill=stroke_col)
    # 渐变填充
    mask = Image.new("L", layer.size, 0)
    md = ImageDraw.Draw(mask)
    md.text((ox, oy), text, font=f, fill=255)
    grad = Image.new("RGBA", layer.size)
    gd = ImageDraw.Draw(grad)
    for yy in range(layer.size[1]):
        t = yy / max(1, layer.size[1] - 1)
        c = tuple(int(c_top[i] * (1 - t) + c_bot[i] * t) for i in range(3)) + (255,)
        gd.line([(0, yy), (layer.size[0], yy)], fill=c)
    grad.putalpha(mask)
    layer.alpha_composite(grad)
    img.paste(layer, (x - pad, top - pad), layer)

def pill_button(img, d, x, y, w, h, label, sub, selected, icon):
    """底部胶囊按钮"""
    fill = (58, 22, 44, 235) if selected else (34, 16, 30, 225)
    edge = (255, 214, 128, 255) if selected else (150, 96, 92, 220)
    d.rounded_rectangle([x, y, x + w, y + h], radius=12, fill=fill, outline=edge, width=2 if selected else 1)
    # 图标
    ic = icon.resize((30, 30), Image.LANCZOS)
    img.paste(ic, (x + 8, y + (h - 30) // 2), ic)
    # 文字
    ft = font(15); fs = font(9)
    d.text((x + 44, y + 6), label, font=ft, fill=(255, 226, 158) if selected else (238, 206, 170))
    d.text((x + 44, y + 25), sub, font=fs, fill=(214, 160, 158))

def add_bottom_shade(img):
    """底部 y=248..320 渐变压暗，保证按钮文字可读"""
    ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    od = ImageDraw.Draw(ov)
    for y in range(244, H):
        a = int(210 * (y - 244) / (H - 244))
        od.line([(0, y), (W, y)], fill=(22, 8, 20, a))
    img.alpha_composite(ov)

# ---------------- 设置图标（暗紫宝石底 + 金描边 + 中心符号） ----------------
def gem_base(S=96):
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    m = 4
    d.rounded_rectangle([m, m, S - m, S - m], radius=18,
                        fill=(60, 22, 58, 255), outline=(244, 200, 116, 255), width=3)
    d.rounded_rectangle([m + 5, m + 5, S - m - 5, S - m - 5], radius=14,
                        outline=(150, 70, 120, 255), width=2)
    return im, d

def icon_blackout(S=96):
    im, d = gem_base(S); c = (255, 224, 160, 255)
    # 月牙
    d.ellipse([28, 22, 70, 64], fill=c)
    d.ellipse([40, 16, 78, 58], fill=(60, 22, 58, 255))
    d.ellipse([24, 30, 60, 66], outline=(210, 150, 210, 255), width=2)
    for (x, y) in [(70, 26), (76, 40), (68, 52)]:
        d.ellipse([x - 2, y - 2, x + 2, y + 2], fill=c)
    return im

def icon_volume(S=96):
    im, d = gem_base(S); c = (255, 224, 160, 255)
    # 喇叭
    d.polygon([(24, 40), (38, 40), (54, 26), (54, 70), (38, 56), (24, 56)], fill=c)
    d.line([(60, 36), (60, 60)], fill=c, width=4)
    d.arc([60, 26, 80, 70], 300, 60, fill=c, width=4)
    d.arc([66, 18, 88, 78], 300, 60, fill=(210, 150, 210, 255), width=3)
    return im

def icon_brightness(S=96):
    im, d = gem_base(S); c = (255, 224, 160, 255)
    d.ellipse([36, 36, 60, 60], fill=c)
    import math
    cx = cy = 48
    for k in range(8):
        a = k * math.pi / 4
        x1, y1 = cx + 15 * math.cos(a), cy + 15 * math.sin(a)
        x2, y2 = cx + 26 * math.cos(a), cy + 26 * math.sin(a)
        d.line([(x1, y1), (x2, y2)], fill=c, width=4)
    return im

def make_icons():
    for name, fn in [("黑屏", icon_blackout), ("音量", icon_volume), ("亮度", icon_brightness)]:
        fn().save(os.path.join(ICON_D, f"set_{name}.png"))
    print("icons ->", ICON_D)

# ---------------- 封面合成 ----------------
def make_cover():
    src = os.path.join(D, "暴食封面主视觉.png")
    im = Image.open(src).convert("RGBA").resize((W, H), Image.LANCZOS)
    d = ImageDraw.Draw(im)
    # 顶部标题艺术字（留白带 y=6..54）
    gradient_text(im, "暴食女神的阴谋", font(27), W // 2, 10,
                  (255, 208, 232), (226, 108, 176), stroke=4, stroke_col=(120, 26, 86))
    # 英文副标题带
    d.line([(46, 47), (194, 47)], fill=(244, 200, 116, 200), width=1)
    sub = "GLUTTONY  GODDESS"
    f2 = font_en(14)
    bb = d.textbbox((0, 0), sub, font=f2); tw = bb[2] - bb[0]
    d.text(((W - tw) // 2, 43), sub, font=f2, fill=(255, 226, 164))
    d.line([(46, 59), (194, 59)], fill=(244, 200, 116, 160), width=1)
    # 底部压暗 + 两枚按钮
    add_bottom_shade(im)
    d = ImageDraw.Draw(im)
    # 开始游戏用食物图标（红烧肉），设置用齿轮感图标
    meat = os.path.join(ROOT, "build", "guichu_art", "icons", "ico红烧肉_透明.png")
    ico_start = Image.open(meat).convert("RGBA") if os.path.exists(meat) else Image.open(os.path.join(ICON_D, "set_音量.png")).convert("RGBA")
    pill_button(im, d, 12, 272, 104, 40, "开始游戏", "进入擂台", True, ico_start)
    pill_button(im, d, 124, 272, 104, 40, "设置", "音量 · 亮度", False, Image.open(os.path.join(ICON_D, "set_音量.png")).convert("RGBA"))
    out = os.path.join(D, "cover_final.png")
    im.convert("RGB").save(out)
    im.resize((W * 2, H * 2), Image.LANCZOS).save(os.path.join(D, "cover_final_2x.png"))
    print("cover ->", out)

if __name__ == "__main__":
    make_icons()
    make_cover()
