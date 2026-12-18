// main/box_state.h
// APRSlocusBOX 运行时状态：手机推来的位置/状态/遥测/台站、事件环形缓冲、计数器。
//
// 数据由串口任务写、由 LVGL 任务读。LVGL 非线程安全，但这里连 ESP-IDF 都不依赖，
// 只暴露一对可选的加解锁钩子：固件里注入临界区，主机测试里留空即可。
// 读侧统一用 box_state_snapshot() 拿一致副本，永远不要长期持有状态指针读多字段。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOX_NEAR_MAX 8
#define BOX_STATION_CALL_MAX 16
#define BOX_STATION_COMMENT_MAX 64
#define BOX_EVENT_KIND_MAX 8
#define BOX_EVENT_TEXT_MAX 96
#define BOX_EVENT_MAX 24
#define BOX_SAY_TEXT_MAX 96

// 手机喂来的位置（POS）。未知字段用 has_* 区分，不拿 0 冒充。
typedef struct {
    bool valid;
    double lat;
    double lon;
    bool has_alt;
    bool has_spd;
    bool has_crs;
    float alt_m;
    float spd_mps;
    float crs_deg;
} box_pos_t;

// 手机状态行（APP）。fix/is_up 是 0/1；未知的数值字段为 -1。
typedef struct {
    bool present;
    bool fix;
    bool is_up;
    int unread;
    bool has_spd;
    bool has_crs;
    bool has_alt;
    float spd_kmh;
    float crs_deg;
    float alt_m;
} box_app_t;

// 遥测（TEL k=v）。mask 标记真正收到的键：没收到的不显示，也不显示假的 0。
enum {
    BOX_TEL_HR = 1u << 0,
    BOX_TEL_BAT = 1u << 1,
    BOX_TEL_TRIP = 1u << 2,
    BOX_TEL_ODO = 1u << 3,
    BOX_TEL_NEXT = 1u << 4,
    BOX_TEL_IVAL = 1u << 5,
    BOX_TEL_STEP = 1u << 6,
    BOX_TEL_ACC = 1u << 7,
    BOX_TEL_GUARD = 1u << 8,
};

typedef struct {
    uint32_t mask;
    int hr;        // bpm
    int bat;       // %
    int next_s;    // 距下次上报秒；-1 = 手动
    int ival_s;    // 上报间隔秒
    int step;      // 今日步数
    float trip_km;
    float odo_km;
    float acc_m;
    uint8_t guard;  // 0/1
} box_tel_t;

// 附近台站（NEAR）。单位与线上一致：米 / 度 / 秒；-1 = 未知。
typedef struct {
    char call[BOX_STATION_CALL_MAX];
    int dist_m;
    int brg_deg;
    int age_s;
    char comment[BOX_STATION_COMMENT_MAX];
} box_station_t;

typedef struct {
    char kind[BOX_EVENT_KIND_MAX];
    char text[BOX_EVENT_TEXT_MAX];
    uint32_t at_s;  // 设备开机以来的秒数
} box_event_t;

typedef struct {
    box_pos_t pos;
    box_app_t app;
    box_tel_t tel;
    box_station_t near[BOX_NEAR_MAX];       // 已提交（整轮收齐）的台站
    box_station_t near_next[BOX_NEAR_MAX];  // 正在接收的这一轮
    uint8_t near_count;     // 已提交的台站数
    uint8_t near_total;     // 正在接收的这一轮总条数
    uint8_t near_received;  // 正在接收的这一轮已写条数

    box_event_t evt[BOX_EVENT_MAX];
    uint8_t evt_head;   // 下一个写入位置
    uint8_t evt_count;  // 已有条数

    uint32_t say_seq;  // 每次 SAY 自增，界面据此弹一次提示
    char say_text[BOX_SAY_TEXT_MAX];

    // 各类数据最近一次收到的时刻（ms）。POS 只有 60 秒新鲜度，界面据此标"位置过期"。
    uint32_t pos_at_ms;
    uint32_t app_at_ms;
    uint32_t tel_at_ms;
    // 最近一次「带 next 的 TEL」到达时刻（ms）。仪表倒计时以它为本机锚点：
    // 手机每 5s 给一次 next 重新校准，中间由界面独立定时器逐秒递减。
    uint32_t tel_next_at_ms;
    uint32_t near_at_ms;

    uint32_t cmd_count;
    uint32_t line_count;
    uint32_t err_count;
    uint32_t cfg_count;
    uint32_t near_update_count;
    uint32_t version;  // 任意字段变化时自增；界面据此决定是否重画
    uint32_t last_rx_ms;

    bool usb_connected;
    bool ble_connected;
} box_state_t;

// 加解锁钩子：固件注入临界区；不注入时函数直接执行（主机测试）。
typedef void (*box_state_lock_fn)(void);
void box_state_set_lock(box_state_lock_fn lock, box_state_lock_fn unlock);

void box_state_init(box_state_t *state);

// 一致副本：在锁内整份 memcpy，供界面任务一次性读取。
void box_state_snapshot(const box_state_t *state, box_state_t *dst);

// 应用 APP 行，返回界面上要产生的一次性效果（新增未读 / 定位跳变）。
typedef struct {
    bool first;          // 第一次收到 APP
    int unread_added;    // >0 表示新增未读条数
    int fix_transition;  // +1 定位恢复, -1 定位丢失, 0 无变化
} box_app_effect_t;
box_app_effect_t box_state_apply_app(box_state_t *state, const box_app_t *app);

// 应用 POS 行。off = true 表示 POS OFF（回落到"没有手机位置"）。
void box_state_apply_pos(box_state_t *state, bool off, const box_pos_t *pos);

// 合并一条 TEL：只覆盖 mask 里出现的键。
void box_state_apply_tel(box_state_t *state, const box_tel_t *update);

// 记录「带 next 的 TEL」到达时刻（ms），供仪表页本地倒计时与手机校准对齐。
// 不带 next 的 TEL 不应调用它，否则会拿旧的 next 值重新起算。
void box_state_mark_tel_next(box_state_t *state, uint32_t now_ms);

// NEAR：total=0 表示清空；否则按 idx(1 起)写入，收到 idx==total 才提交整轮。
void box_state_apply_near_begin(box_state_t *state, int total);
void box_state_apply_near_row(box_state_t *state, int total, int idx,
                              const box_station_t *row);

// 事件记录（设备本地「事件」页）。超过容量时覆盖最旧的一条。
void box_state_add_event(box_state_t *state, const char *kind, const char *text,
                         uint32_t now_s);

// 事件访问：index=0 是最新一条。越界返回 NULL。
const box_event_t *box_state_event_at(const box_state_t *state, size_t index);

// SAY：手机要在屏幕横幅上显示一行字。
void box_state_set_say(box_state_t *state, const char *text);

// 计数与版本：协议层每处理一行调用一次。
void box_state_note_command(box_state_t *state);
void box_state_note_line(box_state_t *state, uint32_t now_ms);

// 记录"哪类数据刚收到"（决定界面的新鲜度标记）。
typedef enum {
    BOX_RECV_POS = 0,
    BOX_RECV_APP,
    BOX_RECV_TEL,
    BOX_RECV_NEAR,
} box_recv_kind_t;
void box_state_mark_recv(box_state_t *state, box_recv_kind_t kind,
                         uint32_t now_ms);
void box_state_note_error(box_state_t *state);
void box_state_note_cfg_change(box_state_t *state);
void box_state_clear_stations(box_state_t *state);
void box_state_set_usb(box_state_t *state, bool connected);
void box_state_set_ble(box_state_t *state, bool connected);
void box_state_touch(box_state_t *state);
