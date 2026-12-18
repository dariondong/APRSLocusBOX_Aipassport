// main/box_ble.c
// NimBLE 外设：Nordic UART Service 串口 + 行协议收发。
//
// 线程模型：
//   * NimBLE host 任务：GAP/GATT 回调、TX 通知与开关控制（都经默认事件队列调度）；
//   * box_ble 任务：从 RX 队列取字节喂 box_link_ble_rx()，并处理连接/断开事件；
//   * box_link 的协议互斥锁保证 USB 与 BLE 不会同时改协议状态。
// 初始化放在独立任务里，并支持在设置页关闭/重试（失败会记录阶段号，开机页/设置页可见）。
#include "box_ble.h"

#include <string.h>

#include "box_diag.h"
#include "box_link.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/util/util.h"
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "box_ble";

#define BOX_BLE_NAME "APRSlocusBOX"
// 主动把 MTU 定在 185：手机端以 mtu-3 分片写（182B），RX 缓冲固定 200B 栈上即可；
// 回包通知也按 mtu-3 分片，最长的一行协议（153B）基本一包发完。
#define BOX_BLE_ATT_MTU 185
#define BOX_BLE_RX_MAX 200
#define BOX_BLE_TX_BUF 2048
#define BOX_BLE_RX_QUEUE_DEPTH 6
#define BLE_ERR_REMOTE_USER_TERM 0x13

// Nordic UART Service UUID（little-endian 字节序）
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5,
    0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_rx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5,
    0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_tx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5,
    0x03, 0x00, 0x40, 0x6e);

typedef struct {
    uint16_t len;
    uint8_t data[BOX_BLE_RX_MAX];
} ble_rx_msg_t;

static QueueHandle_t s_rx_queue;
static TaskHandle_t s_host_task;
static TaskHandle_t s_worker_task;

static uint16_t s_rx_handle;
static uint16_t s_tx_handle;
static volatile uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_connected;
static volatile bool s_notify_enabled;
static volatile uint16_t s_att_mtu = 23;
static volatile bool s_pending_connect;
static volatile bool s_pending_disconnect;
static uint8_t s_addr_type;

// 状态机：设置页/开机页据此显示"启动中/等待连接/已连接/失败 N/已跳过 N"。
static volatile int s_state = BOX_BLE_OFF;
static volatile uint32_t s_fail_stage;
static volatile int s_fail_rc;
static volatile bool s_want_enabled = true;
static volatile bool s_synced;
static bool s_init_spawned;
static bool s_worker_started;
static bool s_events_inited;
static bool s_nimble_inited;
static bool s_gatt_done;
static bool s_host_started;

// TX：环形缓冲 + 一次性调度到 NimBLE host 任务。
static uint8_t s_tx_buf[BOX_BLE_TX_BUF];
static size_t s_tx_head;
static size_t s_tx_tail;
static bool s_tx_event_queued;
static portMUX_TYPE s_tx_mux = portMUX_INITIALIZER_UNLOCKED;
static struct ble_npl_event s_tx_event;
// 运行时开关/重试控制，也在 NimBLE host 任务里执行。
static struct ble_npl_event s_ctrl_event;

static int advertise(void);
static int gap_event(struct ble_gap_event *event, void *arg);
static void tx_event_cb(struct ble_npl_event *event);
static void tx_schedule(void);
static void ctrl_event_cb(struct ble_npl_event *event);

static uint16_t tx_chunk_size(void) {
    uint16_t mtu = s_att_mtu;
    if (mtu < 23) mtu = 23;
    uint16_t chunk = (uint16_t)(mtu - 3);
    if (chunk > 182) chunk = 182;  // 与 BOX_BLE_ATT_MTU 对齐的上限
    return chunk;
}

// 在 NimBLE host 任务里执行：把 TX 环里的数据按 MTU 分片通知出去。
static void tx_schedule(void) {
    bool need = false;
    taskENTER_CRITICAL(&s_tx_mux);
    if (!s_tx_event_queued && s_tx_tail != s_tx_head) {
        s_tx_event_queued = true;
        need = true;
    }
    taskEXIT_CRITICAL(&s_tx_mux);
    if (need) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_tx_event);
    }
}

