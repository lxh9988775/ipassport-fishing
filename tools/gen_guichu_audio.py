# -*- coding: utf-8 -*-
"""
生成鬼厨擂台音频素材：BGM(chiptune循环) + 音效(按键/吃菜/撑到/胜/负)。
输出 16kHz/16bit/单声道 裸PCM (.raw)，供 gen_guichu_audio_c.py 打包成 C 数组。
配音由 edge-tts 单独生成(gen_guichu_voice.py)。

设计约束：
- 16kHz 16bit mono，与 ES8311 数据通路一致(bsp_audio 默认)。
- BGM 约 20 秒循环，平方波主旋律 + 三角波低音 + 噪声打击，诡异欢快酒馆风。
- 音效短促(<0.5s)，程序合成，避免占 Flash。
- 所有波形幅度留余量，避免削波爆音。
"""
import os
import math
import numpy as np

SR = 16000
OUT = "build/guichu_audio"
os.makedirs(OUT, exist_ok=True)


def save_raw(name, samples):
    """samples: float array -1..1 -> int16 little-endian raw"""
    a = np.clip(samples, -1.0, 1.0)
    pcm = (a * 32000).astype("<i2")
    pcm.tofile(os.path.join(OUT, name))
    print(f"  {name}: {len(pcm)} samples = {len(pcm)/SR:.2f}s = {len(pcm)*2} bytes")


def envelope(n, attack=0.01, release=0.1, sr=SR):
    """ADSR简化包络：淡入attack + 淡出release"""
    e = np.ones(n, dtype=np.float32)
    a = int(n * attack); r = int(n * release)
    if a > 0: e[:a] = np.linspace(0, 1, a)
    if r > 0: e[-r:] = np.linspace(1, 0, r)
    return e


def note(freq, dur, wave="square", vol=0.5):
    n = int(dur * SR)
    t = np.arange(n, dtype=np.float32) / SR
    if wave == "square":
        # 带谐波的方波，比纯方波柔和
        s = np.sign(np.sin(2 * math.pi * freq * t)) * 0.6 + np.sin(2 * math.pi * freq * t) * 0.4
    elif wave == "triangle":
        s = 2.0 / math.pi * np.arcsin(np.sin(2 * math.pi * freq * t))
    elif wave == "sine":
        s = np.sin(2 * math.pi * freq * t)
    else:
        s = np.sin(2 * math.pi * freq * t)
    return s * vol * envelope(n, 0.008, 0.06)


def rest(dur):
    return np.zeros(int(dur * SR), dtype=np.float32)


# 音名->频率 (A4=440)
def f(name):
    names = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6,
             "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}
    nt = name[:-1]; octv = int(name[-1])
    midi = (octv + 1) * 12 + names[nt]
    return 440.0 * (2 ** ((midi - 69) / 12.0))


def make_bgm():
    """诡异欢快酒馆圆舞曲：3/4拍，小调，主旋律+低音+木鱼节奏。"""
    bpm = 132
    beat = 60.0 / bpm
    # 两小节主题 x4 变奏，约 20 秒
    # A小调进行: Am - Dm - E7 - Am
    melody = [
        # (音, 拍数) 3/4 per bar
        ("A4",0.5),("C5",0.5),("E5",0.5), ("D5",0.5),("C5",0.5),("B4",0.5),
        ("A4",0.5),("C5",0.5),("E5",0.5), ("G5",0.75),("E5",0.75),("F5",0.5),
        ("D5",0.5),("F5",0.5),("A5",0.5), ("G5",0.5),("F5",0.5),("E5",0.5),
        ("D5",0.5),("E5",0.5),("F5",0.5), ("E5",0.75),("C5",0.75),("B4",0.5),
    ]
    bass = ["A2","D3","E3","A2","D3","E3","A2","D3","E3","A2","E3","A2"]
    out = []
    tpos = 0.0
    # 主旋律
    for nt, beats in melody:
        out.append(note(f(nt), beats * beat * 0.92, "square", 0.22))
        out.append(rest(beats * beat * 0.08))
    # 低音：每拍一个
    bar_len = 3 * beat
    bass_track = np.zeros(int(len(melody) * beat * 0.5 * SR) + SR, dtype=np.float32)
    for i, nt in enumerate(bass):
        start = int(i * bar_len * SR)
        seg = note(f(nt), bar_len * 0.8, "triangle", 0.3)
        end = min(start + len(seg), len(bass_track))
        if start < len(bass_track):
            bass_track[start:end] += seg[:end - start]
    # 节奏"哒"：每小节第一拍轻噪声
    perc = np.zeros_like(bass_track)
    for i in range(len(bass) + 4):
        start = int(i * bar_len * SR)
        n = int(0.05 * SR)
        click = (np.random.rand(n).astype(np.float32) * 2 - 1) * envelope(n, 0.0, 0.9) * 0.12
        end = min(start + n, len(perc))
        if start < len(perc):
            perc[start:end] += click[:end - start]
    mel = np.concatenate(out) if out else np.zeros(1, dtype=np.float32)
    L = max(len(mel), len(bass_track), len(perc))
    mel = np.pad(mel, (0, L - len(mel)))
    mix = mel + bass_track[:L] + perc[:L]
    # 循环点淡入淡出，避免爆音
    mix = mix * envelope(len(mix), 0.005, 0.02)
    save_raw("bgm.raw", mix)


def make_sfx():
    """功能音效：短促、辨识度高。"""
    # 按键：短促木鱼"嗒"
    n = int(0.06 * SR); t = np.arange(n) / SR
    click = (np.sin(2*math.pi*1200*t) * np.exp(-t*60)) * 0.4
    save_raw("sfx_key.raw", click)

    # 确认：上行两音
    s = np.concatenate([note(f("E5"), 0.08, "square", 0.35), note(f("A5"), 0.12, "square", 0.35)])
    save_raw("sfx_ok.raw", s)

    # 吃菜：短促"咕咚"下滑音
    n = int(0.22 * SR); t = np.arange(n) / SR
    fr = 500 - 300 * (t / (n/SR))
    gulp = np.sin(2*math.pi*np.cumsum(fr)/SR) * envelope(n, 0.01, 0.3) * 0.4
    save_raw("sfx_eat.raw", gulp)

    # 撑到：警报"嘟嘟"两声
    s = np.concatenate([
        note(f("C6"), 0.12, "square", 0.3), rest(0.05),
        note(f("C6"), 0.12, "square", 0.3),
    ])
    save_raw("sfx_stuff.raw", s)

    # 胜利：上行琶音
    s = np.concatenate([note(f(x), 0.13, "square", 0.32) for x in ["C5","E5","G5","C6"]])
    save_raw("sfx_win.raw", s)

    # 失败：下行
    s = np.concatenate([note(f(x), 0.16, "triangle", 0.35) for x in ["G4","E4","C4"]])
    save_raw("sfx_lose.raw", s)


if __name__ == "__main__":
    np.random.seed(20261217)
    print("生成 BGM 与音效 16k/16bit/mono 裸PCM ->", OUT)
    make_bgm()
    make_sfx()
    print("完成")
