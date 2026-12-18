// main/main.c —— APRSlocusBOX：手机端 APRSlocus 的外接显示屏。
//
// 设备定位：AI Passport 不发射、不上网，只做「手机旁的一块屏 + 三个键」。
//   手机（APRSlocus）经 USB 串口推送 APP / TEL / NEAR / POS，
//   本固件负责把配置、状态与事件按 APRSlocusBOX 行协议应答回去。
//
// 启动顺序（顺序本身就是接口约定）：
//   显示/LVGL → NVS 配置 → 状态 → 按键队列与任务 → 电池 → 提示音
//   → 界面 → USB 串口链路（驱动必须最后装，见 box_link.c）
#include <string.h>

#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "box_beep.h"
#include "box_ble.h"
#include "box_cfg.h"
#include "box_diag.h"
#include "box_link.h"
#include "box_state.h"
#include "box_store.h"
#include "box_ui.h"
#include "box_ui_strings.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "key_guard.h"

static const char *TAG = "aprsbox";

#define INPUT_QUEUE_DEPTH 8
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
#define ACTIVITY_TIMEOUT_MS 1200

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t event;
} input_event_t;

// 启动阶段诊断：RTC 保留内存在 panic/软复位后仍然有效。
// 上次没走到 BOOT_STAGE_DONE 就把数字显示在开机页，替代串口日志。
#define BOOT_STAGE_DONE 90
// 8 = 进入 BLE 启动（box_ble.c 里继续打 9/10/11）；若上次停在这一段，
// 说明 BLE 初始化/启动会导致复位：本次启动先跳过 BLE，让设备能用并显示阶段号。
#define BOOT_STAGE_BLE 8
#define BOOT_MAGIC 0x424F5839u
RTC_NOINIT_ATTR static uint32_t s_boot_stage;
RTC_NOINIT_ATTR static uint32_t s_boot_magic;
RTC_NOINIT_ATTR static uint32_t s_crash_streak;
static uint32_t s_prev_boot_stage;
static bool s_ble_skipped;
static uint32_t s_boot_started_ms;

static void boot_stage(uint32_t stage) { s_boot_stage = stage; }

// box_ble.c 用它在 BLE 初始化各子步骤打点。
void box_diag_stage(uint32_t stage) { s_boot_stage = stage; }

static box_cfg_t s_cfg;
static box_state_t s_state;
static box_cfg_store_t s_store;
static box_ui_hooks_t s_ui_hooks;

static QueueHandle_t s_input_queue;
static TaskHandle_t s_input_task;
static volatile bool s_input_ready;
static key_guard_t s_key_guard;

static SemaphoreHandle_t s_state_mutex;
static volatile uint32_t s_last_activity_ms;
static bool s_dimmed;
static bool s_screen_off;
static uint32_t s_ignore_until_ms;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// ─── 状态锁：串口任务写、LVGL 任务读 ───

static void state_lock(void) {
    if (s_state_mutex != NULL) (void)xSemaphoreTake(s_state_mutex, portMAX_DELAY);
}

static void state_unlock(void) {
    if (s_state_mutex != NULL) (void)xSemaphoreGive(s_state_mutex);
}

// ─── 背光：常亮 / 变暗 / 息屏 ───

static void backlight_apply(void) {
    if (s_screen_off) {
        bsp_display_backlight(0);
    } else {
        bsp_display_backlight(s_dimmed ? s_cfg.dim_pct : s_cfg.bright);
    }
}

// ─── 界面回调 ───

static void ui_save_cfg(void *ctx) {
    (void)ctx;
    box_cfg_save_all(&s_cfg, &s_store);
}

static void ui_apply_cfg(void *ctx) {
    (void)ctx;
    // 只在没变暗/息屏时立刻改背光，否则会把"用户当前看到的暗屏"顶亮。
    if (!s_dimmed && !s_screen_off) {
        bsp_display_backlight(s_cfg.bright);
    }
    box_beep_set_volume(s_cfg.beep_vol);
}

static void ui_beep(void *ctx) {
    (void)ctx;
    box_beep_request();
}

static void on_cfg_changed(void *ctx, const char *key) {
    (void)ctx;
    (void)key;
    // 手机改配置：立即生效 + 刷新界面（串口任务上下文，内部各自加锁）。
    ui_apply_cfg(NULL);
    box_ui_refresh_cfg();
}

// ─── 按键：回调只入队，不碰 LVGL ───

