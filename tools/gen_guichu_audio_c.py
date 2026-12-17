# -*- coding: utf-8 -*-
"""把 build/guichu_audio/*.raw 打包成 assets/guichu_audio.c/.h (const uint8_t 存flash)。
16k 16bit mono 裸PCM，播放端按块 bsp_audio_write，不整段进 RAM。"""
import os

SRCDIR = "build/guichu_audio"
OUTC = "assets/guichu_audio.c"
OUTH = "assets/guichu_audio_data.h"

# (C数组名, 文件名) —— 不含 test_voice 测试文件
TRACKS = [
    ("gc_audio_bgm",       "bgm.raw"),
    ("gc_audio_key",       "sfx_key.raw"),
    ("gc_audio_ok",        "sfx_ok.raw"),
    ("gc_audio_eat",       "sfx_eat.raw"),
    ("gc_audio_stuff",     "sfx_stuff.raw"),
    ("gc_audio_win",       "sfx_win.raw"),
    ("gc_audio_lose",      "sfx_lose.raw"),
    ("gc_audio_voice0",    "voice_xiaoman.raw"),
    ("gc_audio_voice1",    "voice_laji.raw"),
    ("gc_audio_voice2",    "voice_tangyin.raw"),
    ("gc_audio_voice3",    "voice_huxiao.raw"),
]


def cname_from_file(fn):
    for c, f in TRACKS:
        if f == fn:
            return c
    return None


rows = []
h_lines = [
    "// 自动生成，勿手工编辑 (tools/gen_guichu_audio_c.py)",
    "// 16kHz/16bit/mono 裸PCM，const 存 flash，播放端按块读取。",
    "#pragma once",
    "#include <stdint.h>",
    "#include <stddef.h>",
    "",
]
total = 0
for cname, fn in TRACKS:
    p = os.path.join(SRCDIR, fn)
    if not os.path.exists(p):
        raise SystemExit("缺少音频文件: " + p)
    data = open(p, "rb").read()
    total += len(data)
    rows.append((cname, data))
    h_lines.append(f"extern const uint8_t {cname}[];")
    h_lines.append(f"extern const size_t  {cname}_len;")
print(f"打包 {len(TRACKS)} 条音轨，共 {total} 字节 ({total/1024:.0f}KB)")

with open(OUTC, "w", encoding="utf-8") as f:
    f.write("// 自动生成，勿手工编辑 (tools/gen_guichu_audio_c.py)\n")
    f.write('#include "guichu_audio_data.h"\n\n')
    for cname, data in rows:
        f.write(f"const uint8_t {cname}[] = {{\n")
        # 每行 24 字节
        for i in range(0, len(data), 24):
            chunk = data[i:i+24]
            f.write("    " + ",".join(str(b) for b in chunk) + ",\n")
        f.write("};\n")
        f.write(f"const size_t {cname}_len = {len(data)};\n\n")

with open(OUTH, "w", encoding="utf-8") as f:
    f.write("\n".join(h_lines) + "\n")

print("生成", OUTC, os.path.getsize(OUTC), "字节源码")
print("生成", OUTH)