static void tx_event_cb(struct ble_npl_event *event) {
    (void)event;
    if (!s_connected || !s_notify_enabled ||
        s_conn_handle == BLE_HS_CONN_HANDLE_NONE || s_tx_handle == 0) {
        // 还没订阅通知：保留数据，等 SUBSCRIBE 事件再调度补发。
        taskENTER_CRITICAL(&s_tx_mux);
        s_tx_event_queued = false;
        taskEXIT_CRITICAL(&s_tx_mux);
        return;
    }
    for (;;) {
        uint8_t chunk[184];
        const uint16_t limit = tx_chunk_size();
        size_t n = 0;
        bool empty;
        taskENTER_CRITICAL(&s_tx_mux);
        while (n < limit && s_tx_tail != s_tx_head) {
            chunk[n++] = s_tx_buf[s_tx_tail];
            s_tx_tail = (s_tx_tail + 1) % BOX_BLE_TX_BUF;
        }
        empty = s_tx_tail == s_tx_head;
        if (empty) s_tx_event_queued = false;
        taskEXIT_CRITICAL(&s_tx_mux);
        if (n == 0) break;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(chunk, (uint16_t)n);
        if (om != NULL) {
            (void)ble_gatts_notify_custom(s_conn_handle, s_tx_handle, om);
        }
        if (empty) break;
    }
}

void box_ble_send_line(const char *line) {
    if (line == NULL) return;
    size_t length = strlen(line);
    if (length > 160) length = 160;
    taskENTER_CRITICAL(&s_tx_mux);
    for (size_t i = 0; i < length; i++) {
        const size_t next = (s_tx_head + 1) % BOX_BLE_TX_BUF;
        if (next == s_tx_tail) break;  // 环满：丢尾部，避免阻塞协议任务
        s_tx_buf[s_tx_head] = (uint8_t)line[i];
        s_tx_head = next;
    }
    const size_t next = (s_tx_head + 1) % BOX_BLE_TX_BUF;
    if (next != s_tx_tail) {
        s_tx_buf[s_tx_head] = '\n';
        s_tx_head = next;
    }
    taskEXIT_CRITICAL(&s_tx_mux);
    // 这里不能在临界区里预置 s_tx_event_queued：tx_schedule() 正是靠
    // “!queued && 有数据” 来决定是否向 NimBLE 事件队列投递通知事件。
    // 之前先置 true 会让事件永远不投递 → 蓝牙能收不能发（App 读取配置读不到）。
    tx_schedule();
}

static int chr_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR || attr_handle != s_rx_handle) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    ble_rx_msg_t msg;
    uint16_t length = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, msg.data, (uint16_t)sizeof(msg.data),
                            &length) != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (length == 0) return 0;
    msg.len = length;
    if (s_rx_queue != NULL) (void)xQueueSend(s_rx_queue, &msg, 0);
    return 0;
}

static const struct ble_gatt_chr_def s_chrs[] = {
    {
        .uuid = &s_rx_uuid.u,
        .access_cb = chr_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
        .val_handle = &s_rx_handle,
    },
    {
        .uuid = &s_tx_uuid.u,
        .access_cb = chr_access,
        .flags = BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_tx_handle,
    },
    {0},
};

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = s_chrs,
    },
    {0},
};

static void ble_fail(uint32_t stage, int rc) {
    s_fail_stage = stage;
    s_fail_rc = rc;
    s_state = BOX_BLE_FAILED;
    box_diag_stage(stage);
    ESP_LOGE(TAG, "BLE 不可用（阶段 %u，错误码 %d），可在设置页“蓝牙”重试",
             (unsigned)stage, rc);
}

static int advertise(void) {
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)BOX_BLE_NAME;
    fields.name_len = (uint8_t)strlen(BOX_BLE_NAME);
    fields.name_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "广播字段设置失败: %d", rc);
        ble_fail(12, rc);
        return rc;
    }
    // 服务 UUID 放扫描响应，给手机端过滤/识别用（广播数据只有 31 字节，放不下）。
    struct ble_hs_adv_fields rsp = {0};
    rsp.uuids128 = &s_svc_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGW(TAG, "扫描响应设置失败: %d", rc);
        ble_fail(12, rc);
        return rc;
    }

    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    // 广播间隔必须留 0（栈默认值）。之前误用了连接间隔宏
    // BLE_GAP_INITIAL_CONN_ITVL_MIN（=24，1.25ms 单位）当广播间隔，
    // 小于蓝牙规范/ble_gap_adv_validate 要求的 0x20，直接 EINVAL（失败 12）。
    // params.itvl_min / itvl_max 保持 0。
    rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event,
                           NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "开始广播失败: %d", rc);
        ble_fail(12, rc);
        return rc;
    }
    s_state = BOX_BLE_ADVERTISING;
    box_diag_stage(11);  // 11 = BLE 已开始广播
    return 0;
}

