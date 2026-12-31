// mosquito_audio.h - 别让蚊子活到第100关 音频播放（蚊叫循环 / 拍蚊 / 被叮 / 轮到你）
#pragma once
#include <stdbool.h>

typedef enum {
    MQ_SFX_SLAP = 0,   // 最后一下打爆：手掌啪 + 墨滴飞溅
    MQ_SFX_BITE,       // 被叮：上扬嗡声 + 尖叮
    MQ_SFX_TURN,       // 轮到你了：双音提示
    MQ_SFX_KEY,        // 按键轻响（用短音）
    MQ_SFX_BONUS,      // 连击续香：往上一挑的清脆双音
} mq_sfx_t;

void mosquito_audio_start(void);
void mosquito_audio_sfx(mq_sfx_t sfx);
// 蚊子飞行时持续嗡嗡，停住进入作答时自动静音
void mosquito_audio_buzz(bool on);
void mosquito_audio_set_volume(int percent);
