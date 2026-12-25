idf_component_register(
    SRCS "main.c"
         "mosquito.c"
         "mosquito_audio.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../assets"
    REQUIRES bsp nvs_flash lvgl freertos
)

# 中文子集字体：由 lv_font_conv 生成（源字体思源黑体 CN / SIL OFL 1.1）。
# 改文案后跑 `python tools/gen_font.py` + `python tools/check_cjk_coverage.py`。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/fishing_cjk_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/fishing_cjk_12.c"
)

# 别让蚊子活到第100关贴图资产（由 tools/gen_mosquito_assets.py 自动生成，勿手工编辑）：
# 宣纸底/封面 RGB565 不透明；小蚊子/墨滴/红疙瘩/盘香燃烧帧/箭头 RGB565A8 最小包围盒。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/mosquito_assets.c"
)

# 别让蚊子活到第100关音频：16k16bit mono const 存 flash（由 tools/gen_mosquito_audio.py 自动生成）。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/mosquito_audio.c"
)
