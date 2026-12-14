// main/box_theme.h
// 视觉参数：石墨深色底 + 单一琥珀强调色，细线分隔、无卡片堆叠。
//
// 设计约束来自硬件：240×320 竖屏、RGB565、单 DMA 缓冲、无 PSRAM。
// 所以刻意不用阴影/渐变/大面积半透明层，只靠留白、字号层级与 1px 细线
// 撑出"高级简洁"的观感；动画只在开机淡入与 SAY 横幅出现时使用。
#pragma once

#include "lvgl.h"

// ─── 色板 ───
#define BT_BG 0x0B0C0E       // 近黑石墨
#define BT_SURFACE 0x15171B  // 略亮一档的面（横幅/浮层）
#define BT_SURFACE_2 0x1C1F24
#define BT_LINE 0x24272D     // 1px 分隔线
#define BT_TEXT 0xEFF1F3     // 主文字
#define BT_MUTED 0x8B929C    // 次要文字
#define BT_DIM 0x575E67      // 占位/未激活
#define BT_ACCENT 0xF5A524   // 琥珀：只给最重要的一个数
#define BT_ACCENT_DIM 0x6B4A12
#define BT_OK 0x3DDC97
#define BT_ERR 0xFF6B6B
#define BT_CHIP 0x23262C

// ─── 字体 ───
// Montserrat 用于数字/英文标记（LVGL 内置，按 sdkconfig.defaults 启用）；
// box_font_* 是 tools/gen_box_fonts.py 生成的中文子集字体。
LV_FONT_DECLARE(box_font_12);
LV_FONT_DECLARE(box_font_16);
LV_FONT_DECLARE(box_font_20);
LV_FONT_DECLARE(box_font_48);  // 仅数字/冒号/连字符（仪表页主倒计时）

// ─── 版面 ───
#define BT_SCREEN_W 240
#define BT_SCREEN_H 320
#define BT_MARGIN 16
#define BT_TOPBAR_H 26
#define BT_TITLE_Y 32
#define BT_BODY_Y 60
#define BT_FOOTER_LINE_Y 282
#define BT_FOOTER_Y 288

// 文本色快捷设置：所有界面文字都要显式设置颜色与字体，
// 不依赖主题默认值（本应用的样式全部就地定义，避免与 demo 视觉壳耦合）。
static inline void bt_text(lv_obj_t *label, const lv_font_t *font,
                           uint32_t color) {
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_text_color(label, lv_color_hex(color),
                                LV_PART_MAIN | LV_STATE_DEFAULT);
}

// 1px 细线（LVGL 的 line 对象在 1px 时会有半像素模糊，用 obj+bg 更干净）。
static inline lv_obj_t *bt_hline(lv_obj_t *parent, int x, int y, int width,
                                 uint32_t color) {
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, width, 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    return line;
}

// 竖向细线（选中指示条）
static inline lv_obj_t *bt_vline(lv_obj_t *parent, int x, int y, int height,
                                 uint32_t color) {
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, 2, height);
    lv_obj_set_style_bg_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    return line;
}
