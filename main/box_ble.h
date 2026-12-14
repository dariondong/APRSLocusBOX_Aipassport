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

typedef enum {
    BOX_BLE_OFF = 0,      // 关闭（配置 ble=0 或运行时关闭）
    BOX_BLE_STARTING,     // 初始化中
    BOX_BLE_ADVERTISING,  // 广播中，等待手机连接
    BOX_BLE_CONNECTED,    // 已连接
    BOX_BLE_FAILED,       // 初始化/广播失败（阶段号见 box_ble_fail_stage）
    BOX_BLE_SKIPPED,      // 上次启动停在 BLE 阶段，本次启动安全模式跳过
} box_ble_state_t;

// 启动 BLE（幂等；失败后可在设置页重试）。失败只记日志，不影响 USB/界面。
void box_ble_start(void);
// 运行时开关：false = 停广播并断开；true = 重新启动/广播。
void box_ble_set_enabled(bool enabled);
// 开机时由 main 调用：本次因上次崩溃跳过了 BLE。
void box_ble_mark_skipped(uint32_t stage);

box_ble_state_t box_ble_state(void);
uint32_t box_ble_fail_stage(void);
// 失败时的 NimBLE/ESP 错误码（0 = 无或未记录），设置页显示为 "失败 阶段/错误码"。
int box_ble_fail_rc(void);
bool box_ble_connected(void);

// 回写一行协议文本（由 box_link 的回复路由调用）：自动补 \n 并按 MTU 分片通知。
void box_ble_send_line(const char *line);
