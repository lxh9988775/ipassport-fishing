/*
 * main/main.c —— AI Passport「Don't Let the Mosquito Reach 100」独立固件
 *
 * 职责：只做"硬件按正确顺序启动"，然后直接进入Don't Let the Mosquito Reach 100应用。
 * 顺序很重要：i2c → display → lvgl → backlight → nvs → audio → battery → button → mosquito。
 *
 * 注：本分支（mosquito-game）开机即Don't Let the Mosquito Reach 100，无应用选择页。
 */
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "lvgl.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mosquito.h"        /* mosquito_app_start() / mosquito_on_key() 声明 */

static const char *TAG = "app_mosquito";

/* 按键回调（定义于 mosquito.c），仅入队，由游戏任务消费 */
void mosquito_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user);

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport —— Don't Let the Mosquito Reach 100");

    /* I2C 必须先初始化（ES8311 音频 + CW2017 电量共用总线，幂等）*/
    bsp_i2c_init();

    /* 显示 + LVGL（失败则无法继续，打印引脚后退出）*/
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "Display/LVGL init failed");
        return;
    }
    bsp_display_backlight(80);

    /* NVS（最高连击与已收录蚊子持久化）*/
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) {
        ESP_LOGW(TAG, "NVS init returned %s (ok on first boot)", esp_err_to_name(nvs_err));
    }

    /* 音频 / 电量：单项失败不阻塞 */
    if (bsp_audio_init() != ESP_OK)  ESP_LOGW(TAG, "Audio init failed");
    if (bsp_battery_init() != ESP_OK) ESP_LOGW(TAG, "Battery gauge init failed");

    /* 按键直接交给Don't Let the Mosquito Reach 100应用 */
    if (bsp_button_init(mosquito_on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "Button init failed");
        return;
    }

    /* 直接进入Don't Let the Mosquito Reach 100（mosquito_app_start 内部自建任务）*/
    mosquito_app_start();
}
