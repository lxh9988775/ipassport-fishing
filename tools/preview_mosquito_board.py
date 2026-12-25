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
COIL_PX, COIL_PY = 159, 186
S = 2.0 / 3.0


def F(px):
    return ImageFont.truetype(KAI, max(8, int(round(px))))


def paste(im, fn, cx, cy):
    sp = Image.open(os.path.join(ART, fn)).convert("RGBA")
    im.alpha_composite(sp, (int(round(cx - sp.width / 2)), int(round(cy - sp.height / 2))))


def hud_bar(im, level, badge, combo, bumps, msg, sub, left_x10, limit_x10, show_time=True, urgent=False):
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
    d.text((W / 2, BAR_Y + 35), sub, font=F(11), fill=(122, 110, 92), anchor="mm")
    if show_time:
        d.rectangle((26, BAR_Y + 43, 214, BAR_Y + 46), fill=(36, 31, 26))
        d.rectangle((26, BAR_Y + 43, 26 + int(188 * left_x10 / limit_x10), BAR_Y + 46),
                    fill=(197, 68, 47) if left_x10 < 20 else (36, 31, 26))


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
    return Image.open(os.path.join(ART, "mq_cover.png")).convert("RGBA")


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
    hud_bar(im, 1, "有提示", 0, 0, "看它怎么飞 · 记住箭头", "飞完点香 · 香尽前要打爆蚊子", 240, 240, False)
    return im


def board_input():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_08.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    draw_trail(im, pts, 5)
    paste(im, "mq_dot.png", *pts[1])
    paste(im, "mq_dot.png", *pts[2])
    paste(im, "mq_mosq_1.png", *pts[5])
    hud_bar(im, 4, "看轨迹", 2, 0, "香还剩 12.0 秒 · 按 ↑ / ↓", "↑ 上    ↓ 下    香尽前按完 5 下", 120, 120)
    return im


def board_burst():
    im = board_input()
    im.alpha_composite(Image.open(os.path.join(ART, "mq_burst_1.png")),
                       (int(160 - 80), int(67 - 80)))
    hud_bar(im, 4, "看轨迹", 3, 0, "五轮全中 · 下一关", "↑ 上    ↓ 下    香尽前按完 5 下", 120, 120)
    return im


def board_bite():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_12.png")), (COIL_PX, COIL_PY))
    pts = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]
    draw_trail(im, pts, 5, 0.2)
    paste(im, "mq_bump.png", BUMPS_X[0], ARM_Y - 2)
    paste(im, "mq_front.png", BUMPS_X[0], ARM_Y - 16)
    hud_bar(im, 4, "看轨迹", 0, 1, "没拍中 · 叮了一个小红疙瘩", "↑ 上    ↓ 下    香尽前按完 5 下", 80, 120, urgent=True)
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
        ("show", board_show()),
        ("input", board_input()),
        ("burst", board_burst()),
        ("bite", board_bite()),
        ("over", board_over()),
    ]
    for k, im in scenes:
        im.convert("RGB").save(os.path.join(OUT, "board_%s.png" % k))

    # 总览拼图：左列试玩版真实封面 / 右列板子各态
    canvas = Image.new("RGB", (W * 3 + 40, H * 2 + 70), (238, 232, 220))
    d = ImageDraw.Draw(canvas)
    d.text((12, 8), "左：试玩版真实渲染(360x480→240x320)   |   右：固件按源码坐标预览(240x320)",
           font=F(13), fill=(36, 31, 26))
    labels = ["cover", "show", "input", "burst", "bite", "over"]
    for idx, (k, im) in enumerate([("cover", real)] + scenes):
        col, row = idx % 3, idx // 3
        x = 10 + col * (W + 10)
        y = 36 + row * (H + 20)
        canvas.paste(im.convert("RGB"), (x, y))
        d.text((x + 4, y + H + 2), "REAL " if idx == 0 else "BOARD " + k.upper(),
               font=F(10), fill=(100, 80, 60))
    canvas.save(os.path.join(OUT, "compare_board_vs_v3.png"))
    os.remove(raw)
    print("输出:", os.path.join(OUT, "compare_board_vs_v3.png"))
    print("单帧:", sorted(x for x in os.listdir(OUT) if x.startswith("board_")))


if __name__ == "__main__":
    main()
