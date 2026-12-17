idf_component_register(
    SRCS "main.c"
         "guichu.c"
         "guichu_audio.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../assets"
    REQUIRES bsp nvs_flash lvgl freertos
)

# 中文子集字体：由 lv_font_conv 生成（源字体思源黑体 CN / SIL OFL 1.1）。
# 只打包屏上会用到的字，≈90 KB。改文案后跑 `python tools/gen_font.py` 重新生成。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/fishing_cjk_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/fishing_cjk_12.c"
)

# 鬼厨擂台贴图资产（由 tools/gen_guichu_assets.py 自动生成，勿手工编辑）：
# 酒馆背景 + 四对手立绘/表情 + 看板娘 + 菜/牌/徽章图标，RGB565/RGB565A8。
# 宠物/钓鱼 sprite 已按用户要求移出本分支构建以省 Flash。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/guichu_assets.c"
)

# 鬼厨擂台音频：BGM + 6音效 + 4句对手配音，16k16bit mono const 存 flash（自动生成）。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/guichu_audio.c"
)
