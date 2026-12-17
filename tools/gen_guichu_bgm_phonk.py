# -*- coding: utf-8 -*-
"""
模仿参考视频音乐画像的原创 BGM（无侵权）：
  画像 = BPM124 / C#小调 / 暗黑电子Phonk / 重低音主导 / 密集hihat / 4踩kick
  做法 = 只借鉴通用的节奏型、BPM、调性 + 全部原创旋律与合成音色，零采样原曲。
  输出 = 16kHz/16bit/mono 裸PCM + WAV(试听，含2遍循环演示无缝性)。
  无缝 = 整小节对齐，所有声音在小节内起落，末尾留衰减尾，循环点无click。
"""
import os, math, wave
import numpy as np
from scipy.signal import lfilter, butter, sosfilt

SR = 16000
OUT = "build/guichu_audio_v2"
os.makedirs(OUT, exist_ok=True)
BPM = 124.0
BEAT = 60.0 / BPM          # 0.48387s
BAR = 4 * BEAT
BARS = 16
TOTAL = BARS * BAR         # ~30.97s
N = int(round(TOTAL * SR))

def f(midi):
    return 440.0 * 2 ** ((midi - 69) / 12.0)

def env_ad(n, atk=0.004, dec=0.9):
    t = np.arange(n) / SR
    e = np.minimum(1.0, t / atk) * np.exp(-t / (dec * (n / SR)))
    return e.astype(np.float32)

def add(buf, sig, start_s):
    i = int(round(start_s * SR))
    if i >= len(buf) or len(sig) == 0: return
    j = min(len(buf), i + len(sig))
    buf[i:j] += sig[:j - i].astype(np.float32)

# ---------- 音色（全部原创合成，非采样）----------
def kick(vol=0.95):
    """808底鼓：正弦pitch sweep + click，sub能量足"""
    n = int(0.38 * SR); t = np.arange(n) / SR
    fr = 48 + 130 * np.exp(-t / 0.010)
    ph = 2 * np.pi * np.cumsum(fr) / SR
    s = np.sin(ph) * np.exp(-t / 0.16)
    s += np.random.randn(n) * np.exp(-t / 0.0015) * 0.12
    return (s * vol).astype(np.float32)

def bass808(midi, dur, vol=0.6):
    """808低音：pitch drop + tanh饱和，厚实暗黑"""
    n = int(dur * SR); t = np.arange(n) / SR
    fr = f(midi)
    pdrop = 1 + 1.1 * np.exp(-t / 0.025)
    ph = 2 * np.pi * fr * np.cumsum(pdrop) / SR
    s = np.sin(ph)
    s = np.tanh(s * 2.2) / np.tanh(2.2)
    a = np.minimum(1.0, t / 0.006) * np.exp(-t / (dur * 0.85))
    # 尾部归零，保证循环点干净
    a *= np.minimum(1.0, (dur - t) / 0.05)
    return (s * a * vol).astype(np.float32)

def hat(vol=0.16, open_=False):
    """hihat：高通噪声短衰减"""
    d = 0.09 if open_ else 0.028
    n = int(d * SR)
    noise = np.random.randn(n).astype(np.float32)
    hp = np.diff(np.concatenate([[0.0], noise]))
    a = np.exp(-np.arange(n) / SR / (0.018 if not open_ else 0.06))
    return (hp * a * vol).astype(np.float32)

def clap(vol=0.42):
    """掌声：3个错开噪声脉冲 + 高通"""
    n = int(0.22 * SR)
    s = np.zeros(n, dtype=np.float32)
    for d in (0.0, 0.009, 0.019):
        i = int(d * SR)
        s[i:] += np.random.randn(n - i).astype(np.float32) * np.exp(-np.arange(n - i) / SR / 0.011)
    hp = np.diff(np.concatenate([[0.0], s]))
    return (hp * vol * 0.55).astype(np.float32)

def saw(midi, dur, vol=0.16, cutoff=1600, res=0.0):
    """锯齿riff：一阶低通，暗黑但不刺"""
    n = int(dur * SR); t = np.arange(n) / SR
    fr = f(midi)
    ph = (fr * t) % 1.0
    s = (2 * ph - 1).astype(np.float32)
    alpha = 1.0 / (1.0 + 2 * np.pi * cutoff / SR)
    y = lfilter([alpha], [1, -(1 - alpha)], s).astype(np.float32)
    a = np.minimum(1.0, t / 0.004) * np.minimum(1.0, (dur - t) / 0.04)
    return (y * a * vol).astype(np.float32)

