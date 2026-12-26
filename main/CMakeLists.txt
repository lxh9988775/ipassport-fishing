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

# 英文默认构建（mosquito-en 分支）：仅屏上文案与全屏题字英文化，玩法与坐标不变。
target_compile_definitions(${COMPONENT_LIB} PRIVATE MOSQ_LANG_EN=1)

# 英文贴图资产（由 tools/gen_mosquito_assets.py --lang en 自动生成，勿手工编辑）：
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/mosquito_assets_en.c"
)

# 别让蚊子活到第100关音频：16k16bit mono const 存 flash（由 tools/gen_mosquito_audio.py 自动生成）。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/mosquito_audio.c"
)
