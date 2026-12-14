// main/box_link.c
// USB-Serial-JTAG 上的 APRSlocusBOX 行协议链路。
//
// 三个必须在真机上才暴露的约束（来自社区已验证的踩坑记录）：
//   1) 驱动不能装在 app_main 第一行：此时串口控制台 VFS 还没建好，装完会
//      完全没有输出、只能重刷。要等应用初始化完成、命令任务启动之前再装。
//   2) 驱动缓冲从同一个堆里拿：先建大栈任务，再装驱动，否则后面建 8KB 栈
//      的任务会失败（虽然当时还剩 17KB 空闲）。
//   3) 读失败/无数据要退避，绝不能忙等——会饿死 idle 任务触发任务看门狗。
#include "box_link.h"

#include <string.h>

#include "box_beep.h"
#include "box_ble.h"
#include "box_proto.h"
#include "box_ui.h"
#include "box_ui_strings.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "box_link";

static box_proto_t s_proto;
static box_state_t *s_state;
static void (*s_cfg_changed)(void *ctx, const char *key);
static void *s_cfg_changed_ctx;
static bool s_usb_connected;
// USB 任务与 BLE 任务共用一份 box_proto：所有 feed 都在这个锁里串行执行；
// 回行按“当前处理的是哪条通道”路由回同一条链路。
static SemaphoreHandle_t s_proto_mutex;
static bool s_reply_to_ble;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void emit_line(void *ctx, const char *line) {
    (void)ctx;
    if (line == NULL) return;
    if (s_reply_to_ble) {
        box_ble_send_line(line);
        return;
    }
    // 一行一次写入（≤161 字节 < tx 缓冲 1024）：保证环形缓冲里不会出现
    // 两条协议行被掰开交错的情况。
    char out[BOX_TX_LINE_MAX + 2];
    size_t length = strlen(line);
    if (length > BOX_TX_LINE_MAX) length = BOX_TX_LINE_MAX;
    memcpy(out, line, length);
    out[length++] = '\n';
    (void)usb_serial_jtag_write_bytes(out, length, pdMS_TO_TICKS(50));
}

static void on_say(void *ctx, const char *text) {
    (void)ctx;
    box_ui_show_say(text);
}

static void on_beep(void *ctx) {
    (void)ctx;
    box_beep_request();
}

