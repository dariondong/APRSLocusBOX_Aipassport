# APRSlocusBOX 应用（main 组件）。
#
# 界面与协议全部在 main/ 内实现；components/bsp 仍只放板级驱动。
# 仓库里的 demo_*.c / ui_pixel.c 是上游硬件自检页，本分支不再编入固件，
# 但仍保留在树里供 BSP 回归测试（tools/validate.sh 的 host tests 直接编译它们）。
# 界面语言：默认中文（--firmware 构建）；English-default 构建传 -D BOX_UI_LANG_EN=ON，
# 只替换文案表源文件，协议/字体/逻辑完全共用，不覆盖中文构建产物。
if(BOX_UI_LANG_EN)
    set(BOX_UI_STRINGS_SOURCE "box_ui_strings_en.c")
else()
    set(BOX_UI_STRINGS_SOURCE "box_ui_strings.c")
endif()

idf_component_register(
    SRCS "main.c"
         "box_cfg.c"
         "box_state.c"
         "box_utf8.c"
         "box_proto.c"
         "box_text.c"
         "box_ui.c"
         ${BOX_UI_STRINGS_SOURCE}
         "box_link.c"
         "box_ble.c"
         "box_store.c"
         "box_beep.c"
         "box_font_coverage.c"
    INCLUDE_DIRS "."
    REQUIRES bsp bt esp_timer nvs_flash esp_driver_usb_serial_jtag esp_hw_support
)

# 中文字形子集字体由 tools/gen_box_fonts.py 生成并入库，CI 不需要字体工具链。
target_sources(${COMPONENT_LIB} PRIVATE
    "../assets/fonts/box_font_12.c"
    "../assets/fonts/box_font_16.c"
    "../assets/fonts/box_font_20.c"
    "../assets/fonts/box_font_48.c"
)
