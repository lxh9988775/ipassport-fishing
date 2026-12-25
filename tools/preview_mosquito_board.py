#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
preview_mosquito_board.py - 按 main/mosquito.c 的真实坐标合成 240x320 板子预览，
并与试玩版 V3 的真实浏览器渲染帧并排输出对比图（左：试玩版真实渲染缩放 240x320；
右：固件按源码坐标预览）。用于上板前核对同源坐标与视觉一致性。
"""
import os
import asyncio
import base64
import json
import shutil
import subprocess
import time
import urllib.request
import urllib.parse
from PIL import Image, ImageDraw, ImageFont
import websockets

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, "build", "mosquito_art")
UI = os.path.join(ROOT, "build", "mosquito_ui")
OUT = os.path.join(ROOT, "build", "mosquito_board_preview")
CHROME = r"C:/Program Files/Google/Chrome/Application/chrome.exe"
KAI = r"C:/Windows/Fonts/simkai.ttf"
W, H = 240, 320
HUD_H, BAR_Y, BAR_H = 22, 272, 48
ARM_Y = 248
BUMPS_X = [67, 120, 173]
COIL_PX, COIL_PY = 149, 180
S = 2.0 / 3.0


def F(px):
    return ImageFont.truetype(KAI, max(8, int(round(px))))


def paste(im, fn, cx, cy):
    sp = Image.open(os.path.join(ART, fn)).convert("RGBA")
    im.alpha_composite(sp, (int(round(cx - sp.width / 2)), int(round(cy - sp.height / 2))))


def hud_bar(im, level, badge, combo, bumps, msg, sub, urgent=False):
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, W, HUD_H), fill=(233, 221, 194))
    d.line((5, HUD_H, W - 5, HUD_H), fill=(36, 31, 26), width=1)
    d.text((6, 11), "第 %d 关" % level, font=F(12), fill=(36, 31, 26), anchor="lm")
    d.text((54, 11), badge, font=F(12),
           fill=(75, 107, 51) if badge == "有提示" else (197, 68, 47), anchor="lm")
    d.text((162, 11), "连击 %d" % combo, font=F(12), fill=(36, 31, 26), anchor="lm")
    for i in range(3):
        x, y = 124 + i * 10, 11
        if i < bumps:
            d.ellipse((x - 3.5, y - 3.5, x + 3.5, y + 3.5), fill=(197, 68, 47))
        else:
            d.ellipse((x - 3.5, y - 3.5, x + 3.5, y + 3.5), outline=(36, 31, 26), width=1)
    d.rectangle((0, BAR_Y, W, H), fill=(233, 221, 194))
    d.line((5, BAR_Y, W - 5, BAR_Y), fill=(36, 31, 26), width=1)
    d.text((W / 2, BAR_Y + 17), msg, font=F(15),
           fill=(197, 68, 47) if urgent else (36, 31, 26), anchor="mm")
    d.text((W / 2, BAR_Y + 38), sub, font=F(11), fill=(92, 82, 68), anchor="mm")


def draw_trail(im, pts, upto, alpha=1.0):
    d = ImageDraw.Draw(im)
    for i in range(1, min(upto, len(pts) - 1) + 1):
        a, b = pts[i - 1], pts[i]
        mx = (a[0] + b[0]) / 2
        my = (a[1] + b[1]) / 2 + (-5 if i % 2 else 5)
        out = []
        for k in range(16):
            t = k / 15
            u = 1 - t
            out.append((u * u * a[0] + 2 * u * t * mx + t * t * b[0],
                        u * u * a[1] + 2 * u * t * my + t * t * b[1]))
        d.line(out, fill=(48, 42, 36, int(255 * alpha * 0.52)), width=2)


def board_cover():
    im = Image.open(os.path.join(ART, "mq_cover.png")).convert("RGBA")
    d = ImageDraw.Draw(im)
    d.text((W / 2, 242), "最高第 1 关 · 连击 0", font=F(12), fill=(92, 82, 68), anchor="mm")
    for i, t in enumerate(["按 OK 开始", "换一只蚊子", "音效：开", "挑战榜"]):
        d.text((W / 2, 263 + i * 15), "> %s <" % t if i == 0 else t,
               font=F(12), fill=(197, 68, 47) if i == 0 else (36, 31, 26), anchor="mm")
    return im


def board_board():
    im = Image.new("RGB", (W, H), (233, 221, 194))
    d = ImageDraw.Draw(im)
    d.text((W / 2, 42), "挑战榜", font=F(16), fill=(197, 68, 47), anchor="mm")
    d.line((24, 60, W - 24, 60), fill=(36, 31, 26), width=1)
    rows = [("最高关卡", "第 1 关"), ("最高连击", "0 连"), ("单局拍蚊", "0 只"),
            ("累计拍蚊", "0 只"), ("百蚊挑战", "0 / 100")]
    for i, (k, v) in enumerate(rows):
        y = 84 + i * 34
        d.text((24, y), k, font=F(12), fill=(92, 82, 68), anchor="lm")
        d.text((216, y), v, font=F(16), fill=(36, 31, 26), anchor="rm")
    d.line((24, 262, W - 24, 262), fill=(36, 31, 26), width=1)
    d.text((W / 2, 284), "按 OK 或长按返回", font=F(12), fill=(92, 82, 68), anchor="mm")
    return im


def board_show():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_00.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    draw_trail(im, pts, 4)
    paste(im, "mq_arrow_up.png", *pts[1])
    paste(im, "mq_arrow_down.png", *pts[2])
    paste(im, "mq_arrow_up.png", *pts[3])
    paste(im, "mq_arrow_down.png", *pts[4])
    paste(im, "mq_mosq_0.png", *pts[4])
    hud_bar(im, 1, "有提示", 0, 0, "看它怎么飞 · 记住箭头", "飞完点香 · 轨迹只亮 5 秒")
    return im


def board_input():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_08.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    draw_trail(im, pts, 5)
    paste(im, "mq_dot.png", *pts[1])
    paste(im, "mq_dot.png", *pts[2])
    paste(im, "mq_mosq_1.png", *pts[5])
    hud_bar(im, 4, "看轨迹", 2, 0, "盘香烧完前按 ↑ / ↓", "↑ 上    ↓ 下    盘香是倒计时")
    return im


def board_trail_gone():
    """30 关起：轨迹只亮 1 秒即消失，盘香继续烧，凭记忆按。"""
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_10.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    paste(im, "mq_mosq_2.png", *pts[5])
    hud_bar(im, 30, "夜战", 6, 0, "看不见了 · 按 ↑ / ↓", "↑ 上    ↓ 下    盘香是倒计时")
    return im


def board_burst():
    im = board_input()
    im.alpha_composite(Image.open(os.path.join(ART, "mq_burst_1.png")),
                       (int(160 - 80), int(67 - 80)))
    hud_bar(im, 4, "看轨迹", 3, 0, "五轮全中 · 下一关", "↑ 上    ↓ 下    盘香是倒计时")
    return im


def board_bite():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_12.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    draw_trail(im, pts, 5, 0.2)
    paste(im, "mq_bump.png", BUMPS_X[0], ARM_Y - 2)
    paste(im, "mq_front.png", BUMPS_X[0], ARM_Y - 16)
    hud_bar(im, 4, "看轨迹", 0, 1, "没拍中 · 叮了一个小红疙瘩", "↑ 上    ↓ 下    盘香是倒计时", urgent=True)
    return im


def board_over():
    im = Image.open(os.path.join(ART, "mq_over.png")).convert("RGBA")
    d = ImageDraw.Draw(im)
    d.text((W / 2, 100), "抵达第 4 关 · 最高连击 12", font=F(12), fill=(36, 31, 26), anchor="mm")
    d.text((W / 2, 298), "按 OK 再来一局", font=F(16), fill=(36, 31, 26), anchor="mm")
    return im


def chrome_canvas_shot(url, out):
    """用真实浏览器渲染并从 canvas.toDataURL 抓原始 360x480 帧（无外壳/黑边）。"""
    prof = os.path.join(OUT, "_cdp_real")
    shutil.rmtree(prof, ignore_errors=True)
    port = 9377
    p = subprocess.Popen([CHROME, "--headless=new", "--disable-gpu", "--no-sandbox",
                          "--hide-scrollbars", "--remote-debugging-port=%d" % port,
                          "--user-data-dir=" + prof, "--window-size=1000,760", "about:blank"],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ws_url = None
        for _ in range(80):
            try:
                j = json.loads(urllib.request.urlopen("http://127.0.0.1:%d/json" % port, timeout=1).read())
                pg = [t for t in j if t.get("type") == "page"]
                if pg:
                    ws_url = pg[0]["webSocketDebuggerUrl"]
                    break
            except Exception:
                pass
            time.sleep(0.25)
        assert ws_url, "CDP 未就绪"

        async def run():
            async with websockets.connect(ws_url, max_size=None) as ws:
                mid = 0
                async def cmd(m, params=None):
                    nonlocal mid
                    mid += 1
                    await ws.send(json.dumps({"id": mid, "method": m, "params": params or {}}))
                    while True:
                        r = json.loads(await ws.recv())
                        if r.get("id") == mid:
                            return r.get("result", {})
                await cmd("Page.enable")
                await cmd("Runtime.enable")
                await cmd("Page.navigate", {"url": url})
                await asyncio.sleep(1.4)
                r = await cmd("Runtime.evaluate", {
                    "expression": "document.getElementById('cv').toDataURL('image/png')",
                    "returnByValue": True})
                return r["result"]["value"]
        data = asyncio.run(run())
        with open(out, "wb") as f:
            f.write(base64.b64decode(data.split(",", 1)[1]))
    finally:
        p.terminate()
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
        shutil.rmtree(prof, ignore_errors=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    # 试玩版真实渲染封面（截取 360x480 画布区，缩放到 240x320）
    url = "file:///" + urllib.parse.quote(
        os.path.join(UI, "灯下拍蚊_水墨试玩版V3.html").replace("\\", "/"))
    raw = os.path.join(OUT, "_real_cover.png")
    chrome_canvas_shot(url, raw)
    real = Image.open(raw).convert("RGB")
    assert real.size == (360, 480), real.size
    real = real.resize((W, H), Image.LANCZOS)
    real.save(os.path.join(OUT, "real_cover_240.png"))

    scenes = [
        ("cover", board_cover()),
        ("board", board_board()),
        ("show", board_show()),
        ("input", board_input()),
        ("gone", board_trail_gone()),
        ("burst", board_burst()),
        ("bite", board_bite()),
        ("over", board_over()),
    ]
    for k, im in scenes:
        im.convert("RGB").save(os.path.join(OUT, "board_%s.png" % k))

    # 总览拼图：真机旧版问题帧 / 试玩版真实封面 / 修复后固件各态
    items = []
    frame0 = os.path.join(OUT, "real_frames", "f00_0000.png")
    if os.path.exists(frame0):
        dev = Image.open(frame0).convert("RGB").crop((118, 646, 459, 1073))
        dev = dev.resize((W, H), Image.LANCZOS)
        dev.save(os.path.join(OUT, "real_device_before.png"))
        items.append(("DEVICE BEFORE", dev))
    # 用户 r6 真机照片：证明 12px 字库漏扫 mosquito.c 导致「烧」变方框
    tofu = os.path.join(OUT, "real_frames", "user_a_crop.png")
    if os.path.exists(tofu):
        items.append(("DEVICE r6 TOFU", Image.open(tofu).convert("RGB").resize((W, H), Image.LANCZOS)))
    items.append(("REAL V3 COVER", real))
    for k, im in scenes:
        items.append(("BOARD " + k.upper(), im.convert("RGB")))

    cols = 4
    rows = (len(items) + cols - 1) // cols
    canvas = Image.new("RGB", (W * cols + 10 * (cols + 1), (H + 24) * rows + 46), (238, 232, 220))
    d = ImageDraw.Draw(canvas)
    d.text((10, 8), "第1格：真机旧版(修复前)  |  第2格：r6真机缺字证据  |  第3格：试玩版真实渲染  |  其余：修复后固件按源码坐标预览",
           font=F(13), fill=(36, 31, 26))
    for idx, (label, im) in enumerate(items):
        col, row = idx % cols, idx // cols
        x = 10 + col * (W + 10)
        y = 36 + row * (H + 24)
        canvas.paste(im, (x, y))
        d.text((x + 4, y + H + 3), label, font=F(10), fill=(100, 80, 60))
    canvas.save(os.path.join(OUT, "compare_board_vs_v3.png"))
    os.remove(raw)
    print("输出:", os.path.join(OUT, "compare_board_vs_v3.png"))
    print("单帧:", sorted(x for x in os.listdir(OUT) if x.startswith("board_")))


if __name__ == "__main__":
    main()
