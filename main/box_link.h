// main/box_link.h
// USB 串口链路：安装 USB-Serial-JTAG 驱动、收字节喂协议、把回行写出去。
#pragma once

#include "box_cfg.h"
#include "box_state.h"

// 启动链路。cfg_changed 在串口任务上下文被调用（手机 `CFG k=v` 成功后），
// 实现方负责把新配置落到硬件/界面；不要在这里阻塞太久。
void box_link_start(box_cfg_t *cfg, const box_cfg_store_t *store,
                    box_state_t *state,
                    void (*cfg_changed)(void *ctx, const char *key), void *ctx);
