idf_component_register(
    SRCS "spm_main.c"
         "spm.c"
         "spm_state.c"
    INCLUDE_DIRS "." ".." "../assets/spm"
    REQUIRES bsp nvs_flash lvgl freertos esp_timer
)

# lv_font_conv 生成的字体用 #ifdef LV_LVGL_H_INCLUDE_SIMPLE 选择 #include "lvgl.h"，
# 本工程 lvgl 头在 include 根目录，故定义该宏（字体重生后也不报错）。
target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)

# 《十八平米》中文子集字体：由 lv_font_conv 从思源黑体生成（tools/gen_spm_font.py）。
# 源文件 main/spm*.c 抽字，改文案后重跑 gen_spm_font.py + check_spm_font.py。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/spm_cjk_16.c"
)

# 《十八平米》美术资源（tools/gen_spm_assets.py 生成，全 Flash 常量图）：
#   空屋夜色 RGB565 背景 + 猫睁眼/闭眼 RGB565A8 两帧。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/spm/spm_assets.c"
)
