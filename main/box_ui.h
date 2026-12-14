// main/box_ui.h
// APRSlocusBOX 的 240×320 界面（LVGL 9）。
//
// 线程模型：除 box_ui_show_say / box_ui_set_battery / box_ui_set_heap /
// box_ui_refresh_cfg 之外，所有函数都要求调用方已经持有 bsp_lvgl_lock()。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "box_cfg.h"
#include "box_state.h"

typedef struct {
    void (*save_cfg)(void *ctx);    // 设置项改动后写入 NVS
    void (*apply_cfg)(void *ctx);   // 亮度/分页/提示音等立即生效
    void (*beep)(void *ctx);        // 播放一次提示音
    void *ctx;
} box_ui_hooks_t;

// 构建开机页与主界面（需要 LVGL 锁）。返回后先播开机动画，随后自动进入仪表页。
// prev_boot_stage > 0 表示上一次启动没有跑完（掉进重启循环）：开机页会显示它
// 停在哪个阶段，方便没有串口日志时定位崩溃点。
void box_ui_start(box_cfg_t *cfg, box_state_t *state,
                  const box_ui_hooks_t *hooks, uint32_t prev_boot_stage);

// 按键事件（需要 LVGL 锁）。btn/ev 取值与 bsp_button.h 的 bsp_btn_t /
// bsp_btn_ev_t 一致，这里用 int 传递以免头文件把 BSP 类型带进界面层。
void box_ui_handle_key(int btn, int event);

// 手机端通过 `CFG k=v` 改了配置后刷新界面（内部加锁）。
void box_ui_refresh_cfg(void);

// 手机 SAY：全屏顶部横幅（内部加锁，可从串口任务调用）。
void box_ui_show_say(const char *text);

// 设备电量 / 可用堆（内部加锁，可从后台任务调用）。
void box_ui_set_battery(int soc);
void box_ui_set_heap_kb(int heap_kb);
