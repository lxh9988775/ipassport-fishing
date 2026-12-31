#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_mosquito_wav.py - 合成《灯下拍蚊》真实振翅音效（母版 WAV）。

蚊子叫的物理特征：雌蚊振翅基频 450~600 Hz，以基频 + 少量低次谐波为主，
飞行转弯时基频缓慢漂移 ±15 Hz，幅度只有很浅的抖动（~10%）；
绝不用锯齿波配深度颤音——那在小喇叭上会变成「鬼叫/警笛」。

输出：
  build/mosquito_ui/audio/sfx_buzz.wav  2.0s 无缝循环（C 端 buzz 循环播放）
  build/mosquito_ui/audio/sfx_bite.wav  短促扑翅 + 清脆「叮」
"""
import os
import wave
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "mosquito_ui", "audio")
SR = 16000


def write_wav(path, x):
    pcm = np.clip(np.rint(x * 32767.0), -32768, 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())


def periodic_noise(n, lo, hi, rng):
    """频域构造严格周期的气流噪声，保证首尾无缝。"""
    spec = np.zeros(n // 2 + 1, dtype=np.complex128)
    freqs = np.fft.rfftfreq(n, 1.0 / SR)
    k = (freqs >= lo) & (freqs <= hi)
    phase = rng.uniform(0, 2 * np.pi, size=k.sum())
    mag = rng.uniform(0.4, 1.0, size=k.sum()) / np.sqrt(k.sum())
    spec[k] = mag * np.exp(1j * phase)
    out = np.fft.irfft(spec, n=n)
    return out / (np.abs(out).max() + 1e-9)


def make_buzz():
    T = 2.0                      # 2 秒循环
    n = int(SR * T)
    t = np.arange(n) / SR
    # 基频平均 545 Hz，2s 整 1090 个周期；解析积分保证首尾相位差恰为 1090*2π
    w2, w5 = 2 * np.pi * 2 / T, 2 * np.pi * 5 / T
    phase = 2 * np.pi * (
        545.0 * t
        - 13.0 / w2 * (np.cos(w2 * t) - 1.0)
        - 6.0 / w5 * (np.cos(w5 * t + 0.7) - np.cos(0.7))
    )
    # 振翅谐波：基频为主，2/3/4 次快速衰减，绝无锯齿的高次尖刺
    tone = (np.sin(phase)
            + 0.32 * np.sin(2 * phase + 0.35)
            + 0.11 * np.sin(3 * phase + 0.9)
            + 0.035 * np.sin(4 * phase))
    rng = np.random.default_rng(20261225)
    air = periodic_noise(n, 900, 2700, rng)
    # 浅幅度起伏：模拟悬停时翅膀受力变化，深度仅 ~12%
    am = 0.88 + 0.08 * np.sin(2 * np.pi * 3 * t / T) \
              + 0.04 * np.sin(2 * np.pi * 58 * t / T)
    x = (0.82 * tone + 0.07 * air) * am * 0.075
    return x


def make_bite():
    dur = 0.34
    n = int(SR * dur)
    t = np.arange(n) / SR
    # 被叮前的一声短促扑翅：基频 480→545 Hz，谐波轻，无扫频鬼叫
    f = 480.0 + 65.0 * np.minimum(1.0, t / 0.11)
    phase = 2 * np.pi * np.cumsum(f) / SR
    buzz = (np.sin(phase) + 0.30 * np.sin(2 * phase + 0.3)
            + 0.10 * np.sin(3 * phase)) * 0.06
    env = np.where(t < 0.012, t / 0.012, 1.0) * np.exp(-np.maximum(0, t - 0.015) / 0.055)
    x = buzz * env
    # 清脆「叮」
    t0 = 0.11
    m = t >= t0
    dt = t[m] - t0
    pf = 1180.0 * np.exp(-dt / 0.13) + 920.0 * (1 - np.exp(-dt / 0.13))
    pphase = 2 * np.pi * np.cumsum(pf) / SR
    penv = np.minimum(1.0, dt / 0.004) * np.exp(-dt / 0.055)
    x[m] += 0.22 * np.sin(pphase) * penv
    return x


def make_bonus():
    """连击续香：往上一挑的清脆双音（784 Hz → 1046 Hz），0.40s。"""
    dur = 0.40
    n = int(SR * dur)
    t = np.arange(n) / SR
    x = np.zeros(n)
    for i, (f, amp) in enumerate(((784.0, 0.07), (1046.0, 0.07))):
        t0 = i * 0.07
        dt = t - t0
        m = dt >= 0
        env = np.minimum(1.0, dt[m] / 0.012) * np.exp(-dt[m] / 0.07)
        x[m] += amp * np.sin(2 * np.pi * f * dt[m]) * env
    return x


def main():
    os.makedirs(OUT, exist_ok=True)
    buzz = make_buzz()
    bite = make_bite()
    bonus = make_bonus()
    write_wav(os.path.join(OUT, "sfx_buzz.wav"), buzz)
    write_wav(os.path.join(OUT, "sfx_bite.wav"), bite)
    write_wav(os.path.join(OUT, "sfx_bonus.wav"), bonus)
    for name, x in (("sfx_buzz", buzz), ("sfx_bite", bite)):
        spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
        fr = np.fft.rfftfreq(len(x), 1 / SR)
        top = np.round(fr[np.argsort(spec)[-5:]][::-1]).astype(int)
        print("%s: %.2fs rms=%.4f peak=%.3f topHz=%s"
              % (name, len(x) / SR, np.sqrt((x * x).mean()), np.abs(x).max(), top))
    # 首尾连续性
    print("buzz loop boundary delta:", round(float(abs(buzz[0] - buzz[-1])), 5))


if __name__ == "__main__":
    main()
