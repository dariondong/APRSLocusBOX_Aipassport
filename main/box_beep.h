// main/box_beep.h
// 一条短提示音（收到新消息时）。异步：界面/串口任务只投递请求，不阻塞。
#pragma once

#include <stdint.h>

void box_beep_init(uint8_t volume);
void box_beep_set_volume(uint8_t volume);
void box_beep_request(void);
