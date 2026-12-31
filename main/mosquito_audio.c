/*
 * mosquito_audio.c - 别让蚊子活到第100关 音频播放
 * ESP32-C3 无 PSRAM：音轨 const 存 flash，按块 bsp_audio_write，绝不整段进 RAM。
 * 单任务 + 命令队列：优先处理一次性音效，空闲时续播蚊叫下一块。
 *   飞行演示时 buzz=true 循环嗡嗡；蚊子停住进入作答时 buzz=false 立即静音。
 */
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "bsp_audio.h"
#include "mosquito_audio.h"
#include "mosquito_audio_data.h"

static const char *TAG = "mq_audio";

typedef enum { CMD_SFX, CMD_BUZZ_ON, CMD_BUZZ_OFF, CMD_VOL } cmd_type_t;
typedef struct { cmd_type_t type; int arg; } audio_cmd_t;

static QueueHandle_t s_q = NULL;
static bool s_buzz_on = false;
static int s_volume = 70;
static size_t s_buzz_pos = 0;
#define AUDIO_CHUNK 4096
static uint8_t s_buf[AUDIO_CHUNK];   /* 全局缓冲，栈上不留大块 */

static const uint8_t *sfx_ptr(int s) {
    switch (s) {
        case MQ_SFX_SLAP: return mq_sfx_slap_data;
        case MQ_SFX_BITE: return mq_sfx_bite_data;
        case MQ_SFX_TURN: return mq_sfx_turn_data;
        case MQ_SFX_KEY:  return mq_sfx_turn_data;
        case MQ_SFX_BONUS: return mq_sfx_bonus_data;
        default:          return mq_sfx_turn_data;
    }
}
static size_t sfx_len(int s) {
    switch (s) {
        case MQ_SFX_SLAP: return mq_sfx_slap_len;
        case MQ_SFX_BITE: return mq_sfx_bite_len;
        case MQ_SFX_TURN: return mq_sfx_turn_len;
        case MQ_SFX_KEY:  return 1800;   /* 截取前 56ms 作轻点声 */
        case MQ_SFX_BONUS: return mq_sfx_bonus_len;
        default:          return mq_sfx_turn_len;
    }
}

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

static void buzz_step(void) {
    if (s_buzz_pos >= mq_sfx_buzz_len) s_buzz_pos = 0;
    size_t n = mq_sfx_buzz_len - s_buzz_pos;
    if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
    if (n & 1) n--;
    memcpy(s_buf, mq_sfx_buzz_data + s_buzz_pos, n);
    bsp_audio_write(s_buf, n);
    s_buzz_pos += n;
}

static void audio_task(void *arg) {
    (void)arg;
    bsp_audio_set_format(16000, 16, 1);
    bsp_audio_set_volume((uint8_t)s_volume);
    audio_cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_q, &cmd, 0) == pdTRUE) {
            switch (cmd.type) {
                case CMD_VOL:      s_volume = cmd.arg; bsp_audio_set_volume((uint8_t)s_volume); break;
                case CMD_BUZZ_ON:  s_buzz_on = true; s_buzz_pos = 0; break;
                case CMD_BUZZ_OFF: s_buzz_on = false; break;
                case CMD_SFX:      play_track(sfx_ptr(cmd.arg), sfx_len(cmd.arg)); break;
                default: break;
            }
        } else if (s_buzz_on) {
            buzz_step();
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

void mosquito_audio_start(void) {
    if (s_q) return;
    s_q = xQueueCreate(16, sizeof(audio_cmd_t));
    if (!s_q) { ESP_LOGE(TAG, "queue create failed"); return; }
    xTaskCreate(audio_task, "mq_audio", 6144, NULL, 3, NULL);
}
void mosquito_audio_sfx(mq_sfx_t sfx)        { post(CMD_SFX, (int)sfx); }
void mosquito_audio_buzz(bool on)            { post(on ? CMD_BUZZ_ON : CMD_BUZZ_OFF, 0); }
void mosquito_audio_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    post(CMD_VOL, percent);
}
