// main/box_utf8.h
// 最小 UTF-8 工具：截断、计数、校验、码点读写。
//
// 串口协议是 UTF-8 明文行，屏幕上要按「码点」而不是「字节」裁切，
// 否则一个中文字会被切成半个、显示成乱码方块。这里只做这一件事，
// 不依赖 ESP-IDF / LVGL，主机测试直接覆盖。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOX_UTF8_INVALID 0xFFFDu

// 合法 UTF-8 序列的码点数（按首字节判断，1..4）；非法首字节返回 0。
size_t box_utf8_seq_len(uint8_t lead);

// 整串校验：拒绝超长编码、代理区码点、越界码点与截断序列。
bool box_utf8_valid(const char *text);

// 按码点截断到不超过 max_bytes 字节。dst 总是 NUL 结尾。
void box_utf8_truncate(const char *text, size_t max_bytes, char *dst,
                       size_t dst_size);

// 码点数量；非法字节计入 invalid（可为 NULL）。
size_t box_utf8_count(const char *text, size_t *invalid);

// 解码一个码点，返回消耗的字节数。非法序列返回 1 且 *cp = BOX_UTF8_INVALID。
size_t box_utf8_decode(const char *text, uint32_t *cp);

// 编码一个码点，返回写入字节数；0 = 缓冲区放不下。
size_t box_utf8_encode(uint32_t cp, char *dst, size_t dst_size);
