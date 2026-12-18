// main/box_cfg.h
// APRSlocusBOX 设备配置：键表、默认值、校验与序列化。
//
// 这一层刻意不依赖 ESP-IDF / LVGL：主机测试用假存储后端直接编译它。
// 持久化通过 box_cfg_store_t 回调注入（固件里是 NVS）。
//
// 手机端 APRSLocus 的盒子设备页会把 `CFG` 回读的键值原样列出、原样编辑，
// 所以键名一旦发布就是兼容面：改名等于把用户已保存的设置弄丢，只增不改。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOX_CFG_CALL_MAX 8
#define BOX_CFG_NAME_MAX 24

// 设备端配置。字段顺序与键表无关，键表用 offset 访问。
typedef struct {
    char call[BOX_CFG_CALL_MAX];  // 呼号主体，大写字母/数字，1..7
    uint8_t ssid;                 // 0..15
    char name[BOX_CFG_NAME_MAX];  // 屏幕顶栏显示名，UTF-8，1..20 字节
    uint8_t bright;               // 背光百分比 20..100
    uint16_t dim_s;               // 无操作变暗延时秒，0 = 不变暗
    uint8_t dim_pct;              // 变暗后的背光百分比 0..40
    uint16_t sleep_s;             // USB 无数据息屏延时秒，0 = 不息屏
    uint8_t beep;                 // 提示音 0/1
    uint8_t beep_vol;             // 提示音音量 0..100
    uint8_t page_near;            // 显示「附近」页 0/1
    uint8_t page_evt;             // 显示「事件」页 0/1
    uint8_t ble;                  // 蓝牙（BLE 串口）0/1；默认开
    uint16_t radar_km;            // 雷达固定量程 km，0 = 按最远台站自动
} box_cfg_t;

typedef enum {
    BOX_CFG_OK = 0,
    BOX_CFG_UNKNOWN_KEY,  // 键名不在键表里
    BOX_CFG_BAD_VALUE,    // 值不合法（类型/范围/字符集）
} box_cfg_result_t;

// 持久化后端。load 返回 false = 该键还没存过（用默认值）；save 失败只影响掉电保持。
typedef struct {
    bool (*load)(void *ctx, const char *key, char *out, size_t out_size);
    bool (*save)(void *ctx, const char *key, const char *value);
    void *ctx;
} box_cfg_store_t;

// 填写出厂默认值。调用方负责持有 box_cfg_t 本身。
void box_cfg_defaults(box_cfg_t *cfg);

// 逐键读回：存过的键覆盖默认值，坏值保持默认。返回成功恢复的键数。
size_t box_cfg_load(box_cfg_t *cfg, const box_cfg_store_t *store);

// 把整张表写回后端；用于首次开机或恢复默认后同步。返回写入成功的键数。
size_t box_cfg_save_all(const box_cfg_t *cfg, const box_cfg_store_t *store);

// 键表访问：序列化、CFG 回读、单键保存都走这里，保证「表里有什么」只有一处真源。
size_t box_cfg_key_count(void);
const char *box_cfg_key_at(size_t index);

// 读某键的文本值（不带键名）。未知键返回 false 且 out 置空。
bool box_cfg_get(const box_cfg_t *cfg, const char *key, char *out, size_t out_size);

// 写某键。成功时 cfg 已更新（调用方负责持久化）。值按类型校验/规范化：
//   - call 会转成大写；name 会去掉首尾空白并拒绝控制字符；
//   - 数值必须完整落在范围内（`12abc` 不合法，不接受"取前缀"式宽松解析）。
box_cfg_result_t box_cfg_set(box_cfg_t *cfg, const char *key, const char *value);

// 单键持久化（仅在 box_cfg_set 返回 OK 后调用）。返回是否写入后端。
bool box_cfg_save_key(const box_cfg_t *cfg, const char *key,
                      const box_cfg_store_t *store);

// 组呼号：call 为空 -> "—"；ssid=0 -> call；否则 "call-ssid"。
void box_cfg_full_call(const box_cfg_t *cfg, char *out, size_t out_size);

// 固件版本串，写入 [boot] 与「关于」。改版本时同时改这里与 project 描述。
#define BOX_FW_VERSION "0.1.10"
