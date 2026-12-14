// main/box_store.h
// NVS 持久化：把 box_cfg_t 的每个键存成一个字符串。
//
// 为什么存字符串而不是二进制结构：键表以后只增不改，字符串值让旧固件
// 读不懂的新键自然保持默认，不需要版本迁移；手机端回读的也是同一份文本。
#pragma once

#include "box_cfg.h"
#include "esp_err.h"

// 初始化 NVS 并打开 APRSlocusBOX 命名空间。失败返回错误，调用方应继续用默认值跑。
esp_err_t box_store_init(box_cfg_store_t *store);
