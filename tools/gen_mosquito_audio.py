#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_mosquito_audio.py - 把 build/mosquito_ui/audio/*.wav 转成 ESP32-C3 可编译的音频 C 数组。

16kHz / 16bit / mono，const 存 flash，按块 bsp_audio_write 播放，绝不整段进 RAM。
输出：assets/mosquito_audio.c + assets/mosquito_audio.h
"""
import os
import wave
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "mosquito_ui", "audio")
OUT_C = os.path.join(ROOT, "assets", "mosquito_audio.c")
OUT_H = os.path.join(ROOT, "assets", "mosquito_audio_data.h")
HZ = 16000

TRACKS = [
    ("mq_sfx_slap", "sfx_slap.wav"),
    ("mq_sfx_bite", "sfx_bite.wav"),
    ("mq_sfx_turn", "sfx_turn.wav"),
    ("mq_sfx_bonus", "sfx_bonus.wav"),
    ("mq_sfx_buzz", "sfx_buzz.wav"),
]


def load_mono_16k(path):
    with wave.open(path, "rb") as w:
        ch, sw, sr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if sw != 2:
        raise ValueError("只支持 16bit PCM: " + path)
    x = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if ch == 2:
        x = x.reshape(-1, 2).mean(axis=1)
    elif ch != 1:
        raise ValueError("只支持单/双声道: " + path)
    if sr != HZ:
        m = len(x) * HZ // sr
        idx = np.linspace(0, len(x) - 1, m)
        x = np.interp(idx, np.arange(len(x)), x)
    return np.clip(np.rint(x), -32768, 32767).astype("<i2")


def c_bytes(arr):
    raw = arr.tobytes()
    out = []
    for i in range(0, len(raw), 16):
        out.append("    " + ",".join(str(b) for b in raw[i:i + 16]) + ",")
    return "\n".join(out)


def main():
    parts = [
        "/* 本文件由 tools/gen_mosquito_audio.py 自动生成，请勿手改。",
        " * 源素材：build/mosquito_ui/audio 目录 WAV，16kHz 16bit mono const 存 flash。",
        " */",
        '#include "mosquito_audio_data.h"',
        "",
    ]
    hparts = [
        "/* 本文件由 tools/gen_mosquito_audio.py 自动生成，请勿手改。 */",
        "#ifndef MOSQUITO_AUDIO_DATA_H",
        "#define MOSQUITO_AUDIO_DATA_H",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]
    total = 0
    for name, fn in TRACKS:
        p = os.path.join(SRC, fn)
        if not os.path.exists(p):
            raise FileNotFoundError("音效缺失: " + p)
        arr = load_mono_16k(p)
        n = len(arr) * 2
        total += n
        parts.append("/* ---- %s (%s) %.2fs ---- */" % (name, fn, len(arr) / HZ))
        parts.append("const uint8_t %s_data[%d] = {" % (name, n))
        parts.append(c_bytes(arr))
        parts.append("};")
        parts.append("")
        hparts.append("extern const uint8_t %s_data[%d];" % (name, n))
        hparts.append("#define %s_len %d" % (name, n))
    hparts.append("")
    hparts.append("#endif")
    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write("\n".join(parts) + "\n")
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write("\n".join(hparts) + "\n")
    print("生成 %d 段音效，共 %.1f KB" % (len(TRACKS), total / 1024))
    print("输出:", OUT_C, OUT_H)


if __name__ == "__main__":
    main()