static void ctrl_event_cb(struct ble_npl_event *event) {
    (void)event;
    if (!s_synced) return;
    if (!s_want_enabled) {
        if (ble_gap_adv_active()) (void)ble_gap_adv_stop();
        if (s_connected && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            (void)ble_gap_terminate(s_conn_handle, BLE_ERR_REMOTE_USER_TERM);
        }
        if (!s_connected) s_state = BOX_BLE_OFF;
        return;
    }
    if (s_state == BOX_BLE_FAILED || s_state == BOX_BLE_SKIPPED ||
        s_state == BOX_BLE_OFF) {
        s_state = BOX_BLE_STARTING;
    }
    if (!s_connected && !ble_gap_adv_active()) {
        (void)advertise();
    }
}

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_conn_handle = event->connect.conn_handle;
                s_connected = true;
                s_notify_enabled = false;
                s_att_mtu = 23;
                s_pending_connect = true;
                s_state = BOX_BLE_CONNECTED;
                ESP_LOGI(TAG, "已连接 conn=%u", (unsigned)s_conn_handle);
            } else {
                ESP_LOGW(TAG, "连接失败 status=%d", event->connect.status);
                if (s_want_enabled) (void)advertise();
            }
            return 0;
        case BLE_GAP_EVENT_DISCONNECT:
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_connected = false;
            s_notify_enabled = false;
            s_pending_disconnect = true;
            ESP_LOGI(TAG, "已断开 reason=0x%x", event->disconnect.reason);
            if (s_want_enabled) {
                (void)advertise();
            } else {
                s_state = BOX_BLE_OFF;
            }
            return 0;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (s_want_enabled) (void)advertise();
            return 0;
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (event->subscribe.attr_handle == s_tx_handle) {
                s_notify_enabled = event->subscribe.cur_notify;
                ESP_LOGI(TAG, "通知订阅: %s",
                         s_notify_enabled ? "on" : "off");
                if (s_notify_enabled) tx_schedule();
            }
            return 0;
        case BLE_GAP_EVENT_MTU:
            s_att_mtu = event->mtu.value;
            ESP_LOGI(TAG, "MTU=%u", (unsigned)s_att_mtu);
            return 0;
        default:
            return 0;
    }
}

static void on_sync(void) {
    s_synced = true;
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "NimBLE 地址设置失败: %d", rc);
        ble_fail(12, rc);
        return;
    }
    if (!s_want_enabled) {
        s_state = BOX_BLE_OFF;
        box_diag_stage(11);
        return;
    }
    if (advertise() == 0) {
        ESP_LOGI(TAG, "BLE 已就绪，广播名 %s", BOX_BLE_NAME);
    }
}

static void on_reset(int reason) {
    ESP_LOGW(TAG, "NimBLE 复位: %d", reason);
    s_connected = false;
    s_notify_enabled = false;
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
}

static void host_task(void *argument) {
    (void)argument;
    nimble_port_run();
    vTaskDelete(NULL);
}

static void worker_task(void *argument) {
    (void)argument;
    ble_rx_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_rx_queue, &msg, pdMS_TO_TICKS(30)) == pdTRUE) {
            box_link_ble_rx(msg.data, msg.len);
        }
        if (s_pending_connect) {
            s_pending_connect = false;
            box_link_ble_event(true);
        }
        if (s_pending_disconnect) {
            s_pending_disconnect = false;
            box_link_ble_event(false);
        }
    }
}

bool box_ble_connected(void) {
    return s_connected && s_notify_enabled;
}

box_ble_state_t box_ble_state(void) { return (box_ble_state_t)s_state; }
uint32_t box_ble_fail_stage(void) { return s_fail_stage; }
int box_ble_fail_rc(void) { return s_fail_rc; }

void box_ble_mark_skipped(uint32_t stage) {
    s_fail_stage = stage;
    s_fail_rc = 0;
    s_state = BOX_BLE_SKIPPED;
    ESP_LOGW(TAG, "BLE 因上次启动停在第 %u 步而被跳过", (unsigned)stage);
}