static void process_input(const input_event_t *input) {
    if (s_screen_off) {
        // 黑屏时第一次按键只负责唤醒：整个手势（PRESS 之后随之而来的
        // CLICK/LONG/RELEASE）都吞掉，避免一按就执行页面动作。
        s_screen_off = false;
        s_dimmed = false;
        backlight_apply();
        s_last_activity_ms = now_ms();
        s_ignore_until_ms = now_ms() + 800u;
        return;
    }
    if (s_ignore_until_ms != 0 &&
        (int32_t)(now_ms() - s_ignore_until_ms) < 0) {
        return;
    }
    if (s_dimmed) {
        // 变暗未息屏：先恢复亮度，动作照常执行。
        s_dimmed = false;
        backlight_apply();
    }
    s_last_activity_ms = now_ms();
    if (!bsp_lvgl_lock(500)) return;
    box_ui_handle_key(input->btn, input->event);
    bsp_lvgl_unlock();
}

static void input_task(void *argument) {
    (void)argument;
    input_event_t input;
    for (;;) {
        if (xQueueReceive(s_input_queue, &input, portMAX_DELAY) == pdTRUE) {
            process_input(&input);
        }
    }
}

static esp_err_t input_dispatch_init(void) {
    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (s_input_queue == NULL) return ESP_ERR_NO_MEM;
    if (xTaskCreate(input_task, "box_input", 4096, NULL, 5, &s_input_task) !=
        pdPASS) {
        vQueueDelete(s_input_queue);
        s_input_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

// 按键回调运行在共享 esp_timer 任务：只入队/消费守卫，立即返回。
// 注意：这里不要打日志、不要碰 LVGL、不要做任何可能阻塞的事——esp_timer 任务优先级 22，
// 一旦在回调里停住，CPU0 的 IDLE 就喂不了狗（审核反馈的 task_wdt 现象）。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    // 必须先消费守卫再判断就绪：唤醒后松手事件可能比输入任务就绪更早到，
    // 那个 release 若被丢掉，守卫会一直拦着下一次真实按键。
    if (s_key_guard.armed &&
        key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE,
                          esp_timer_get_time())) {
        return;
    }
    if (!s_input_ready || s_input_queue == NULL) return;
    const input_event_t input = {.btn = btn, .event = ev};
    (void)xQueueSend(s_input_queue, &input, 0);
}

// ─── 后台任务 ───

