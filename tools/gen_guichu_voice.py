# -*- coding: utf-8 -*-
"""生成4个对手的中文开场白配音(edge-tts)->16k16bit mono裸PCM。
台词调皮挑衅版，音色各异以区分对手。联网生成，较慢。"""
import os
import asyncio
import subprocess
import edge_tts

OUT = "build/guichu_audio"
FF = r"C:\Users\8605464\AppData\Local\Programs\Python\Python314\Lib\site-packages\imageio_ffmpeg\binaries\ffmpeg-win-x86_64-v7.1.exe"

# 依次为 小满/辣姬/汤音/狐咲，音色区分
VOICES = [
    ("voice_xiaoman", "来呀，看谁先撑倒！", "zh-CN-XiaoxiaoNeural",    "+12%"),   # 小满：清脆少女
    ("voice_laji",    "辣到你冒火！",       "zh-CN-XiaoyiNeural",      "+25%"),   # 辣姬：火辣高亢
    ("voice_tangyin", "喝口汤，慢慢撑～",   "zh-CN-liaoning-XiaobeiNeural", "+0%"), # 汤音：东北慵懒
    ("voice_huxiao",  "狐狐要赢啦～",       "zh-CN-XiaoxiaoNeural",    "+35%"),   # 狐咲：娇俏提高
]

async def gen_one(name, text, voice, rate):
    mp3 = os.path.join(OUT, name + ".mp3")
    raw = os.path.join(OUT, name + ".raw")
    c = edge_tts.Communicate(text, voice, rate=rate)
    await c.save(mp3)
    # mp3 -> 16k mono s16le raw
    subprocess.run([FF, "-y", "-i", mp3, "-ar", "16000", "-ac", "1",
                    "-acodec", "pcm_s16le", "-f", "s16le", raw],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    size = os.path.getsize(raw)
    print(f"{name}: {size} bytes = {size/2/16000:.2f}s  text={text}", flush=True)

async def main():
    os.makedirs(OUT, exist_ok=True)
    for v in VOICES:
        await gen_one(*v)
    print("ALL VOICES DONE", flush=True)

if __name__ == "__main__":
    asyncio.run(main())
