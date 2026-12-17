// guichu_audio.h - 鬼厨擂台音频播放（BGM循环 / 音效 / 对手配音）
#pragma once

// 音效种类
typedef enum {
    GC_SFX_KEY = 0,   // 按键
    GC_SFX_OK,        // 确认
    GC_SFX_EAT,       // 吃菜
    GC_SFX_STUFF,     // 撑到
    GC_SFX_WIN,       // 胜利
    GC_SFX_LOSE,      // 失败
} gc_sfx_t;

// 启动音频任务（app_main 中 bsp_audio_init 之后调用）
void guichu_audio_start(void);

// 播放一次性音效（非阻塞，入队）
void guichu_audio_sfx(gc_sfx_t sfx);

// 播放第 idx 个对手的开场白配音（0..3，非阻塞，入队）
void guichu_audio_voice(int idx);

// 开启/暂停 BGM 循环（非阻塞，入队）
void guichu_audio_bgm(bool on);

// 设置音量 0..100（立即生效）
void guichu_audio_set_volume(int percent);
