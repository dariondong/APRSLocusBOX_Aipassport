// main/box_ble.h
// BLE 串口（NimBLE 外设，Nordic UART Service）：手机 APRSlocus 的无线盒子链路。
//
// 服务/特征：
//   Service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E
//   RX（手机写）6E400002-...    TX（通知）6E400003-...
// 广播名 "APRSlocusBOX"；扫描响应里带 128-bit 服务 UUID。
// 行协议与 USB 完全一致，由 box_link.c 统一解析/回写。
#pragma once

#include <stdbool.h>
#include <stdint.h>

// 启动 BLE 外设（NimBLE + GATT 服务 + 广播）。失败只记日志，不影响 USB。
void box_ble_start(void);

// 当前是否已连接并订阅通知。
bool box_ble_connected(void);

// 回写一行协议文本（由 box_link 的回复路由调用）：自动补 \n 并按 MTU 分片通知。
void box_ble_send_line(const char *line);