static void on_reboot(void *ctx) {
    (void)ctx;
    // 先把 OK 回出去，再给 USB 一点时间把最后一行发完。
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

static void on_clear(void *ctx) {
    (void)ctx;
    // 状态层已经清空，界面靠 version 变化自己刷新；这里只记日志。
    ESP_LOGI(TAG, "台站列表已清空");
}

static void on_self_test(void *ctx) {
    (void)ctx;
    ESP_LOGI(TAG, "自检: 空闲堆 %u 字节", (unsigned)esp_get_free_heap_size());
}

static void on_cfg_changed(void *ctx, const char *key) {
    (void)ctx;
    if (s_cfg_changed != NULL) {
        s_cfg_changed(s_cfg_changed_ctx, key);
    }
}

static void record_event(const char *kind, const char *text) {
    box_state_add_event(s_state, kind, text, now_ms() / 1000u);
}

static void link_task(void *argument) {
    (void)argument;
    uint8_t buffer[256];
    bool announced = false;
    for (;;) {
        if (!usb_serial_jtag_is_driver_installed()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        const bool connected = usb_serial_jtag_is_connected();
        if (connected != s_usb_connected) {
            s_usb_connected = connected;
            box_state_set_usb(s_state, connected);
            record_event("USB", box_str(connected ? BOX_STR_EV_USB_ON
                                                  : BOX_STR_EV_USB_OFF));
            if (connected) {
                // 手机端会把这些行原样记进盒子日志，用来确认"对端确实是盒子"。
                if (xSemaphoreTake(s_proto_mutex, pdMS_TO_TICKS(300)) == pdTRUE) {
                    s_reply_to_ble = false;
                    box_proto_set_now(&s_proto, now_ms());
                    box_proto_emit_boot(&s_proto);
                    xSemaphoreGive(s_proto_mutex);
                }
                announced = true;
            } else {
                announced = false;
            }
            ESP_LOGI(TAG, "USB %s", connected ? "已连接" : "已断开");
        }
        if (!connected && !announced) {
            vTaskDelay(pdMS_TO_TICKS(120));
            continue;
        }
        const int received = usb_serial_jtag_read_bytes(
            buffer, sizeof(buffer), pdMS_TO_TICKS(25));
        if (received > 0) {
            if (xSemaphoreTake(s_proto_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
                s_reply_to_ble = false;
                box_proto_set_now(&s_proto, now_ms());
                box_proto_feed(&s_proto, buffer, (size_t)received);
                xSemaphoreGive(s_proto_mutex);
            }
        } else if (received < 0) {
            // 读错误退避，别空转打满任务（会触发 TWDT，屏幕看起来在闪）。
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}

void box_link_start(box_cfg_t *cfg, const box_cfg_store_t *store,
                    box_state_t *state,
                    void (*cfg_changed)(void *ctx, const char *key), void *ctx) {
    s_state = state;
    s_cfg_changed = cfg_changed;
    s_cfg_changed_ctx = ctx;

    s_proto_mutex = xSemaphoreCreateMutex();
    box_proto_init(&s_proto, cfg, store, state);
    box_proto_io_t io = {
        .write = emit_line,
        .cfg_changed = on_cfg_changed,
        .say = on_say,
        .reboot = on_reboot,
        .clear = on_clear,
        .self_test = on_self_test,
        .beep = on_beep,
        .ctx = NULL,
    };
    box_proto_set_io(&s_proto, &io);

    // 先建任务再装驱动：驱动缓冲和任务栈抢同一个堆，顺序反了会建任务失败。
    if (xTaskCreate(link_task, "box_link", 8192, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "串口任务创建失败，串口协议不可用");
        return;
    }

    usb_serial_jtag_driver_config_t config =
        USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    config.tx_buffer_size = 1024;
    config.rx_buffer_size = 512;
    const esp_err_t err = usb_serial_jtag_driver_install(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB-Serial-JTAG 驱动安装失败：%s", esp_err_to_name(err));
        return;
    }
    // 把控制台 VFS 切到驱动通道：否则寄存器直写路径只有 ~2.7KB/s，且与
    // 协议写入抢同一份缓冲。切过去之后 ESP_LOG 仍走控制台，不影响调试。
    usb_serial_jtag_vfs_use_driver();
    ESP_LOGI(TAG, "串口协议就绪（115200 8N1，行协议）");
}

// ─── BLE 串口入口 ───

void box_link_ble_event(bool connected) {
    if (s_proto_mutex == NULL) return;
    if (xSemaphoreTake(s_proto_mutex, pdMS_TO_TICKS(400)) != pdTRUE) return;
    s_reply_to_ble = true;
    box_state_set_ble(s_state, connected);
    record_event("BLE", box_str(connected ? BOX_STR_EV_BLE_ON
                                          : BOX_STR_EV_BLE_OFF));
    if (connected) {
        box_proto_set_now(&s_proto, now_ms());
        box_proto_emit_boot(&s_proto);
    }
    xSemaphoreGive(s_proto_mutex);
    ESP_LOGI(TAG, "BLE %s", connected ? "已连接" : "已断开");
}

void box_link_ble_rx(const uint8_t *data, size_t size) {
    if (s_proto_mutex == NULL) return;
    if (xSemaphoreTake(s_proto_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return;
    s_reply_to_ble = true;
    box_proto_set_now(&s_proto, now_ms());
    box_proto_feed(&s_proto, data, size);
    xSemaphoreGive(s_proto_mutex);
}