// BLE 初始化放在独立任务（栈 6144）里、延迟一点开始：不占 app_main 栈，
// 也便于用启动阶段号（9/10/11/12/13）定位初始化各步；失败后可由设置页重试。
static void ble_init_task(void *argument) {
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(400));

    if (!s_worker_started) {
        s_rx_queue = xQueueCreate(BOX_BLE_RX_QUEUE_DEPTH, sizeof(ble_rx_msg_t));
        if (s_rx_queue == NULL) {
            ESP_LOGE(TAG, "BLE RX 队列创建失败");
            ble_fail(13, 0);
            s_init_spawned = false;
            vTaskDelete(NULL);
            return;
        }
        if (xTaskCreate(worker_task, "box_ble", 6144, NULL, 3, &s_worker_task) !=
            pdPASS) {
            ESP_LOGE(TAG, "BLE 任务创建失败");
            vQueueDelete(s_rx_queue);
            s_rx_queue = NULL;
            ble_fail(13, 0);
            s_init_spawned = false;
            vTaskDelete(NULL);
            return;
        }
        s_worker_started = true;
    }

    if (!s_nimble_inited) {
        box_diag_stage(9);
        const esp_err_t err = nimble_port_init();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "NimBLE 初始化失败：%s", esp_err_to_name(err));
            ble_fail(13, 0);
            s_init_spawned = false;
            vTaskDelete(NULL);
            return;
        }
        s_nimble_inited = true;
    }

    // 必须在 nimble_port_init() 之后：IDF 的 ble_npl_event_init 走 npl_funcs 函数表
    // （由 nimble_port_init 建立），在它之前调用会解引用空指针并在 stage 8 复位；
    // 事件对象还要从 NPL 的 event 内存池分配。
    if (!s_events_inited) {
        ble_npl_event_init(&s_tx_event, tx_event_cb, NULL);
        ble_npl_event_init(&s_ctrl_event, ctrl_event_cb, NULL);
        s_events_inited = true;
    }

    if (!s_gatt_done) {
        box_diag_stage(9);
        ble_svc_gap_init();
        ble_svc_gatt_init();
        int rc = ble_svc_gap_device_name_set(BOX_BLE_NAME);
        if (rc == 0) rc = ble_att_set_preferred_mtu(BOX_BLE_ATT_MTU);
        if (rc == 0) rc = ble_gatts_count_cfg(s_svcs);
        if (rc == 0) rc = ble_gatts_add_svcs(s_svcs);
        if (rc != 0) {
            ESP_LOGE(TAG, "GATT/设备名初始化失败: %d", rc);
            ble_fail(13, 0);
            s_init_spawned = false;
            vTaskDelete(NULL);
            return;
        }
        ble_hs_cfg.sync_cb = on_sync;
        ble_hs_cfg.reset_cb = on_reset;
        s_gatt_done = true;
    }

    if (!s_host_started) {
        box_diag_stage(10);
        if (xTaskCreatePinnedToCore(host_task, "nimble_host",
                                    NIMBLE_HS_STACK_SIZE, NULL,
                                    configMAX_PRIORITIES - 4, &s_host_task,
                                    NIMBLE_CORE) != pdPASS) {
            ESP_LOGE(TAG, "NimBLE host 任务创建失败");
            ble_fail(13, 0);
            s_init_spawned = false;
            vTaskDelete(NULL);
            return;
        }
        s_host_started = true;
    }

    s_init_spawned = false;
    // 重试路径：host 已在运行且已同步时，经 host 任务补一次广播/停广播动作。
    if (s_synced && s_nimble_inited) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_ctrl_event);
    }
    vTaskDelete(NULL);
}

void box_ble_start(void) {
    s_want_enabled = true;
    if (s_host_started && s_nimble_inited) {
        if (s_synced) {
            if (!s_connected) s_state = BOX_BLE_STARTING;
            ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_ctrl_event);
        }
        return;  // host 运行中：on_sync 或 ctrl 事件会广播
    }
    if (s_init_spawned) return;
    s_init_spawned = true;
    if (s_state != BOX_BLE_FAILED) s_state = BOX_BLE_STARTING;
    if (xTaskCreate(ble_init_task, "box_ble_init", 6144, NULL, 3, NULL) !=
        pdPASS) {
        ESP_LOGE(TAG, "BLE 初始化任务创建失败");
        s_init_spawned = false;
        ble_fail(13, 0);
    }
}

void box_ble_set_enabled(bool enabled) {
    s_want_enabled = enabled;
    if (enabled) {
        box_ble_start();
        return;
    }
    if (s_nimble_inited && s_host_started && s_synced) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_ctrl_event);
    }
    if (!s_connected) s_state = BOX_BLE_OFF;
}