def pad(midis, dur, vol=0.07):
    """和弦铺底：失谐锯齿 + 低通，慢起慢落"""
    n = int(dur * SR); t = np.arange(n) / SR
    s = np.zeros(n, dtype=np.float32)
    for i, m in enumerate(midis):
        fr = f(m)
        s += np.sin(2 * np.pi * fr * t + i * 1.3) * 0.6 + np.sin(2 * np.pi * fr * 1.005 * t) * 0.4
    s /= len(midis)
    a = np.minimum(1.0, t / 0.25) * np.minimum(1.0, (dur - t) / 0.35)
    a = np.maximum(a, 0)
    return (s * a * vol).astype(np.float32)

# ---------- 编曲：C#小调原创 ----------
# 和弦进行（4小节一循环 x4）；数字为MIDI，C#1=37 C#2=49 C#3=61 C#4=73
PROG = [
    (37, [61, 64, 68]),   # C#m
    (33, [57, 61, 64]),   # A
    (35, [59, 63, 66]),   # B
    (30, [54, 57, 61]),   # F#m
]
# 原创 riff：每小节 8 个八分音符 (音高MIDI, 休止用None)
RIFF = [
    [73, None, 76, 73, 78, None, 76, 73],
    [73, None, 71, 73, 76, None, 73, 71],
    [71, None, 74, 71, 78, None, 74, 71],
    [69, None, 73, 69, 76, None, 73, 69],
]
RIFF2 = [
    [73, 76, None, 78, 76, 73, None, 71],
    [73, 71, None, 73, 76, None, 78, 76],
    [71, 74, None, 78, 74, 71, None, 69],
    [69, 73, None, 76, 73, 69, None, 66],
]

buf = np.zeros(N, dtype=np.float32)
np.random.seed(124)  # 固定种子，噪声可复现

for bar in range(BARS):
    t0 = bar * BAR
    root, chord = PROG[bar % 4]
    # pad 铺底（整小节）
    add(buf, pad(chord, BAR * 0.98, 0.075), t0)
    # 低音 808：每拍根音 + 切分
    for b in range(4):
        add(buf, bass808(root, BEAT * 0.9, 0.62), t0 + b * BEAT)
    add(buf, bass808(root + 12, BEAT * 0.5, 0.28), t0 + 2.5 * BEAT)
    # kick：四踩（每拍）+ 第4拍后半切分
    for b in range(4):
        add(buf, kick(0.9), t0 + b * BEAT)
    add(buf, kick(0.55), t0 + 3.5 * BEAT)
    # clap：2、4拍
    add(buf, clap(0.4), t0 + 1 * BEAT)
    add(buf, clap(0.4), t0 + 3 * BEAT)
    # hihat：16分音符，强弱交替 + swing
    for e in range(8):
        st = t0 + e * (BEAT / 2)
        if e % 2 == 1: st += 0.012  # swing 微拖
        add(buf, hat(0.13 if e % 2 == 0 else 0.075, False), st)
    # riff：八分音符（前8小节用RIFF，后8用RIFF2变奏）
    seq = RIFF[bar % 4] if bar < 8 else RIFF2[bar % 4]
    for e, m in enumerate(seq):
        if m is not None:
            add(buf, saw(m, BEAT / 2 * 0.9, 0.14, cutoff=1400), t0 + e * (BEAT / 2))

# 循环点：末尾 60ms 淡出（所有音符本就小节内收尾，这里兜底消click）
tail = int(0.06 * SR)
buf[-tail:] *= np.linspace(1, 0, tail)

# 归一 + 保留低频动态（轻压缩感）
peak = np.max(np.abs(buf))
buf = buf * (0.86 / peak)
x = np.clip(buf, -1, 1)

# ---- 保存 ----
pcm = (x * 30000).astype('<i2')
pcm.tofile(os.path.join(OUT, "bgm_phonk.raw"))

with wave.open(os.path.join(OUT, "bgm_phonk.wav"), "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())

# 循环演示：拼两遍，让人耳验证无缝
loop2 = np.concatenate([x, x])
pcm2 = (loop2 * 30000).astype('<i2')
with wave.open(os.path.join(OUT, "bgm_phonk_loop2.wav"), "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm2.tobytes())

# 质量自检
rms = np.sqrt((x * x).mean()); pk = np.abs(x).max()
print(f"bgm_phonk: {len(pcm)/SR:.2f}s (16小节@{BPM}BPM) RMS={rms:.3f} peak={pk:.3f} clip={(np.abs(x)>=0.999).sum()}")
print("  raw/wav/loop2 已生成于", OUT)
