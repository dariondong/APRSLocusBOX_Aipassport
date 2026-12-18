// main/box_text.h
// 字体覆盖查询 + 动态文本净化 + 屏幕数值格式化。
//
// 固件里的中文字体是手工子集（见 tools/gen_box_fonts.py）：手机推来的
// 台站备注、留言可能包含子集外的生僻字/emoji。直接交给 LVGL 会画出空白
// 或豆腐块，所以所有**动态文本**都必须先过 box_text_sanitize()：
// 非法 UTF-8、子集外码点替换成 '?'，控制字符换成空格。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 该码点是否在内嵌字体的覆盖表里。
bool box_font_has_glyph(uint32_t cp);

// 净化动态文本：返回写入的字节数（不含结尾 NUL）。
// 输出保证合法 UTF-8、无控制字符、连续空格合并为一个。
size_t box_text_sanitize(const char *text, char *out, size_t out_size);

// 数值格式化（单位与协议一致：米、度、秒）。未知值传 -1 得到 "-"。
// 返回写入字节数；out_size 不够时输出会被截断。
size_t box_text_distance(char *out, size_t out_size, int meters);
size_t box_text_bearing(char *out, size_t out_size, int degrees);
size_t box_text_age(char *out, size_t out_size, int seconds);
size_t box_text_duration(char *out, size_t out_size, int seconds);
size_t box_text_uptime(char *out, size_t out_size, uint32_t seconds);

// 本地倒计时的剩余秒数（用于仪表页「下次上报」）。
//   next_s    手机在 anchor_ms 时刻给的剩余秒；<0 = 手动（返回 -1）
//   anchor_ms 手机值到达时刻（与 now_ms 同一毫秒时基，uint32 回绕按无符号差处理）
//   now_ms    当前时刻
// 剩余值夹到 >= 0；每过 1000ms 减 1，中间由界面独立定时器刷新，手机每次给新的
// next 再重新锚定（校准）。
int box_text_countdown(int next_s, uint32_t anchor_ms, uint32_t now_ms);

// Maidenhead 网格（6 位，如 "OL72AN"），用于位置页主数字。越界输入按边界夹取。
void box_text_grid(double lat, double lon, char *out, size_t out_size);
