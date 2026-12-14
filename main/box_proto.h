// main/box_proto.h
// APRSlocusBOX 串口行协议（设备侧）：解析手机命令、回配置/事件行。
//
// 协议来自手机端 APRSLocus 的 lib/box.dart；这里是它的设备侧对应实现。
// 纯 C，不依赖 ESP-IDF / LVGL：
//   * 输入：box_proto_feed() 喂字节流（\n 或 \r 断行）；
//   * 输出：box_proto_io_t.write 回一行（不含 \n，由传输层补）。
// 主机测试因此可以直接喂字节、抓输出行。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "box_cfg.h"
#include "box_state.h"

// 发送单行上限：协议建议 ≤159 字节（盒子固件串口缓冲上限）。
#define BOX_TX_LINE_MAX 159
// 接收单行上限：协议建议 159，客户端按 512 保护；这里留一点余量给中文备注。
#define BOX_RX_LINE_MAX 192

typedef struct {
    // 回一行（不含换行符）。实现负责加 \n 并写串口。
    void (*write)(void *ctx, const char *line);
    // 配置项被成功修改（固件据此应用亮度/分页/提示音等）。
    void (*cfg_changed)(void *ctx, const char *key);
    // 手机要求 SAY 一行字（界面横幅）。
    void (*say)(void *ctx, const char *text);
    // 手机要求重启（固件排定一个延迟后 esp_restart）。
    void (*reboot)(void *ctx);
    // CLEAR：手机要求清空台站列表（状态层已清，固件可顺带刷新界面）。
    void (*clear)(void *ctx);
    // 手机要求自检（固件可补充自己的检查日志）。
    void (*self_test)(void *ctx);
    // 收到新的未读数（提示音）。
    void (*beep)(void *ctx);
    void *ctx;
} box_proto_io_t;

typedef struct {
    box_cfg_t *cfg;
    const box_cfg_store_t *store;
    box_state_t *state;
    box_proto_io_t io;
    uint32_t now_ms;   // 由传输层在每次 feed 前更新
    uint32_t dropped_long;  // 超长被丢弃的行数（排查用）
    char line[BOX_RX_LINE_MAX + 1];
    size_t len;
    bool overflow;
} box_proto_t;

void box_proto_init(box_proto_t *proto, box_cfg_t *cfg,
                    const box_cfg_store_t *store, box_state_t *state);

void box_proto_set_io(box_proto_t *proto, const box_proto_io_t *io);

// 更新协议层时钟（事件时间戳用）。传输层每次读取到数据前调用。
void box_proto_set_now(box_proto_t *proto, uint32_t now_ms);

// 喂入串口字节。遇到 \n 或 \r 断行，空行忽略，超长行整行丢弃。
void box_proto_feed(box_proto_t *proto, const uint8_t *data, size_t size);

// 处理一整行（不含行尾）。测试可直接调用，不必造字节流。
void box_proto_handle_line(box_proto_t *proto, const char *line);

// USB 主机连上时发一次开机横幅（手机端会把它记进日志）。
void box_proto_emit_boot(box_proto_t *proto);
