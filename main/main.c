/*
 * main/main.c —— 《星陨 STARFALL》独立游戏固件入口
 *
 * 全新独立游戏，与电子宠物/钓鱼/猫/魔法线完全无关。
 * 启动顺序：i2c → display → backlight → nvs → button → starfall。
 * 不使用 LVGL（游戏走裸 framebuffer 直接刷屏）。
 */
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "starfall.h"

static const char *TAG = "app_starfall";

/* 按键回调：游戏用电压轮询，这里给个空实现满足初始化签名 */
static void dummy_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)btn; (void)ev; (void)user;
}

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport - STARFALL standalone game");

    bsp_i2c_init();

    if (bsp_display_init() != ESP_OK) {
        ESP_LOGE(TAG, "显示初始化失败");
        return;
    }
    bsp_display_backlight(85);

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) {
        ESP_LOGW(TAG, "NVS 初始化返回 %s（首次启动常见）", esp_err_to_name(nvs_err));
    }

    if (bsp_button_init(dummy_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败");
        return;
    }

    starfall_start();
}
