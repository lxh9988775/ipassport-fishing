# 《星陨 STARFALL》独立游戏固件 —— 不依赖 LVGL / 中文字库 / 旧项目 sprite。
# 渲染走裸 framebuffer，自带 5x7 点阵英文字库，HUD 全英文数字。
idf_component_register(
    SRCS "main.c"
         "starfall.c"
    INCLUDE_DIRS "."
    REQUIRES bsp nvs_flash freertos esp_timer esp_lcd
)