static void battery_task(void *argument) {
    (void)argument;
    int last_report = -1;
    for (;;) {
        const int soc = bsp_battery_soc();
        const int heap_kb = (int)(esp_get_free_heap_size() / 1024u);
        box_ui_set_heap_kb(heap_kb);
        if (soc >= 0) {
            box_ui_set_battery(soc);
            if (soc != last_report) {
                ESP_LOGI(TAG, "电量 %d%%，空闲堆 %d KB", soc, heap_kb);
                last_report = soc;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}

// 状态快照有 4.3KB（台站/事件环形缓冲），不能放在任务栈上：
// 这里用 BSS 静态缓冲，任务栈只留普通局部变量。
static box_state_t s_idle_snapshot;

// 任务栈余量（字节）：看门狗/卡死现场排查用；启动稳定后记一次。
static uint32_t stack_free_bytes(const char *name) {
    TaskHandle_t task = xTaskGetHandle(name);
    if (task == NULL) return 0;
    return (uint32_t)uxTaskGetStackHighWaterMark(task) * sizeof(StackType_t);
}

static void log_stack_health(void) {
    ESP_LOGI(TAG, "栈余量: esp_timer=%u, taskLVGL=%u, nimble_host=%u, box_input=%u, box_ble=%u",
             (unsigned)stack_free_bytes("esp_timer"),
             (unsigned)stack_free_bytes("taskLVGL"),
             (unsigned)stack_free_bytes("nimble_host"),
             (unsigned)stack_free_bytes("box_input"),
             (unsigned)stack_free_bytes("box_ble"));
}

static void idle_task(void *argument) {
    (void)argument;
    uint32_t last_rx_seen = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(300));
        // 稳定运行 5 秒且 BLE 已就绪/已跳过/已关闭，才把启动阶段标记为完成。
        // BLE 失败阶段（12/13）保持不覆盖：下次开机红字显示阶段号，并触发安全模式跳过。
        if (s_boot_stage != BOOT_STAGE_DONE &&
            now_ms() - s_boot_started_ms >= 5000u &&
            (s_boot_stage < BOOT_STAGE_BLE || s_boot_stage == 11)) {
            boot_stage(BOOT_STAGE_DONE);
            s_crash_streak = 0;
            log_stack_health();
        }
        box_state_snapshot(&s_state, &s_idle_snapshot);
        const box_state_t *snapshot = &s_idle_snapshot;
        if (snapshot->last_rx_ms != last_rx_seen && snapshot->last_rx_ms != 0) {
            last_rx_seen = snapshot->last_rx_ms;
            s_last_activity_ms = now_ms();
        }
        // 手机喂来的位置只有 60 秒新鲜度：超时后主动作废并记一条事件，
        // 避免界面/后续逻辑把上一次的坐标当成"当前位置"。
        if (snapshot->pos.valid && snapshot->pos_at_ms != 0 &&
            now_ms() - snapshot->pos_at_ms > 60000u) {
            box_state_apply_pos(&s_state, true, NULL);
            box_state_add_event(&s_state, "POS", box_str(BOX_STR_EV_POS_STALE),
                                now_ms() / 1000u);
        }
        const uint32_t idle = now_ms() - s_last_activity_ms;
        if (!s_screen_off && s_cfg.sleep_s > 0 &&
            idle >= (uint32_t)s_cfg.sleep_s * 1000u) {
            s_screen_off = true;
            backlight_apply();
            ESP_LOGI(TAG, "无操作息屏");
        } else if (!s_dimmed && s_cfg.dim_s > 0 &&
                   idle >= (uint32_t)s_cfg.dim_s * 1000u) {
            s_dimmed = true;
            backlight_apply();
        }
    }
}

// ─── 入口 ───

void app_main(void) {
    if (s_boot_magic != BOOT_MAGIC) {
        s_boot_magic = BOOT_MAGIC;
        s_boot_stage = 0;
        s_crash_streak = 0;
    }
    s_prev_boot_stage = (s_boot_stage > 0 && s_boot_stage < BOOT_STAGE_DONE)
                            ? s_boot_stage
                            : 0;
    if (s_prev_boot_stage != 0) {
        if (s_crash_streak < 99) s_crash_streak++;
    } else {
        s_crash_streak = 0;
    }
    // 上次停在 BLE 启动阶段就跳过：保证这次能进界面并把阶段号显示出来。
    // （BOOT_MAGIC 每个固件版本递增，刚刷完机时旧 RTC 记录不会被当成"上次崩溃"。）
    s_ble_skipped = s_prev_boot_stage >= BOOT_STAGE_BLE;
    s_boot_started_ms = now_ms();
    boot_stage(1);

    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        // 按键唤醒后那颗键还按着：先挡住它的动作，直到松手。
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
    }

    boot_stage(2);
    bsp_i2c_init();

    if (bsp_display_init() != ESP_OK || bsp_lvgl_init() == NULL) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败，应用无法继续");
        return;
    }
    bsp_display_backlight(100);

    s_state_mutex = xSemaphoreCreateMutex();
    box_state_init(&s_state);
    box_state_set_lock(state_lock, state_unlock);

    boot_stage(3);
    const bool store_ok = box_store_init(&s_store) == ESP_OK;
    box_cfg_load(&s_cfg, store_ok ? &s_store : NULL);

    boot_stage(4);
    if (input_dispatch_init() != ESP_OK) {
        ESP_LOGE(TAG, "按键队列初始化失败");
    }
    if (bsp_button_init(on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败");
    }
    if (s_key_guard.armed) {
        // 唤醒键在按键驱动启动前就松手时组件不会产生 release，这里按真实电压补一次。
        const bool released = bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN;
        key_guard_sync_released(&s_key_guard, released);
    }

    if (bsp_battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "电量计初始化失败，电量显示为 --");
    }

    boot_stage(5);
    box_beep_init(s_cfg.beep_vol);

    s_ui_hooks.save_cfg = ui_save_cfg;
    s_ui_hooks.apply_cfg = ui_apply_cfg;
    s_ui_hooks.beep = ui_beep;
    s_ui_hooks.ctx = NULL;
    boot_stage(6);
    if (bsp_lvgl_lock(1000)) {
        box_ui_start(&s_cfg, &s_state, &s_ui_hooks, s_prev_boot_stage);
        bsp_lvgl_unlock();
    }

    boot_stage(7);
    s_last_activity_ms = now_ms();
    box_link_start(&s_cfg, store_ok ? &s_store : NULL, &s_state, on_cfg_changed,
                   NULL);
    if (s_ble_skipped) {
        box_ble_mark_skipped(s_prev_boot_stage);
        ESP_LOGW(TAG, "上次停在 BLE 阶段（第 %u 步，连续 %u 次），本次跳过 BLE；"
                      "设置页「蓝牙」可重试",
                 (unsigned)s_prev_boot_stage, (unsigned)s_crash_streak);
    } else if (s_cfg.ble) {
        boot_stage(BOOT_STAGE_BLE);
        box_ble_start();
    } else {
        ESP_LOGI(TAG, "BLE 已在配置中关闭（CFG ble=0）");
    }
    s_input_ready = true;
    if (xTaskCreate(battery_task, "box_batt", 4096, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "电量任务创建失败");
    }
    if (xTaskCreate(idle_task, "box_idle", 4096, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "息屏任务创建失败");
    }

    ESP_LOGI(TAG, "APRSlocusBOX %s 就绪（NVS %s，上次启动阶段 %u%s）", BOX_FW_VERSION,
             store_ok ? "已挂载" : "不可用", (unsigned)s_prev_boot_stage,
             s_ble_skipped ? "，本次跳过 BLE" : "");
}
