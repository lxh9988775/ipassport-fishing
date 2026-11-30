/* spm_main.c — 《十八平米》固件入口
 * 只做硬件按正确顺序启动，然后进入《十八平米》应用。
 * 顺序（与其余各线一致，顺序很重要）：
 *   i2c → display → lvgl → backlight → nvs → audio → battery → button → spm。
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

static const char *TAG = "app_spm";

void spm_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user);
void spm_app_start(void);

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport —— 十八平米");

    bsp_i2c_init();

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败");
        return;
    }
    bsp_display_backlight(80);

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) ESP_LOGW(TAG, "NVS 初始化返回 %s", esp_err_to_name(nvs_err));

    if (bsp_audio_init() != ESP_OK)   ESP_LOGW(TAG, "音频初始化失败");
    if (bsp_battery_init() != ESP_OK) ESP_LOGW(TAG, "电量计初始化失败");

    if (bsp_button_init(spm_on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败");
        return;
    }

    spm_app_start();
}
