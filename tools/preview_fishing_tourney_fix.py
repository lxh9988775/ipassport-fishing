# -*- coding: utf-8 -*-
"""赛事反馈对比图：从固件源码坐标 + 真实底图拼，不手绘控件。
屏1=现在真机(菜单选赛事直接抛竿，无提示无倒计时)
屏2=修复后·赛事准备页(源码坐标预览，新页面无真机照)
屏3=修复后·赛事中收线页(真实底图 + 顶栏倒计时，坐标同源)

坐标来源 main/fishing.c（patch_fishing_tourney_feedback.py 打的）：
  准备页面板 (0,HUD_H=22) 尺寸 240x274，pad_all=0：
    金框 (12,10,216,2)/(12,262,216,2)/(12,10,2,254)/(226,10,2,254)
    标题"赛事开始" (56,26) 16px 金
    分隔线 (30,52,180,1)
    奖杯 (98,60) 44x48（复用 award_trophy）
    "限时 90 秒" (62,126) 16px 青
    "按得分晋级" (66,156) 16px 白
  倒计时：g_lbl_high 原位置 (96,4) 16px 金
"""
from PIL import Image, ImageDraw, ImageFont

ROOT = "C:/Users/8605464/Desktop/AIpassport"
FONT = "C:/Windows/Fonts/msyh.ttc"
FONTB = "C:/Windows/Fonts/msyhbd.ttc"
f16 = ImageFont.truetype(FONT, 16)
f16b = ImageFont.truetype(FONTB, 16)
f12 = ImageFont.truetype(FONT, 12)

GOLD = (255, 224, 140)
TEAL = (108, 190, 174)
WHITE = (232, 240, 248)
INK = (8, 24, 48)
FRAME = (238, 190, 96)

HUD_H = 22


def load(name):
    return Image.open("%s/build/fish_real/%s" % (ROOT, name)).convert("RGBA")


def screen1_now():
    """现在真机：菜单选赛事 → 直接钓鱼场景（无提示）。
    直接用固件真实底图，顶栏中间就是"最高 xxx"（不是倒计时），不再叠加。"""
    im = load("reel_real.png").copy()
    return im.convert("RGB")


def screen2_start():
    """修复后·赛事准备页（源码坐标预览，新页面无真机照）"""
    im = Image.new("RGBA", (240, 320), (0, 0, 0, 255))
    d = ImageDraw.Draw(im)
    # 顶栏黑底（游戏 HUD 常驻）
    d.rectangle([0, 0, 240, HUD_H + 2], fill=(0, 0, 0))
    d.text((17, 4), "得分 301", font=f16b, fill=WHITE)
    d.text((96, 4), "最高 301", font=f16b, fill=WHITE)
    # 准备页面板 (0,22) 深蓝底
    py = HUD_H
    d.rectangle([0, py, 240, 320], fill=INK)
    # 金框（面板内坐标 + py）
    for x0, y0, x1, y1 in [
        (12, 10, 228, 12), (12, 262, 228, 264),
        (12, 10, 14, 264), (226, 10, 228, 264),
    ]:
        d.rectangle([x0, y0 + py, x1, y1 + py], fill=FRAME)
    # 标题
    d.text((56, 26 + py), "赛事开始", font=f16b, fill=GOLD)
    d.rectangle([30, 52 + py, 210, 53 + py], fill=FRAME)
    # 奖杯（同一张贴图）
    cup = load("award_trophy.png")
    im.alpha_composite(cup, (98, 60 + py))
    d = ImageDraw.Draw(im)
    d.text((62, 126 + py), "限时 90 秒", font=f16, fill=TEAL)
    d.text((66, 156 + py), "按得分晋级", font=f16, fill=WHITE)
    # 底部提示条
    d.rectangle([0, 298, 240, 320], fill=(12, 28, 52))
    d.text((40, 302), "OK 开钓 · 长按返回菜单", font=f12, fill=(147, 167, 189))
    return im.convert("RGB")


def screen3_reel():
    """修复后·赛事中收线页：真实底图 + 顶栏倒计时（源码 g_lbl_high 位置 96,4）"""
    im = load("reel_real.png").copy()
    d = ImageDraw.Draw(im)
    # 顶栏中间改倒计时（金色）
    d.text((96, 4), "01:17", font=f16b, fill=GOLD)
    # 左下角加小"赛事中"角标，明确这是比赛（真实底图上叠，坐标标注清楚）
    d.rectangle([8, 226, 62, 240], fill=INK)
    d.rectangle([8, 226, 62, 240], outline=FRAME, width=1)
    d.text((13, 227), "赛事中", font=f12, fill=GOLD)
    return im.convert("RGB")


def compose():
    screens = [
        (screen1_now(), "① 现在真机", "选赛事→直接抛竿，无提示、无倒计时"),
        (screen2_start(), "② 修复后·赛事准备页", "进赛事先弹提示，OK 才开钓（源码坐标预览）"),
        (screen3_reel(), "③ 修复后·赛事中", "真实收线底图 + 顶栏金色倒计时（同源坐标）"),
    ]
    SCALE = 2
    pad = 16
    w = 240 * SCALE
    h = 320 * SCALE
    label_h = 58
    total_w = pad * 2 + w * 3 + pad * 2
    total_h = pad + label_h + h + pad + 20
    sheet = Image.new("RGB", (total_w, total_h), (238, 240, 244))
    d = ImageDraw.Draw(sheet)
    d.text((pad, 6), "钓鱼赛事上机反馈修复 · 三屏对比（左=现在问题，中/右=修复后）",
           font=ImageFont.truetype(FONTB, 17), fill=(20, 24, 32))
    for i, (im, title, sub) in enumerate(screens):
        x = pad + i * (w + pad)
        y = pad + label_h
        d.text((x, pad + 24), title, font=ImageFont.truetype(FONTB, 14), fill=(20, 24, 32))
        d.text((x, pad + 42), sub, font=f12, fill=(90, 96, 108))
        big = im.resize((w, h), Image.NEAREST)
        sheet.paste(big, (x, y))
        d.rectangle([x, y, x + w - 1, y + h - 1], outline=(120, 124, 132), width=1)
    out = "%s/build/fish_ui/fishing_tourney_fix_compare.png" % ROOT
    sheet.save(out)
    print("saved", out, sheet.size)


if __name__ == "__main__":
    compose()
