// main/box_diag.h
// 启动阶段诊断：把当前初始化阶段写入 RTC 保留内存，异常复位后由开机页显示，
// 便于在没有串口日志时定位崩溃点。
#pragma once

#include <stdint.h>

void box_diag_stage(uint32_t stage);
