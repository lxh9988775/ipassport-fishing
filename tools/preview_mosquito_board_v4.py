#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
preview_mosquito_board_v4.py - V4 四项（蚊性/续香/试拍/挑战榜段位）上板前对照：
  左列 = 电脑试玩版 V4 真实浏览器渲染（canvas.toDataURL 抓 360x480 帧，缩到 240x320）
  右列 = 固件 main/mosquito.c 按源码坐标的 240x320 预览（同源贴图 build/mosquito_art）

输出：build/mosquito_board_preview/compare_v4_fw.png + 各单帧
"""
import asyncio
import base64
import json
import os
import shutil
import subprocess
import time
import urllib.parse
import urllib.request

import websockets
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, "build", "mosquito_art")
UI = os.path.join(ROOT, "build", "mosquito_ui")
OUT = os.path.join(ROOT, "build", "mosquito_board_preview")
CHROME = r"C:/Program Files/Google/Chrome/Application/chrome.exe"
OTF = os.path.join(ROOT, "assets", "fonts", "SourceHanSansCN-Normal.otf")
W, H = 240, 320
HUD_H, BAR_Y, BAR_H = 22, 272, 48
ARM_Y = 248
BUMPS_X = [67, 120, 173]
COIL_PX, COIL_PY = 149, 180
INK = (36, 31, 26)
RED = (197, 68, 47)
PAPER = (233, 221, 194)
MIST = (122, 110, 92)
SUB = (92, 82, 68)
GREEN = (75, 107, 51)
S = 2.0 / 3.0


def F12():
    return ImageFont.truetype(OTF, 12)


def F16():
    return ImageFont.truetype(OTF, 16)


def paste(im, fn, cx, cy):
    sp = Image.open(os.path.join(ART, fn)).convert("RGBA")
    im.alpha_composite(sp, (int(round(cx - sp.width / 2)), int(round(cy - sp.height / 2))))


def txt(im, x, y, s, font, fill, anchor="lm"):
    ImageDraw.Draw(im).text((x, y), s, font=font, fill=fill, anchor=anchor)


def hud_bar(im, lv, badge, badge_col, combo, bumps, msg, sub, msg_col=INK):
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, W, HUD_H), fill=PAPER)
    txt(im, 6, 11, lv, F12(), INK, "lm")
    txt(im, 54, 11, badge, F12(), badge_col, "lm")
    txt(im, 162, 11, "连击 %d" % combo, F12(), INK, "lm")
    for i in range(3):
        x, y = 124 + i * 10, 11
        if i < bumps:
            d.ellipse((x - 3.5, y - 3.5, x + 3.5, y + 3.5), fill=RED)
        else:
            d.ellipse((x - 3.5, y - 3.5, x + 3.5, y + 3.5), outline=INK, width=1)
    d.rectangle((0, BAR_Y, W, H), fill=PAPER)
    txt(im, W / 2, BAR_Y + 19, msg, F16(), msg_col, "mm")
    txt(im, W / 2, BAR_Y + 38, sub, F12(), SUB, "mm")


def draw_trail(im, pts, upto, alpha=1.0, ghost=None, from_i=1):
    """pts[0] 起点，pts[1..n] 各步终点；ghost 为 0 基步序号（对应线 idx=ghost）"""
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for i in range(from_i, min(upto, len(pts) - 1) + 1):
        a = pts[i - 1]
        b = pts[i]
        mx = (a[0] + b[0]) / 2
        my = (a[1] + b[1]) / 2 + (-5 if i % 2 else 5)
        out = []
        for k in range(24):
            t = k / 23
            u = 1 - t
            out.append((u * u * a[0] + 2 * u * t * mx + t * t * b[0],
                        u * u * a[1] + 2 * u * t * my + t * t * b[1]))
        seg_alpha = alpha * (0.16 if (ghost is not None and (i - 1) == ghost) else 1.0)
        d.line(out, fill=(48, 42, 36, int(255 * seg_alpha * 0.52)), width=2)
    im.alpha_composite(layer)


def fw_cover():
    im = Image.open(os.path.join(ART, "mq_cover.png")).convert("RGBA")
    txt(im, W / 2, 243, "执扇人 · 最高第 12 关 · 连击 27", F12(), SUB, "mm")
    menus = ["按 OK 开始", "换蚊子：普通墨蚊", "音效：开", "挑战榜"]
    for i, t in enumerate(menus):
        s = "> %s <" % t if i == 0 else t
        txt(im, W / 2, 263 + i * 15, s, F12(), RED if i == 0 else INK, "mm")
    return im


def fw_board(best_lv=12, best=27, kills=102, types=0b0111):
    im = Image.new("RGBA", (W, H), PAPER)
    d = ImageDraw.Draw(im)
    txt(im, W / 2, 18, "挑战榜", F16(), RED, "mm")
    ranks = ["拍蚊学徒", "执扇人", "灭蚊宗师"]
    ri = 2 if best_lv >= 30 else (1 if best_lv >= 10 else 0)
    txt(im, W / 2, 42, ranks[ri], F16(), INK, "mm")
    nl = 0 if best_lv >= 30 else (30 if best_lv >= 10 else 10)
    nxt = "已到最高段位" if nl == 0 else "距「%s」还差 %d 关" % (ranks[ri + 1], nl - best_lv)
    txt(im, W / 2, 63, nxt, F12(), MIST, "mm")
    rows = [("最高关卡", "第 %d 关" % best_lv), ("最高连击", "%d 连" % best),
            ("累计拍死", "%d 只" % kills),
            ("百蚊挑战", "已达成" if kills >= 100 else "%d / 100" % kills)]
    for i, (k, v) in enumerate(rows):
        y = 78 + i * 28
        txt(im, 30, y + 10, k, F12(), SUB, "lm")
        txt(im, 210, y + 9, v, F16(), INK, "rm")
    txt(im, 30, 199, "蚊谱收录", F12(), SUB, "lm")
    txt(im, 210, 197, "3 / 4", F16(), INK, "rm")
    names = ["普通墨蚊", "急飞蚊", "虚影蚊", "假动作蚊"]
    for i in range(4):
        cx = 42 + i * 52
        have = (types >> i) & 1
        if have:
            fn = "mq_ms_%d.png" % i
            sp = Image.open(os.path.join(ART, fn)).convert("RGBA")
            im.alpha_composite(sp, (cx - sp.width // 2, 214 + (42 - sp.height) // 2))
            txt(im, cx, 269, names[i], F12(), INK, "mm")
        else:
            txt(im, cx, 269, "？？？", F12(), INK, "mm")
    txt(im, W / 2, 301, "按 OK 或长按返回", F12(), SUB, "mm")
    return im


def tut_path():
    """与固件 start_game 试拍同源：g_rng=20261225，n=2"""
    rng = 20261225

    def u32():
        nonlocal rng
        rng = (rng * 1664525 + 1013904223) & 0xFFFFFFFF
        return rng

    pts = [((int)(40 * S), (int)(205 * S))]
    y = 205
    for i in range(2):
        pct = u32() % 100
        sign = -1 if pct < 50 else 1
        dy = sign * (46 + (u32() % 23))
        ny = y + dy
        if ny < 100:
            ny = y + 50
            dy = 50
        if ny > 310:
            ny = y - 50
            dy = -50
        pts.append(((int)((40 + (i + 1) * 52) * S), (int)(ny * S)))
        y = ny
    return pts


PTS = [(27, 137), (53, 97), (80, 120), (107, 80), (133, 107), (160, 67)]


def fw_tut_input():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_00.png")), (COIL_PX, COIL_PY))
    pts = tut_path()
    draw_trail(im, pts, 2, 0.95)
    for i in range(2):
        dir_up = pts[i + 1][1] < pts[i][1]
        paste(im, "mq_arrow_up.png" if dir_up else "mq_arrow_down.png", *pts[i + 1])
    paste(im, "mq_mosq_0.png", *pts[2])
    hud_bar(im, "试拍", "教学", GREEN, 0, 0, "现在按 ↑ / ↓", "试拍不计时 · 跟着箭头按")
    return im


def fw_bonus():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_04.png")), (COIL_PX, COIL_PY))
    draw_trail(im, PTS, 5, 0.88)
    for i in range(3):
        paste(im, "mq_dot.png", *PTS[i + 1])
    paste(im, "mq_mosq_0.png", *PTS[5])
    txt(im, 193, 173, "续香 +0.8s", F12(), RED, "mm")
    hud_bar(im, "第 1 关", "有提示", GREEN, 3, 0, "盘香烧完前按 ↑ / ↓", "↑ 上    ↓ 下    盘香是倒计时")
    return im


def fw_ghost():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_07.png")), (COIL_PX, COIL_PY))
    draw_trail(im, PTS, 5, 0.82, ghost=2)
    paste(im, "mq_mosq_2.png", *PTS[5])
    hud_bar(im, "第 5 关", "看轨迹", RED, 0, 0, "盘香烧完前按 ↑ / ↓", "↑ 上    ↓ 下    盘香是倒计时")
    return im


def fw_feint():
    im = Image.open(os.path.join(ART, "mq_bg.png")).convert("RGBA")
    im.alpha_composite(Image.open(os.path.join(ART, "mq_coil_00.png")), (COIL_PX, COIL_PY))
    k = 2
    draw_trail(im, PTS, k, 1.0)
    a = PTS[k]
    d = 1 if PTS[k + 1][1] > PTS[k][1] else -1
    fx = a[0] + int(14 * S)
    fy = a[1] - d * int(30 * S)
    paste(im, "mq_mosq_3.png", fx, fy)
    hud_bar(im, "第 6 关", "看轨迹", RED, 0, 0, "看它怎么飞 · 记住墨线", "假动作蚊 · 轨迹亮 5 秒")
    return im


def fw_over():
    im = Image.open(os.path.join(ART, "mq_over.png")).convert("RGBA")
    txt(im, W / 2, 106, "抵达第 4 关 · 最高连击 12", F12(), INK, "mm")
    txt(im, W / 2, 126, "段位 拍蚊学徒 · 累计拍死 23 只", F12(), MIST, "mm")
    txt(im, W / 2, 300, "按 OK 再来一局", F16(), INK, "mm")
    return im


async def capture_real_v4(scenes):
    """真实 Chrome 驱动 V4，按场景抓 canvas 原生 360x480 帧"""
    url = "file:///" + urllib.parse.quote(
        os.path.join(UI, "灯下拍蚊_水墨试玩版V4.html").replace("\\", "/"))
    prof = os.path.join(OUT, "_cdp_v4")
    shutil.rmtree(prof, ignore_errors=True)
    port = 9388
    p = subprocess.Popen([CHROME, "--headless=new", "--disable-gpu", "--no-sandbox",
                          "--hide-scrollbars", "--autoplay-policy=no-user-gesture-required",
                          "--remote-debugging-port=%d" % port,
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

            async def ev(expr, ap=True):
                r = await cmd("Runtime.evaluate", {"expression": expr, "returnByValue": True,
                                                   "awaitPromise": ap})
                if "exceptionDetails" in r:
                    raise RuntimeError("JS error: %s" % json.dumps(r["exceptionDetails"])[:400])
                return r["result"].get("value")

            async def shot(name):
                d = await ev("document.getElementById('cv').toDataURL('image/png')", False)
                raw = os.path.join(OUT, name + "_raw.png")
                with open(raw, "wb") as f:
                    f.write(base64.b64decode(d.split(",", 1)[1]))
                im = Image.open(raw).convert("RGB")
                assert im.size == (360, 480), im.size
                im.resize((W, H), Image.LANCZOS).save(os.path.join(OUT, "real_" + name + ".png"))
                os.remove(raw)

            async def wait(cond, tries=160):
                await ev("""(async()=>{for(let i=0;i<%d;i++){ if(%s) return true;
                           await new Promise(r=>setTimeout(r,40)); } return false;})()""" % (tries, cond))

            await cmd("Page.enable")
            await cmd("Runtime.enable")
            await cmd("Page.navigate", {"url": url})
            await asyncio.sleep(1.0)
            await ev("localStorage.clear(); 1", False)
            await ev("""localStorage.setItem('inkmos4_bestLv','12'); localStorage.setItem('inkmos4_best','27');
                        localStorage.setItem('inkmos4_kills','102'); localStorage.setItem('inkmos4_types','7');
                        localStorage.setItem('inkmos4_tut','1'); 1""", False)
            await cmd("Page.reload")
            await asyncio.sleep(1.1)
            await shot("cover")
            # 挑战榜
            await ev("document.getElementById('btnBoard').click(); 1", False)
            await asyncio.sleep(0.35)
            await shot("board")
            await ev("document.getElementById('btnBoard').click(); 1", False)
            await asyncio.sleep(0.2)
            # 首局试拍输入（清 tut 重载进入）
            await ev("localStorage.removeItem('inkmos4_tut'); 1", False)
            await cmd("Page.reload")
            await asyncio.sleep(1.0)
            await ev("window.__press('ok'); 1", False)
            await wait("window.__dbg().state==='input'")
            await asyncio.sleep(0.18)
            await shot("tut_input")
            # 续香飘字（第 1 关连按 3 下）
            await ev("window.__force(0,1); 1", False)
            await wait("window.__dbg().state==='input'")
            for _ in range(3):
                await ev("window.__press(window.__dbg().dirs[window.__dbg().cursor] < 0 ? 'up':'down'); 1", False)
                await asyncio.sleep(0.07)
            await shot("bonus")
            # 虚影蚊
            await ev("window.__force(2,5); 1", False)
            await wait("window.__dbg().state==='input'")
            await asyncio.sleep(0.2)
            await shot("ghost")
            # 假动作蚊演示中段
            await ev("window.__force(3,6); 1", False)
            await wait("(()=>{const a=window.__dbg().actor; return a && a.feint;})()")
            await asyncio.sleep(0.05)
            await shot("feint")
    finally:
        p.terminate()
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
        shutil.rmtree(prof, ignore_errors=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    asyncio.run(capture_real_v4(None))
    scenes = [
        ("cover", fw_cover()),
        ("board", fw_board()),
        ("tut_input", fw_tut_input()),
        ("bonus", fw_bonus()),
        ("ghost", fw_ghost()),
        ("feint", fw_feint()),
        ("over", fw_over()),
    ]
    for k, im in scenes:
        im.convert("RGB").save(os.path.join(OUT, "fw_%s.png" % k))

    pairs = [("封面（段位行 + 换蚊子菜单）", "cover", True),
             ("挑战榜（段位 / 蚊谱 / 百蚊）", "board", True),
             ("首局 2 步试拍（不计时）", "tut_input", True),
             ("连击续香（+0.8s 飘字）", "bonus", True),
             ("虚影蚊（某段墨线淡到 16%）", "ghost", True),
             ("假动作蚊（演示反方向晃）", "feint", True),
             ("结束页（段位行，固件预览）", "over", False)]
    ch = H
    pad = 12
    head = 46
    cell_w = W
    rows = (len(pairs) + 1) // 2
    canvas = Image.new("RGB", (4 * cell_w + 5 * pad, rows * (ch + 40) + head), (238, 232, 220))
    d = ImageDraw.Draw(canvas)
    d.text((pad, 14), "每场景：左=试玩版V4真实浏览器渲染  |  右=固件 main/mosquito.c 同源预览（240x320）",
           font=F12(), fill=INK)
    for idx, (title, key, has_real) in enumerate(pairs):
        row = idx // 2
        pair_col = idx % 2
        base_x = pad + pair_col * (2 * cell_w + pad)
        y0 = head + row * (ch + 40)
        if has_real:
            canvas.paste(Image.open(os.path.join(OUT, "real_%s.png" % key)), (base_x, y0 + 16))
            d.text((base_x + 2, y0), title + " · 试玩版真实", font=F12(), fill=(100, 80, 60))
            canvas.paste(Image.open(os.path.join(OUT, "fw_%s.png" % key)).convert("RGB"),
                         (base_x + cell_w + 8, y0 + 16))
            d.text((base_x + cell_w + 10, y0), "固件同源预览 · " + key, font=F12(), fill=(100, 80, 60))
        else:
            canvas.paste(Image.open(os.path.join(OUT, "fw_%s.png" % key)).convert("RGB"),
                         (base_x, y0 + 16))
            d.text((base_x + 2, y0), title, font=F12(), fill=(100, 80, 60))
    outp = os.path.join(OUT, "compare_v4_fw.png")
    canvas.save(outp)
    print("输出:", outp)


if __name__ == "__main__":
    main()
