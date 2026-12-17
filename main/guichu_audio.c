/*
 * guichu_audio.c - 鬼厨擂台音频播放
 * ESP32-C3 无 PSRAM：音轨 const 存 flash，按块 bsp_audio_write，绝不整段进 RAM。
 * 单任务 + 命令队列：优先处理音效/配音(整条插播)，空闲时续播 BGM 下一块。
 *   音效延迟 <= 一个 BGM 块(~0.13s)，不会有两任务抢写。
 */
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "bsp_audio.h"
#include "guichu_audio.h"
#include "guichu_audio_data.h"

static const char *TAG = "gc_audio";

typedef enum { CMD_SFX, CMD_VOICE, CMD_BGM_ON, CMD_BGM_OFF, CMD_VOL } cmd_type_t;
typedef struct { cmd_type_t type; int arg; } audio_cmd_t;

static QueueHandle_t s_q = NULL;
static bool s_bgm_on = false;
static int s_volume = 70;
static size_t s_bgm_pos = 0;
#define AUDIO_CHUNK 4096
static uint8_t s_buf[AUDIO_CHUNK];   // 全局缓冲，栈上不留大块

static const uint8_t *sfx_ptr(int s) {
    switch (s) {
        case 0:  return gc_audio_key;
        case 1:  return gc_audio_ok;
        case 2:  return gc_audio_eat;
        case 3:  return gc_audio_stuff;
        case 4:  return gc_audio_win;
        case 5:  return gc_audio_lose;
        default: return gc_audio_key;
    }
}
static size_t sfx_len(int s) {
    switch (s) {
        case 0:  return gc_audio_key_len;
        case 1:  return gc_audio_ok_len;
        case 2:  return gc_audio_eat_len;
        case 3:  return gc_audio_stuff_len;
        case 4:  return gc_audio_win_len;
        case 5:  return gc_audio_lose_len;
        default: return gc_audio_key_len;
    }
}
static const uint8_t *voice_ptr(int i) {
    switch (i) {
        case 0:  return gc_audio_voice0;
        case 1:  return gc_audio_voice1;
        case 2:  return gc_audio_voice2;
        case 3:  return gc_audio_voice3;
        default: return gc_audio_voice0;
    }
}
static size_t voice_len(int i) {
    switch (i) {
        case 0:  return gc_audio_voice0_len;
        case 1:  return gc_audio_voice1_len;
        case 2:  return gc_audio_voice2_len;
        case 3:  return gc_audio_voice3_len;
        default: return gc_audio_voice0_len;
    }
}

/* 整条播放短音轨（音效/配音），按块写 */
static void play_track(const uint8_t *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
        memcpy(s_buf, data + off, n);
        bsp_audio_write(s_buf, n);
        off += n;
    }
}

/* 播 BGM 的下一块，到尾循环 */
static void bgm_step(void) {
    if (s_bgm_pos >= gc_audio_bgm_len) s_bgm_pos = 0;
    size_t n = gc_audio_bgm_len - s_bgm_pos;
    if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
    // 对齐到偶数字节(16bit样本)
    if (n & 1) n--;
    memcpy(s_buf, gc_audio_bgm + s_bgm_pos, n);
    bsp_audio_write(s_buf, n);
    s_bgm_pos += n;
}

static void audio_task(void *arg) {
    (void)arg;
    bsp_audio_set_format(16000, 16, 1);
    bsp_audio_set_volume((uint8_t)s_volume);
    audio_cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_q, &cmd, 0) == pdTRUE) {
            switch (cmd.type) {
                case CMD_VOL:     s_volume = cmd.arg; bsp_audio_set_volume((uint8_t)s_volume); break;
                case CMD_BGM_ON:  s_bgm_on = true; s_bgm_pos = 0; break;
                case CMD_BGM_OFF: s_bgm_on = false; break;
                case CMD_SFX:     play_track(sfx_ptr(cmd.arg), sfx_len(cmd.arg)); break;
                case CMD_VOICE:   play_track(voice_ptr(cmd.arg), voice_len(cmd.arg)); break;
                default: break;
            }
        } else if (s_bgm_on) {
            bgm_step();
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

static void post(cmd_type_t t, int arg) {
    if (!s_q) return;
    audio_cmd_t c = { t, arg };
    xQueueSend(s_q, &c, 0);
}

void guichu_audio_start(void) {
    if (s_q) return;
    s_q = xQueueCreate(16, sizeof(audio_cmd_t));
    if (!s_q) { ESP_LOGE(TAG, "queue create failed"); return; }
    xTaskCreate(audio_task, "gc_audio", 6144, NULL, 3, NULL);
}
void guichu_audio_sfx(gc_sfx_t sfx)         { post(CMD_SFX, (int)sfx); }
void guichu_audio_voice(int idx)            { post(CMD_VOICE, idx); }
void guichu_audio_bgm(bool on)              { post(on ? CMD_BGM_ON : CMD_BGM_OFF, 0); }
void guichu_audio_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    post(CMD_VOL, percent);
}
