// main/box_ui.c
// APRSlocusBOX 的 240×320 界面：石墨深色 + 单一琥珀强调，细线分隔、无卡片堆叠。
//
// 三键交互模型：
//   短按 ↑/↓ ：列表页移动选中项/滚动，到列表两端再按 → 上一页/下一页；仪表/位置页直接翻页
//   短按 OK  ：台站详情 / 调整设置
//   长按 OK  ：关闭浮层 / 回仪表页
// 顶部圆点指示页，底部一行提示当前上下文可做的动作。
#include "box_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_pins.h"
#include "box_ble.h"
#include "box_text.h"
#include "box_theme.h"
#include "box_ui_strings.h"
#include "esp_timer.h"
#include "lvgl.h"

enum { PAGE_DASH = 0, PAGE_POS, PAGE_RADAR, PAGE_NEAR, PAGE_EVT, PAGE_SET, PAGE_COUNT };

#define NEAR_ROWS 5
#define EVT_ROWS 5
#define SET_ROWS 6

enum {
    SET_BRIGHT = 0,
    SET_DIM,
    SET_DIM_PCT,
    SET_SLEEP,
    SET_BEEP,
    SET_BEEP_VOL,
    SET_PAGE_NEAR,
    SET_PAGE_EVT,
    SET_BLE,
    SET_RESET,
    SET_ABOUT,
    SET_ITEM_COUNT,
};

#define BODY_W 208
#define BODY_H 218

static box_cfg_t *s_cfg;
static box_state_t *s_state;
static box_ui_hooks_t s_hooks;
static box_state_t s_snap;
static uint32_t s_rendered_version;

static int s_page = PAGE_DASH;
static int s_near_sel;
static int s_near_off;
static int s_evt_off;
static int s_set_sel;
static int s_set_off;
static int s_battery_soc = -1;
static int s_heap_kb = -1;

// 仪表页「下次上报」倒计时：本地独立定时器逐秒递减，手机每次 TEL next 到达时
// 以到达时刻重新锚定（与手机校准）。s_next_mode: -1 初始 / 0 无数据 / 1 自动 / 2 手动。
static int s_next_mode = -1;
static void update_next_label(void);

// 位置页：手机喂入位置（POS）的最新时刻，按 LVGL tick 记，避免和 esp_timer 时基混用。
static uint32_t s_pos_lv_seen_ms;
static uint32_t s_pos_lv_at;

// 按键自判定：按下/松开时间、是否已进入长按或按住重复
static int s_pressed_btn = -1;
static uint32_t s_press_at;
static bool s_long_fired;

// 雷达罗盘页
#define RADAR_SIZE 160
#define RADAR_CENTER 80
#define RADAR_RANGE_PIXELS 74
static lv_obj_t *s_radar_scope;
static lv_obj_t *s_radar_range;
static lv_obj_t *s_radar_count;
static lv_obj_t *s_radar_empty;
static lv_obj_t *s_radar_blip[BOX_NEAR_MAX];
static lv_obj_t *s_radar_sweep;
static lv_obj_t *s_radar_trail;
static lv_obj_t *s_radar_call;
static lv_obj_t *s_radar_meta;
static lv_obj_t *s_radar_comment;
static lv_point_precise_t s_sweep_pts[2];
static lv_point_precise_t s_trail_pts[2];
static int s_sweep_deg;
static int s_radar_max_m;

static lv_obj_t *s_main_scr;
static lv_obj_t *s_splash_scr;
static lv_obj_t *s_page_obj[PAGE_COUNT];
static lv_obj_t *s_title;
static lv_obj_t *s_page_dots[PAGE_COUNT];
static lv_obj_t *s_hint;
static lv_obj_t *s_brand_aprs;
static lv_obj_t *s_brand_box;
static lv_obj_t *s_usb_dot;
static lv_obj_t *s_battery;
static lv_obj_t *s_say_panel;
static lv_obj_t *s_say_text;
static bool s_say_visible;
static uint32_t s_say_seq_rendered;
static uint32_t s_say_hide_at;

// 仪表页
static lv_obj_t *s_call;
static lv_obj_t *s_fix_dot;
static lv_obj_t *s_fix;
static lv_obj_t *s_unread;
static lv_obj_t *s_meta;
static lv_obj_t *s_next_caption;
static lv_obj_t *s_next;
static lv_obj_t *s_ival;
static lv_obj_t *s_tel_value[6];

// 位置页
static lv_obj_t *s_pos_grid;
static lv_obj_t *s_pos_dot;
static lv_obj_t *s_pos_status;
static lv_obj_t *s_pos_value[5];

// 附近页
static lv_obj_t *s_near_count;
static lv_obj_t *s_near_bar[NEAR_ROWS];
static lv_obj_t *s_near_call[NEAR_ROWS];
static lv_obj_t *s_near_cmt[NEAR_ROWS];
static lv_obj_t *s_near_dist[NEAR_ROWS];
static lv_obj_t *s_near_meta[NEAR_ROWS];
static lv_obj_t *s_near_empty;
static lv_obj_t *s_near_empty_sub;

// 事件页
static lv_obj_t *s_evt_counters;
static lv_obj_t *s_evt_kind[EVT_ROWS];
static lv_obj_t *s_evt_time[EVT_ROWS];
static lv_obj_t *s_evt_text[EVT_ROWS];
static lv_obj_t *s_evt_empty;

// 设置页
static lv_obj_t *s_set_bar[SET_ROWS];
static lv_obj_t *s_set_label[SET_ROWS];
static lv_obj_t *s_set_value[SET_ROWS];

// 浮层
static lv_obj_t *s_overlay;
static box_station_t s_detail;
static bool s_reset_confirm;
static uint32_t s_reset_confirm_at;

// ─── 小工具 ───

// 本地化文案里的 %u / %d：中文文案只带一个占位符，手写替换即可。
// 这样不用把非字面量格式串交给 printf，也不会触发 -Wformat-security。
static void format_uint(char *out, size_t out_size, const char *fmt,
                        unsigned value) {
    const char *marker = strstr(fmt, "%u");
    if (marker == NULL) {
        snprintf(out, out_size, "%s", fmt);
        return;
    }
    const size_t prefix_len = (size_t)(marker - fmt);
    char prefix[48];
    const size_t copy =
        prefix_len < sizeof(prefix) - 1 ? prefix_len : sizeof(prefix) - 1;
    memcpy(prefix, fmt, copy);
    prefix[copy] = '\0';
    snprintf(out, out_size, "%s%u%s", prefix, value, marker + 2);
}

static void format_int(char *out, size_t out_size, const char *fmt, int value) {
    const char *marker = strstr(fmt, "%d");
    if (marker == NULL) {
        snprintf(out, out_size, "%s", fmt);
        return;
    }
    const size_t prefix_len = (size_t)(marker - fmt);
    char prefix[48];
    const size_t copy =
        prefix_len < sizeof(prefix) - 1 ? prefix_len : sizeof(prefix) - 1;
    memcpy(prefix, fmt, copy);
    prefix[copy] = '\0';
    snprintf(out, out_size, "%s%d%s", prefix, value, marker + 2);
}

static lv_obj_t *label_new(lv_obj_t *parent, const lv_font_t *font,
                           uint32_t color, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_remove_style_all(label);
    lv_label_set_text(label, text == NULL ? "" : text);
    bt_text(label, font, color);
    return label;
}

static void label_set(lv_obj_t *label, const char *text) {
    if (label == NULL) return;
    const char *current = lv_label_get_text(label);
    if (current != NULL && text != NULL && strcmp(current, text) == 0) return;
    lv_label_set_text(label, text == NULL ? "" : text);
}

static void label_right(lv_obj_t *label, int x, int y, int width) {
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
}

static void label_dot(lv_obj_t *label, int width) {
    // LVGL 9 的省略号模式只有在文本高度超过标签高度时才截断：
    // 只设宽度会自适应成多行（列表里就叠成一团）。高度必须钉成一行。
    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    lv_obj_set_size(label, width, lv_font_get_line_height(font));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
}

// 数值到文字：缺数据时统一显示 "--"（缺的是数据，不是 0）。
static bool tel_has(const box_tel_t *tel, uint32_t mask) {
    return (tel->mask & mask) != 0;
}

static void fmt_seconds_smart(char *out, size_t out_size, unsigned seconds) {
    if (seconds == 0) {
        snprintf(out, out_size, "%s", box_str(BOX_STR_SET_NEVER));
    } else if (seconds < 60) {
        format_uint(out, out_size, box_str(BOX_STR_SET_SEC_FMT), seconds);
    } else {
        format_uint(out, out_size, box_str(BOX_STR_SET_MIN_FMT), seconds / 60);
    }
}

static bool page_enabled(int page) {
    if (page == PAGE_NEAR) return s_cfg->page_near != 0;
    if (page == PAGE_EVT) return s_cfg->page_evt != 0;
    return true;
}

static lv_obj_t *body_panel(void) {
    lv_obj_t *panel = lv_obj_create(s_main_scr);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, BT_MARGIN, BT_BODY_Y);
    lv_obj_set_size(panel, BODY_W, BODY_H);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    return panel;
}

// ─── 顶栏 / 标题 / 页脚 ───

static void build_chrome(void) {
    s_brand_aprs = label_new(s_main_scr, &lv_font_montserrat_12, BT_TEXT, "APRS");
    lv_obj_set_style_text_letter_space(s_brand_aprs, 3, 0);
    lv_obj_set_pos(s_brand_aprs, BT_MARGIN, 7);
    s_brand_box = label_new(s_main_scr, &lv_font_montserrat_12, BT_ACCENT, "BOX");
    lv_obj_set_style_text_letter_space(s_brand_box, 3, 0);
    lv_obj_set_pos(s_brand_box, 70, 7);

    s_usb_dot = lv_obj_create(s_main_scr);
    lv_obj_remove_style_all(s_usb_dot);
    lv_obj_set_size(s_usb_dot, 6, 6);
    lv_obj_set_style_radius(s_usb_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_usb_dot, lv_color_hex(BT_DIM), 0);
    lv_obj_set_style_bg_opa(s_usb_dot, LV_OPA_COVER, 0);
    lv_obj_set_pos(s_usb_dot, 146, 11);

    s_battery = label_new(s_main_scr, &lv_font_montserrat_12, BT_MUTED, "--");
    label_right(s_battery, 156, 7, 52);

    bt_hline(s_main_scr, BT_MARGIN, 26, BODY_W, BT_LINE);

    s_title = label_new(s_main_scr, &box_font_20, BT_TEXT, "");
    lv_obj_set_pos(s_title, BT_MARGIN, BT_TITLE_Y);

    for (int i = 0; i < PAGE_COUNT; i++) {
        lv_obj_t *dot = lv_obj_create(s_main_scr);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 5, 5);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(BT_DIM), 0);
        lv_obj_set_pos(dot, 240 - BT_MARGIN - 5 - (PAGE_COUNT - 1 - i) * 11, 42);
        s_page_dots[i] = dot;
    }

    bt_hline(s_main_scr, BT_MARGIN, BT_FOOTER_LINE_Y, BODY_W, BT_LINE);
    s_hint = label_new(s_main_scr, &box_font_12, BT_MUTED, "");
    // 提示行放宽到 232px（x=4..236）：中英文“长按 ↑↓ 翻页”都能放下一行。
    lv_obj_set_pos(s_hint, 4, BT_FOOTER_Y);
    lv_obj_set_width(s_hint, 232);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    label_dot(s_hint, 232);
}

// ─── 仪表页 ───

static void build_dash(void) {
    lv_obj_t *page = s_page_obj[PAGE_DASH];

    s_call = label_new(page, &lv_font_montserrat_24, BT_TEXT, "");
    lv_obj_set_pos(s_call, 0, 0);

    s_fix_dot = lv_obj_create(page);
    lv_obj_remove_style_all(s_fix_dot);
    lv_obj_set_size(s_fix_dot, 6, 6);
    lv_obj_set_style_radius(s_fix_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_fix_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_fix_dot, lv_color_hex(BT_DIM), 0);
    lv_obj_set_pos(s_fix_dot, 0, 42);

    s_fix = label_new(page, &box_font_12, BT_MUTED, "");
    lv_obj_set_pos(s_fix, 12, 36);

    s_unread = label_new(page, &box_font_12, BT_ACCENT, "");
    label_right(s_unread, 128, 36, 80);

    s_meta = label_new(page, &box_font_12, BT_MUTED, "");
    lv_obj_set_pos(s_meta, 0, 54);
    label_dot(s_meta, BODY_W);

    bt_hline(page, 0, 74, BODY_W, BT_LINE);

    s_next_caption = label_new(page, &box_font_12, BT_MUTED,
                               box_str(BOX_STR_DASH_NEXT));
    lv_obj_set_pos(s_next_caption, 0, 78);

    s_ival = label_new(page, &lv_font_montserrat_12, BT_DIM, "");
    label_right(s_ival, 120, 78, 88);

    s_next = label_new(page, &box_font_48, BT_ACCENT, "--:--");
    lv_obj_set_pos(s_next, -1, 102);

    bt_hline(page, 0, 148, BODY_W, BT_LINE);

    static const box_str_id_t labels[6] = {
        BOX_STR_TEL_HR,  BOX_STR_TEL_BAT,  BOX_STR_TEL_TRIP,
        BOX_STR_TEL_ODO, BOX_STR_TEL_STEP, BOX_STR_TEL_ACC,
    };
    for (int i = 0; i < 6; i++) {
        const int row = i / 2;
        const int col = i % 2;
        // 左列：标签 0..48，值右对齐 44..96；右列：标签 108..，值 156..208。
        // 中间至少留 12px，避免出现「--手机电量」这种连在一起的观感。
        const int label_x = col == 0 ? 0 : 108;
        const int value_x = col == 0 ? 44 : 156;
        const int y = 156 + row * 21;
        lv_obj_t *label = label_new(page, &box_font_12, BT_MUTED,
                                    box_str(labels[i]));
        lv_obj_set_pos(label, label_x, y);
        s_tel_value[i] = label_new(page, &lv_font_montserrat_16, BT_TEXT, "--");
        label_right(s_tel_value[i], value_x, y - 1, 52);
    }
}

// 本地倒计时显示（仪表页）。每次调用都按当前时刻重算：
//   剩余 = 手机在到达时刻给的 next_s - 到达后经过的整秒数
// 手机每 5s 发一次 TEL next 会更新锚点（box_state.tel_next_at_ms），即「与手机校准」；
// 两次 TEL 之间由独立定时器每 200ms 调用本函数，保证每秒平滑递减、不按 5s 跳。
static void update_next_label(void) {
    if (s_next == NULL) return;
    const box_tel_t *tel = &s_snap.tel;
    int mode;
    if (!tel_has(tel, BOX_TEL_NEXT)) {
        mode = 0;
    } else if (tel->next_s < 0) {
        mode = 2;
    } else {
        mode = 1;
    }
    if (s_next_mode != mode) {
        s_next_mode = mode;
        if (mode == 2) {
            bt_text(s_next, &box_font_20, BT_ACCENT);
            lv_obj_set_pos(s_next, 0, 108);  // CJK20 在 52px 主数字槽里居中
        } else if (mode == 1) {
            bt_text(s_next, &box_font_48, BT_ACCENT);
            lv_obj_set_pos(s_next, -1, 102);
        } else {
            bt_text(s_next, &box_font_48, BT_DIM);
            lv_obj_set_pos(s_next, -1, 102);
        }
    }
    if (mode == 0) {
        label_set(s_next, "--:--");
    } else if (mode == 2) {
        label_set(s_next, box_str(BOX_STR_DASH_MANUAL));
    } else {
        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        const int remaining =
            box_text_countdown(tel->next_s, s_snap.tel_next_at_ms, now_ms);
        char text[16];
        box_text_duration(text, sizeof(text), remaining);
        label_set(s_next, text);
    }
}

// 独立倒计时定时器：不依赖状态版本变化（TEL 每 5s 才来一次），也不与主 tick 同步。
static void countdown_tick_cb(lv_timer_t *timer) {
    (void)timer;
    if (s_main_scr == NULL || s_page != PAGE_DASH || s_overlay != NULL) return;
    update_next_label();
}

static void refresh_dash(void) {
    char text[64];

    char full[16];
    box_cfg_full_call(s_cfg, full, sizeof(full));
    label_set(s_call, full[0] != '\0' ? full : "--");

    const bool present = s_snap.app.present;
    const bool fix = present && s_snap.app.fix;
    if (present) {
        label_set(s_fix, box_str(fix ? BOX_STR_DASH_FIX_OK : BOX_STR_DASH_FIX_NO));
        lv_obj_set_style_bg_color(s_fix_dot,
                                  lv_color_hex(fix ? BT_OK : BT_DIM), 0);
    } else {
        label_set(s_fix, box_str(BOX_STR_DASH_NO_APP));
        lv_obj_set_style_bg_color(s_fix_dot, lv_color_hex(BT_DIM), 0);
    }

    if (present && s_snap.app.unread > 0) {
        format_int(text, sizeof(text), box_str(BOX_STR_DASH_UNREAD_FMT),
                   s_snap.app.unread);
        label_set(s_unread, text);
        lv_obj_clear_flag(s_unread, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_unread, LV_OBJ_FLAG_HIDDEN);
    }

    // 手机状态：速度 / 航向 / 海拔；未知字段不显示，避免出现假的 0。
    if (!present) {
        label_set(s_meta, box_str(BOX_STR_DASH_WAIT_PHONE));
    } else {
        char meta[96] = {0};
        size_t used = 0;
        if (s_snap.app.has_spd) {
            used += (size_t)snprintf(meta + used, sizeof(meta) - used,
                                     "%.1f km/h", (double)s_snap.app.spd_kmh);
        }
        if (s_snap.app.has_crs) {
            used += (size_t)snprintf(meta + used, sizeof(meta) - used,
                                     "%s%03d%s", used > 0 ? "  ·  " : "",
                                     (int)s_snap.app.crs_deg,
                                     box_str(BOX_STR_DEGREE));
        }
        if (s_snap.app.has_alt) {
            used += (size_t)snprintf(meta + used, sizeof(meta) - used,
                                     "%s%.0fm", used > 0 ? "  ·  " : "",
                                     (double)s_snap.app.alt_m);
        }
        label_set(s_meta, used > 0 ? meta : box_str(BOX_STR_DASH_NO_APP));
    }

    // 下次上报倒计时：-1 = 手动；没收到任何节奏信息时显示 --:--
    const box_tel_t *tel = &s_snap.tel;
    char ival[24] = "";
    if (tel_has(tel, BOX_TEL_IVAL)) {
        snprintf(ival, sizeof(ival), "IVAL %us", tel->ival_s);
    }
    label_set(s_ival, ival);
    // 倒计时交给本地独立计时器逐秒递减（手机每次给 next 重新校准），这里只做首帧。
    update_next_label();

    static const uint32_t masks[6] = {
        BOX_TEL_HR, BOX_TEL_BAT, BOX_TEL_TRIP, BOX_TEL_ODO, BOX_TEL_STEP,
        BOX_TEL_ACC,
    };
    for (int i = 0; i < 6; i++) {
        if (!tel_has(tel, masks[i])) {
            bt_text(s_tel_value[i], &lv_font_montserrat_16, BT_DIM);
            label_set(s_tel_value[i], "--");
            continue;
        }
        bt_text(s_tel_value[i], &lv_font_montserrat_16, BT_TEXT);
        switch (i) {
            case 0:
                snprintf(text, sizeof(text), "%d", tel->hr);
                break;
            case 1:
                snprintf(text, sizeof(text), "%d%%", tel->bat);
                break;
            case 2:
                snprintf(text, sizeof(text), "%.1f", (double)tel->trip_km);
                break;
            case 3:
                snprintf(text, sizeof(text), "%.1f", (double)tel->odo_km);
                break;
            case 4:
                snprintf(text, sizeof(text), "%d", tel->step);
                break;
            default:
                snprintf(text, sizeof(text), "%.0fm", (double)tel->acc_m);
                break;
        }
        label_set(s_tel_value[i], text);
    }
}

// ─── 位置页（手机 POS 喂入）───

static void build_pos(void) {
    lv_obj_t *page = s_page_obj[PAGE_POS];

    lv_obj_t *caption = label_new(page, &box_font_12, BT_MUTED,
                                  box_str(BOX_STR_POS_GRID));
    lv_obj_set_pos(caption, 0, 0);

    s_pos_grid = label_new(page, &box_font_48, BT_DIM, "--");
    lv_obj_set_pos(s_pos_grid, -1, 16);

    s_pos_dot = lv_obj_create(page);
    lv_obj_remove_style_all(s_pos_dot);
    lv_obj_set_size(s_pos_dot, 6, 6);
    lv_obj_set_style_radius(s_pos_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_pos_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_pos_dot, lv_color_hex(BT_DIM), 0);
    lv_obj_set_pos(s_pos_dot, 0, 76);

    s_pos_status = label_new(page, &box_font_12, BT_MUTED, "");
    lv_obj_set_pos(s_pos_status, 12, 70);

    bt_hline(page, 0, 92, BODY_W, BT_LINE);

    static const box_str_id_t labels[5] = {
        BOX_STR_POS_LAT, BOX_STR_POS_LON, BOX_STR_POS_ALT,
        BOX_STR_POS_SPD, BOX_STR_POS_CRS,
    };
    for (int i = 0; i < 5; i++) {
        const int y = 100 + i * 23;
        lv_obj_t *label = label_new(page, &box_font_12, BT_MUTED,
                                    box_str(labels[i]));
        lv_obj_set_pos(label, 0, y + 3);
        s_pos_value[i] = label_new(page, &box_font_16, BT_TEXT, "--");
        label_right(s_pos_value[i], 76, y, BODY_W - 76);
        label_dot(s_pos_value[i], BODY_W - 76);
    }
}

static void refresh_pos(void) {
    char text[64];
    const bool valid = s_snap.pos.valid;

    if (valid) {
        char grid[8];
        box_text_grid(s_snap.pos.lat, s_snap.pos.lon, grid, sizeof(grid));
        bt_text(s_pos_grid, &box_font_48, BT_ACCENT);
        label_set(s_pos_grid, grid);

        const uint32_t age_s = (lv_tick_get() - s_pos_lv_at) / 1000u;
        format_uint(text, sizeof(text), box_str(BOX_STR_POS_FRESH_FMT),
                    (unsigned)age_s);
        label_set(s_pos_status, text);
        lv_obj_set_style_bg_color(s_pos_dot, lv_color_hex(BT_OK), 0);

        const double lat = s_snap.pos.lat;
        const double lon = s_snap.pos.lon;
        const double lat_abs = lat >= 0.0 ? lat : -lat;
        const double lon_abs = lon >= 0.0 ? lon : -lon;
        snprintf(text, sizeof(text), "%.5f%s%c", lat_abs,
                 box_str(BOX_STR_DEGREE), lat >= 0.0 ? 'N' : 'S');
        bt_text(s_pos_value[0], &box_font_16, BT_TEXT);
        label_set(s_pos_value[0], text);
        snprintf(text, sizeof(text), "%.5f%s%c", lon_abs,
                 box_str(BOX_STR_DEGREE), lon >= 0.0 ? 'E' : 'W');
        label_set(s_pos_value[1], text);

        if (s_snap.pos.has_alt) {
            snprintf(text, sizeof(text), "%.1f m", (double)s_snap.pos.alt_m);
            bt_text(s_pos_value[2], &box_font_16, BT_TEXT);
        } else {
            snprintf(text, sizeof(text), "--");
            bt_text(s_pos_value[2], &box_font_16, BT_DIM);
        }
        label_set(s_pos_value[2], text);

        if (s_snap.pos.has_spd) {
            snprintf(text, sizeof(text), "%.1f km/h",
                     (double)s_snap.pos.spd_mps * 3.6);
            bt_text(s_pos_value[3], &box_font_16, BT_TEXT);
        } else {
            snprintf(text, sizeof(text), "--");
            bt_text(s_pos_value[3], &box_font_16, BT_DIM);
        }
        label_set(s_pos_value[3], text);

        if (s_snap.pos.has_crs) {
            snprintf(text, sizeof(text), "%.0f%s", (double)s_snap.pos.crs_deg,
                     box_str(BOX_STR_DEGREE));
            bt_text(s_pos_value[4], &box_font_16, BT_TEXT);
        } else {
            snprintf(text, sizeof(text), "--");
            bt_text(s_pos_value[4], &box_font_16, BT_DIM);
        }
        label_set(s_pos_value[4], text);
    } else {
        bt_text(s_pos_grid, &box_font_48, BT_DIM);
        label_set(s_pos_grid, "--");
        label_set(s_pos_status, box_str(BOX_STR_POS_WAIT));
        lv_obj_set_style_bg_color(s_pos_dot, lv_color_hex(BT_DIM), 0);
        for (int i = 0; i < 5; i++) {
            bt_text(s_pos_value[i], &box_font_16, BT_DIM);
            label_set(s_pos_value[i], "--");
        }
    }
}

// ─── 雷达罗盘页 ───
// 以自己为圆心，把 NEAR 列表里的台站按「方位角 + 距离/量程」画成光点；
// 扫描线缓慢旋转，选中的光点放大，下方显示呼号/距离/方位/年龄/备注。

static lv_obj_t *radar_ring(lv_obj_t *scope, int diameter, uint32_t color) {
    lv_obj_t *ring = lv_obj_create(scope);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, diameter, diameter);
    lv_obj_set_pos(ring, RADAR_CENTER - diameter / 2,
                   RADAR_CENTER - diameter / 2);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ring, 1, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(color), 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
    return ring;
}

static void radar_ray(lv_point_precise_t *points, int degrees) {
    const double rad = (double)degrees * 3.141592653589793 / 180.0;
    points[0].x = RADAR_CENTER;
    points[0].y = RADAR_CENTER;
    points[1].x = RADAR_CENTER + (int)(sin(rad) * RADAR_RANGE_PIXELS);
    points[1].y = RADAR_CENTER - (int)(cos(rad) * RADAR_RANGE_PIXELS);
}

static void radar_update_sweep(void) {
    if (s_radar_sweep == NULL || s_radar_trail == NULL) return;
    radar_ray(s_sweep_pts, s_sweep_deg);
    radar_ray(s_trail_pts, (s_sweep_deg + 360 - 26) % 360);
    lv_line_set_points(s_radar_sweep, s_sweep_pts, 2);
    lv_line_set_points(s_radar_trail, s_trail_pts, 2);
}

static void build_radar(void) {
    lv_obj_t *page = s_page_obj[PAGE_RADAR];

    lv_obj_t *cap = label_new(page, &box_font_12, BT_MUTED,
                              box_str(BOX_STR_RADAR_RANGE));
    lv_obj_set_pos(cap, 0, 0);
    s_radar_range = label_new(page, &lv_font_montserrat_12, BT_MUTED, "");
    // 量程值从 x=42 开始：英文 "Range"（36px）不会与数值贴在一起。
    lv_obj_set_pos(s_radar_range, 42, 0);
    s_radar_count = label_new(page, &box_font_12, BT_MUTED, "");
    label_right(s_radar_count, 108, 0, 100);

    s_radar_scope = lv_obj_create(page);
    lv_obj_remove_style_all(s_radar_scope);
    lv_obj_set_pos(s_radar_scope, 24, 12);
    lv_obj_set_size(s_radar_scope, RADAR_SIZE, RADAR_SIZE);
    lv_obj_set_style_radius(s_radar_scope, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_radar_scope, lv_color_hex(0x0D0F12), 0);
    lv_obj_set_style_bg_opa(s_radar_scope, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_radar_scope, LV_OBJ_FLAG_SCROLLABLE);

    radar_ring(s_radar_scope, 148, BT_LINE);
    radar_ring(s_radar_scope, 98, BT_LINE);
    radar_ring(s_radar_scope, 48, BT_LINE);

    lv_obj_t *hline = lv_obj_create(s_radar_scope);
    lv_obj_remove_style_all(hline);
    lv_obj_set_pos(hline, 6, RADAR_CENTER);
    lv_obj_set_size(hline, RADAR_SIZE - 12, 1);
    lv_obj_set_style_bg_color(hline, lv_color_hex(BT_LINE), 0);
    lv_obj_set_style_bg_opa(hline, LV_OPA_COVER, 0);

    lv_obj_t *vline = lv_obj_create(s_radar_scope);
    lv_obj_remove_style_all(vline);
    lv_obj_set_pos(vline, RADAR_CENTER, 6);
    lv_obj_set_size(vline, 1, RADAR_SIZE - 12);
    lv_obj_set_style_bg_color(vline, lv_color_hex(BT_LINE), 0);
    lv_obj_set_style_bg_opa(vline, LV_OPA_COVER, 0);

    lv_obj_t *north = label_new(s_radar_scope, &lv_font_montserrat_12, BT_DIM, "N");
    lv_obj_set_pos(north, RADAR_CENTER - 4, 4);

    s_radar_trail = lv_line_create(s_radar_scope);
    lv_obj_remove_style_all(s_radar_trail);
    lv_obj_set_pos(s_radar_trail, 0, 0);
    lv_obj_set_size(s_radar_trail, RADAR_SIZE, RADAR_SIZE);
    lv_obj_set_style_line_color(s_radar_trail, lv_color_hex(BT_ACCENT), 0);
    lv_obj_set_style_line_width(s_radar_trail, 2, 0);
    lv_obj_set_style_line_opa(s_radar_trail, LV_OPA_30, 0);

    s_radar_sweep = lv_line_create(s_radar_scope);
    lv_obj_remove_style_all(s_radar_sweep);
    lv_obj_set_pos(s_radar_sweep, 0, 0);
    lv_obj_set_size(s_radar_sweep, RADAR_SIZE, RADAR_SIZE);
    lv_obj_set_style_line_color(s_radar_sweep, lv_color_hex(BT_ACCENT), 0);
    lv_obj_set_style_line_width(s_radar_sweep, 2, 0);
    lv_obj_set_style_line_opa(s_radar_sweep, LV_OPA_COVER, 0);

    for (int i = 0; i < BOX_NEAR_MAX; i++) {
        s_radar_blip[i] = lv_obj_create(s_radar_scope);
        lv_obj_remove_style_all(s_radar_blip[i]);
        lv_obj_set_size(s_radar_blip[i], 6, 6);
        lv_obj_set_style_radius(s_radar_blip[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_radar_blip[i], lv_color_hex(BT_ACCENT), 0);
        lv_obj_set_style_bg_opa(s_radar_blip[i], LV_OPA_COVER, 0);
        lv_obj_add_flag(s_radar_blip[i], LV_OBJ_FLAG_HIDDEN);
    }

    s_radar_empty = label_new(page, &box_font_12, BT_MUTED,
                              box_str(BOX_STR_RADAR_EMPTY));
    lv_obj_set_pos(s_radar_empty, 24, 82);
    lv_obj_set_width(s_radar_empty, RADAR_SIZE);
    lv_obj_set_style_text_align(s_radar_empty, LV_TEXT_ALIGN_CENTER, 0);

    s_radar_call = label_new(page, &lv_font_montserrat_14, BT_TEXT, "");
    lv_obj_set_pos(s_radar_call, 0, 176);
    label_dot(s_radar_call, 96);

    s_radar_meta = label_new(page, &box_font_12, BT_MUTED, "");
    label_right(s_radar_meta, 78, 178, 130);
    label_dot(s_radar_meta, 130);

    // 动态备注用 16px 全量字体。
    s_radar_comment = label_new(page, &box_font_16, BT_DIM, "");
    lv_obj_set_pos(s_radar_comment, 0, 194);
    label_dot(s_radar_comment, BODY_W);

    radar_update_sweep();
}

// 量程：取刚好覆盖最远台站的 1/2/5 档
static int radar_nice_range(int max_m) {
    static const int STEPS[] = {500, 1000, 2000, 5000, 10000, 20000, 50000,
                                100000, 200000};
    for (size_t i = 0; i < sizeof(STEPS) / sizeof(STEPS[0]); i++) {
        if (max_m <= STEPS[i]) return STEPS[i];
    }
    return 200000;
}

static void refresh_radar(void) {
    const int count = s_snap.near_count;
    char text[128];

    if (s_near_sel >= count) s_near_sel = count > 0 ? count - 1 : 0;
    if (s_near_sel < 0) s_near_sel = 0;

    int max_dist = 0;
    for (int i = 0; i < count; i++) {
        if (s_snap.near[i].dist_m > max_dist) max_dist = s_snap.near[i].dist_m;
    }
    // CFG radar（km，0=自动）：固定量程优先；超出量程的台站会贴在罗盘边缘。
    if (s_cfg->radar_km > 0) {
        s_radar_max_m = (int)s_cfg->radar_km * 1000;
    } else {
        s_radar_max_m = radar_nice_range(max_dist);
    }
    box_text_distance(text, sizeof(text), s_radar_max_m);
    label_set(s_radar_range, text);
    if (count > 0) {
        format_uint(text, sizeof(text), box_str(BOX_STR_NEAR_COUNT_FMT),
                    (unsigned)count);
        label_set(s_radar_count, text);
    } else {
        label_set(s_radar_count, "");
    }

    for (int i = 0; i < BOX_NEAR_MAX; i++) {
        if (i >= count) {
            lv_obj_add_flag(s_radar_blip[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const box_station_t *st = &s_snap.near[i];
        if (st->brg_deg < 0 || st->dist_m < 0) {
            // 不知道方位就不猜位置，宁可不画。
            lv_obj_add_flag(s_radar_blip[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        double ratio = (double)st->dist_m / (double)s_radar_max_m;
        if (ratio > 1.0) ratio = 1.0;
        if (ratio < 0.04) ratio = 0.04;
        const int radius = (int)(ratio * RADAR_RANGE_PIXELS);
        const double rad = (double)st->brg_deg * 3.141592653589793 / 180.0;
        const int x = RADAR_CENTER + (int)(sin(rad) * radius);
        const int y = RADAR_CENTER - (int)(cos(rad) * radius);
        const bool selected = i == s_near_sel;
        const int size = selected ? 10 : 6;
        lv_obj_set_size(s_radar_blip[i], size, size);
        lv_obj_set_pos(s_radar_blip[i], x - size / 2, y - size / 2);
        lv_obj_set_style_bg_opa(s_radar_blip[i],
                                selected ? LV_OPA_COVER : LV_OPA_60, 0);
        lv_obj_clear_flag(s_radar_blip[i], LV_OBJ_FLAG_HIDDEN);
    }

    if (count == 0) {
        lv_obj_clear_flag(s_radar_empty, LV_OBJ_FLAG_HIDDEN);
        label_set(s_radar_call, "");
        label_set(s_radar_meta, "");
        label_set(s_radar_comment, "");
    } else {
        lv_obj_add_flag(s_radar_empty, LV_OBJ_FLAG_HIDDEN);
        const box_station_t *st = &s_snap.near[s_near_sel];
        char clean[BOX_STATION_CALL_MAX];
        box_text_sanitize(st->call, clean, sizeof(clean));
        label_set(s_radar_call, clean[0] != '\0' ? clean : "--");
        char dist[16];
        char brg[16];
        char age[16];
        box_text_distance(dist, sizeof(dist), st->dist_m);
        box_text_bearing(brg, sizeof(brg), st->brg_deg);
        box_text_age(age, sizeof(age), st->age_s);
        snprintf(text, sizeof(text), "%s · %s · %s", dist, brg, age);
        label_set(s_radar_meta, text);
        char comment[BOX_STATION_COMMENT_MAX];
        box_text_sanitize(st->comment, comment, sizeof(comment));
        label_set(s_radar_comment,
                  comment[0] != '\0' ? comment : box_str(BOX_STR_NEAR_NO_COMMENT));
    }
    radar_update_sweep();
}

static void radar_tick_cb(lv_timer_t *timer) {
    (void)timer;
    if (s_main_scr == NULL || s_page != PAGE_RADAR) return;
    s_sweep_deg = (s_sweep_deg + 9) % 360;
    radar_update_sweep();
}

// ─── 附近页 ───

static void build_near(void) {
    lv_obj_t *page = s_page_obj[PAGE_NEAR];
    s_near_count = label_new(page, &box_font_12, BT_MUTED, "");
    label_right(s_near_count, 108, 0, 100);

    for (int i = 0; i < NEAR_ROWS; i++) {
        const int y = 20 + i * 36;
        s_near_bar[i] = bt_vline(page, 0, y + 4, 28, BT_ACCENT);
        s_near_call[i] = label_new(page, &lv_font_montserrat_14, BT_TEXT, "");
        lv_obj_set_pos(s_near_call[i], 10, y);
        label_dot(s_near_call[i], 92);
        // 动态备注（可能是中文）用 16px 全量字体：12px 字体只带界面用字。
        s_near_cmt[i] = label_new(page, &box_font_16, BT_MUTED, "");
        lv_obj_set_pos(s_near_cmt[i], 10, y + 16);
        label_dot(s_near_cmt[i], 110);
        s_near_dist[i] = label_new(page, &lv_font_montserrat_14, BT_ACCENT, "");
        label_right(s_near_dist[i], 136, y, 72);
        s_near_meta[i] = label_new(page, &box_font_12, BT_MUTED, "");
        label_right(s_near_meta[i], 124, y + 18, 84);
        label_dot(s_near_meta[i], 84);
    }

    s_near_empty = label_new(page, &box_font_16, BT_MUTED,
                             box_str(BOX_STR_NEAR_EMPTY));
    lv_obj_set_pos(s_near_empty, 0, 78);
    lv_obj_set_width(s_near_empty, BODY_W);
    lv_obj_set_style_text_align(s_near_empty, LV_TEXT_ALIGN_CENTER, 0);
    s_near_empty_sub = label_new(page, &box_font_12, BT_DIM, "USB / APRS");
    lv_obj_set_pos(s_near_empty_sub, 0, 102);
    lv_obj_set_width(s_near_empty_sub, BODY_W);
    lv_obj_set_style_text_align(s_near_empty_sub, LV_TEXT_ALIGN_CENTER, 0);
}

static void set_near_row_visible(int i, bool visible) {
    lv_obj_t *objects[5] = {s_near_bar[i], s_near_call[i], s_near_cmt[i],
                            s_near_dist[i], s_near_meta[i]};
    for (int k = 0; k < 5; k++) {
        if (objects[k] == NULL) continue;
        if (visible) {
            lv_obj_clear_flag(objects[k], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(objects[k], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

// 当前选中台站（给详情浮层用）
static const box_station_t *near_selected(void) {
    if (s_near_sel < 0 || s_near_sel >= s_snap.near_count) return NULL;
    return &s_snap.near[s_near_sel];
}

static void refresh_near(void) {
    const int count = s_snap.near_count;
    char text[64];
    if (count > 0) {
        format_uint(text, sizeof(text), box_str(BOX_STR_NEAR_COUNT_FMT),
                    (unsigned)count);
        label_set(s_near_count, text);
    } else {
        label_set(s_near_count, "");
    }

    if (s_near_sel >= count) s_near_sel = count > 0 ? count - 1 : 0;
    if (s_near_sel < 0) s_near_sel = 0;
    if (s_near_sel < s_near_off) s_near_off = s_near_sel;
    if (s_near_sel >= s_near_off + NEAR_ROWS) s_near_off = s_near_sel - NEAR_ROWS + 1;
    if (s_near_off < 0) s_near_off = 0;

    for (int i = 0; i < NEAR_ROWS; i++) {
        const int index = s_near_off + i;
        if (index >= count) {
            set_near_row_visible(i, false);
            continue;
        }
        set_near_row_visible(i, true);
        const box_station_t *row = &s_snap.near[index];
        char clean[BOX_STATION_CALL_MAX];
        box_text_sanitize(row->call, clean, sizeof(clean));
        label_set(s_near_call[i], clean[0] != '\0' ? clean : "--");

        char comment[BOX_STATION_COMMENT_MAX];
        box_text_sanitize(row->comment, comment, sizeof(comment));
        label_set(s_near_cmt[i], comment[0] != '\0' ? comment
                                                    : box_str(BOX_STR_NEAR_NO_COMMENT));

        box_text_distance(text, sizeof(text), row->dist_m);
        label_set(s_near_dist[i], text);

        char bearing[16];
        char age[16];
        box_text_bearing(bearing, sizeof(bearing), row->brg_deg);
        box_text_age(age, sizeof(age), row->age_s);
        snprintf(text, sizeof(text), "%s · %s", bearing, age);
        label_set(s_near_meta[i], text);

        const bool selected = index == s_near_sel;
        if (selected) {
            lv_obj_clear_flag(s_near_bar[i], LV_OBJ_FLAG_HIDDEN);
            bt_text(s_near_call[i], &lv_font_montserrat_14, BT_TEXT);
        } else {
            lv_obj_add_flag(s_near_bar[i], LV_OBJ_FLAG_HIDDEN);
            bt_text(s_near_call[i], &lv_font_montserrat_14, BT_MUTED);
        }
    }

    if (count == 0) {
        lv_obj_clear_flag(s_near_empty, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_near_empty_sub, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_near_empty, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_near_empty_sub, LV_OBJ_FLAG_HIDDEN);
    }
}

// ─── 事件页 ───

static const char *event_kind_label(const char *kind) {
    if (strcmp(kind, "CMD") == 0) return box_str(BOX_STR_EVT_CMD);
    if (strcmp(kind, "CFG") == 0) return box_str(BOX_STR_EVT_CFG);
    if (strcmp(kind, "ERR") == 0) return box_str(BOX_STR_EVT_ERR);
    if (strcmp(kind, "MSG") == 0) return box_str(BOX_STR_EVT_MSG);
    return kind;
}

static void build_evt(void) {
    lv_obj_t *page = s_page_obj[PAGE_EVT];
    s_evt_counters = label_new(page, &box_font_12, BT_MUTED, "");
    lv_obj_set_pos(s_evt_counters, 0, 0);
    label_dot(s_evt_counters, BODY_W);
    bt_hline(page, 0, 20, BODY_W, BT_LINE);

    for (int i = 0; i < EVT_ROWS; i++) {
        const int y = 28 + i * 36;
        s_evt_kind[i] = label_new(page, &box_font_12, BT_ACCENT, "");
        lv_obj_set_pos(s_evt_kind[i], 0, y + 8);
        // 事件文本列 x=48..156（108px）：英文状态词（Disconnected 等）也能放下。
        s_evt_text[i] = label_new(page, &box_font_16, BT_TEXT, "");
        lv_obj_set_pos(s_evt_text[i], 48, y + 5);
        label_dot(s_evt_text[i], 108);
        s_evt_time[i] = label_new(page, &lv_font_montserrat_12, BT_DIM, "");
        label_right(s_evt_time[i], 160, y + 8, 48);
    }

    s_evt_empty = label_new(page, &box_font_16, BT_MUTED,
                            box_str(BOX_STR_EVT_EMPTY));
    lv_obj_set_pos(s_evt_empty, 0, 78);
    lv_obj_set_width(s_evt_empty, BODY_W);
    lv_obj_set_style_text_align(s_evt_empty, LV_TEXT_ALIGN_CENTER, 0);
}

static void refresh_evt(void) {
    char text[96];
    snprintf(text, sizeof(text), "%s %u  ·  %s %u  ·  %s %u",
             box_str(BOX_STR_EVT_CMD), (unsigned)s_snap.cmd_count,
             box_str(BOX_STR_EVT_CFG), (unsigned)s_snap.cfg_count,
             box_str(BOX_STR_EVT_ERR), (unsigned)s_snap.err_count);
    label_set(s_evt_counters, text);

    const int count = s_snap.evt_count;
    int max_off = count > EVT_ROWS ? count - EVT_ROWS : 0;
    if (s_evt_off > max_off) s_evt_off = max_off;
    if (s_evt_off < 0) s_evt_off = 0;

    for (int i = 0; i < EVT_ROWS; i++) {
        const box_event_t *event = box_state_event_at(&s_snap, (size_t)(s_evt_off + i));
        if (event == NULL) {
            lv_obj_add_flag(s_evt_kind[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_evt_text[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_evt_time[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_evt_kind[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_evt_text[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_evt_time[i], LV_OBJ_FLAG_HIDDEN);

        char clean[BOX_EVENT_TEXT_MAX];
        box_text_sanitize(event->text, clean, sizeof(clean));
        label_set(s_evt_kind[i], event_kind_label(event->kind));
        label_set(s_evt_text[i], clean[0] != '\0' ? clean : "--");
        box_text_duration(text, sizeof(text), (int)event->at_s);
        label_set(s_evt_time[i], text);
    }

    if (count == 0) {
        lv_obj_clear_flag(s_evt_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_evt_empty, LV_OBJ_FLAG_HIDDEN);
    }
}

// ─── 设置页 ───

static const box_str_id_t SET_LABELS[SET_ITEM_COUNT] = {
    BOX_STR_SET_BRIGHT,    BOX_STR_SET_DIM,       BOX_STR_SET_DIM_PCT,
    BOX_STR_SET_SLEEP,     BOX_STR_SET_BEEP,      BOX_STR_SET_BEEP_VOL,
    BOX_STR_SET_PAGE_NEAR, BOX_STR_SET_PAGE_EVT,  BOX_STR_SET_BLE,
    BOX_STR_SET_RESET,     BOX_STR_ABOUT,
};

static void build_set(void) {
    lv_obj_t *page = s_page_obj[PAGE_SET];
    for (int i = 0; i < SET_ROWS; i++) {
        const int y = 4 + i * 30;
        s_set_bar[i] = bt_vline(page, 0, y + 6, 18, BT_ACCENT);
        s_set_label[i] = label_new(page, &box_font_16, BT_TEXT, "");
        lv_obj_set_pos(s_set_label[i], 12, y + 1);
        s_set_value[i] = label_new(page, &box_font_12, BT_ACCENT, "");
        label_right(s_set_value[i], 100, y + 4, 108);
    }
}

static void setting_text(int item, char *out, size_t out_size) {
    switch (item) {
        case SET_BRIGHT:
            snprintf(out, out_size, "%u%%", (unsigned)s_cfg->bright);
            break;
        case SET_DIM:
            fmt_seconds_smart(out, out_size, s_cfg->dim_s);
            break;
        case SET_DIM_PCT:
            snprintf(out, out_size, "%u%%", (unsigned)s_cfg->dim_pct);
            break;
        case SET_SLEEP:
            fmt_seconds_smart(out, out_size, s_cfg->sleep_s);
            break;
        case SET_BEEP:
            snprintf(out, out_size, "%s",
                     box_str(s_cfg->beep ? BOX_STR_SET_ON : BOX_STR_SET_OFF));
            break;
        case SET_BEEP_VOL:
            snprintf(out, out_size, "%u%%", (unsigned)s_cfg->beep_vol);
            break;
        case SET_PAGE_NEAR:
            snprintf(out, out_size, "%s",
                     box_str(s_cfg->page_near ? BOX_STR_SET_ON : BOX_STR_SET_OFF));
            break;
        case SET_PAGE_EVT:
            snprintf(out, out_size, "%s",
                     box_str(s_cfg->page_evt ? BOX_STR_SET_ON : BOX_STR_SET_OFF));
            break;
        case SET_BLE:
            if (!s_cfg->ble) {
                snprintf(out, out_size, "%s", box_str(BOX_STR_SET_OFF));
                break;
            }
            switch (box_ble_state()) {
                case BOX_BLE_STARTING:
                    snprintf(out, out_size, "%s", box_str(BOX_STR_BLE_STARTING));
                    break;
                case BOX_BLE_ADVERTISING:
                    snprintf(out, out_size, "%s", box_str(BOX_STR_BLE_WAIT));
                    break;
                case BOX_BLE_CONNECTED:
                    snprintf(out, out_size, "%s", box_str(BOX_STR_BLE_CONNECTED));
                    break;
                case BOX_BLE_FAILED: {
                    char base[32];
                    format_uint(base, sizeof(base), box_str(BOX_STR_BLE_FAIL_FMT),
                                (unsigned)box_ble_fail_stage());
                    const int rc = box_ble_fail_rc();
                    if (rc != 0) {
                        snprintf(out, out_size, "%s/%d", base, rc);
                    } else {
                        snprintf(out, out_size, "%s", base);
                    }
                    break;
                }
                case BOX_BLE_SKIPPED:
                    format_uint(out, out_size, box_str(BOX_STR_BLE_SKIP_FMT),
                                (unsigned)box_ble_fail_stage());
                    break;
                default:
                    snprintf(out, out_size, "%s", box_str(BOX_STR_SET_ON));
                    break;
            }
            break;
        case SET_RESET:
            snprintf(out, out_size, "%s",
                     box_str(s_reset_confirm ? BOX_STR_SET_RESET_CONFIRM
                                             : BOX_STR_SET_RESET));
            break;
        default:
            snprintf(out, out_size, ">");
            break;
    }
}

static void refresh_set(void) {
    if (s_set_sel < 0) s_set_sel = 0;
    if (s_set_sel >= SET_ITEM_COUNT) s_set_sel = SET_ITEM_COUNT - 1;
    if (s_set_sel < s_set_off) s_set_off = s_set_sel;
    if (s_set_sel >= s_set_off + SET_ROWS) s_set_off = s_set_sel - SET_ROWS + 1;
    if (s_set_off < 0) s_set_off = 0;

    for (int i = 0; i < SET_ROWS; i++) {
        const int item = s_set_off + i;
        if (item >= SET_ITEM_COUNT) {
            lv_obj_add_flag(s_set_bar[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_set_label[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_set_value[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_set_label[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_set_value[i], LV_OBJ_FLAG_HIDDEN);
        const bool selected = item == s_set_sel;
        if (selected) {
            lv_obj_clear_flag(s_set_bar[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_set_bar[i], LV_OBJ_FLAG_HIDDEN);
        }
        label_set(s_set_label[i], box_str(SET_LABELS[item]));
        bt_text(s_set_label[i], &box_font_16, selected ? BT_TEXT : BT_MUTED);

        char value[48];
        setting_text(item, value, sizeof(value));
        label_set(s_set_value[i], value);
        bt_text(s_set_value[i], &box_font_12,
                item == SET_RESET && s_reset_confirm ? BT_ERR : BT_ACCENT);
    }
}

// ─── 浮层：台站详情 / 关于 ───

static void close_overlay(void) {
    if (s_overlay != NULL) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
}

static lv_obj_t *overlay_base(const char *title) {
    close_overlay();
    s_overlay = lv_obj_create(s_main_scr);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_pos(s_overlay, 0, BT_BODY_Y - 4);
    lv_obj_set_size(s_overlay, BT_SCREEN_W, BT_SCREEN_H - BT_BODY_Y + 4);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(BT_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    bt_hline(s_overlay, BT_MARGIN, 0, BODY_W, BT_ACCENT);

    lv_obj_t *label = label_new(s_overlay, &box_font_20, BT_TEXT, title);
    lv_obj_set_pos(label, BT_MARGIN, 14);

    lv_obj_t *hint = label_new(s_overlay, &box_font_12, BT_DIM,
                               box_str(BOX_STR_HINT_DETAIL));
    lv_obj_set_pos(hint, BT_MARGIN, BT_SCREEN_H - BT_BODY_Y - 26);
    lv_obj_set_width(hint, BODY_W);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    return s_overlay;
}

static void overlay_row(int y, const char *name, const char *value,
                        uint32_t color) {
    if (s_overlay == NULL) return;
    lv_obj_t *label = label_new(s_overlay, &box_font_12, BT_MUTED, name);
    lv_obj_set_pos(label, BT_MARGIN, y);
    // 值列从 x=80 开始（宽 128）：给英文标签（Firmware/Protocol…）留足空间。
    lv_obj_t *data = label_new(s_overlay, &box_font_16, color, value);
    label_right(data, 80, y - 4, BODY_W - 72);
    label_dot(data, BODY_W - 72);
}

static void open_detail(const box_station_t *row) {
    if (row == NULL) return;
    s_detail = *row;
    overlay_base(box_str(BOX_STR_DETAIL_TITLE));

    char clean[BOX_STATION_CALL_MAX];
    box_text_sanitize(s_detail.call, clean, sizeof(clean));
    lv_obj_t *call = label_new(s_overlay, &lv_font_montserrat_20, BT_TEXT,
                               clean[0] != '\0' ? clean : "--");
    lv_obj_set_pos(call, BT_MARGIN, 50);
    bt_hline(s_overlay, BT_MARGIN, 82, BODY_W, BT_LINE);

    char value[32];
    box_text_distance(value, sizeof(value), s_detail.dist_m);
    overlay_row(94, box_str(BOX_STR_DETAIL_DIST), value, BT_TEXT);
    box_text_bearing(value, sizeof(value), s_detail.brg_deg);
    overlay_row(120, box_str(BOX_STR_DETAIL_BRG), value, BT_TEXT);
    box_text_age(value, sizeof(value), s_detail.age_s);
    overlay_row(146, box_str(BOX_STR_DETAIL_AGE), value, BT_TEXT);

    bt_hline(s_overlay, BT_MARGIN, 172, BODY_W, BT_LINE);
    lv_obj_t *caption = label_new(s_overlay, &box_font_12, BT_MUTED,
                                  box_str(BOX_STR_DETAIL_COMMENT));
    lv_obj_set_pos(caption, BT_MARGIN, 180);
    char comment[BOX_STATION_COMMENT_MAX];
    box_text_sanitize(s_detail.comment, comment, sizeof(comment));
    lv_obj_t *text = label_new(s_overlay, &box_font_16, BT_TEXT,
                               comment[0] != '\0' ? comment
                                                  : box_str(BOX_STR_NEAR_NO_COMMENT));
    lv_obj_set_pos(text, BT_MARGIN, 194);
    lv_obj_set_size(text, BODY_W, 42);
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
}

static void open_about(void) {
    overlay_base(box_str(BOX_STR_ABOUT));
    char value[48];

    overlay_row(56, box_str(BOX_STR_ABOUT_FW), BOX_FW_VERSION, BT_TEXT);
    overlay_row(82, box_str(BOX_STR_ABOUT_MODEL),
                box_str(BOX_STR_ABOUT_MODEL_NAME), BT_TEXT);
    overlay_row(108, box_str(BOX_STR_ABOUT_PROTO),
                box_str(BOX_STR_ABOUT_PROTO_NAME), BT_TEXT);
    const bool link_usb = s_snap.usb_connected;
    const bool link_ble = s_snap.ble_connected;
    const char *link_text = box_str(BOX_STR_ABOUT_USB_OFF);
    if (link_usb && link_ble) {
        link_text = "USB · BLE";
    } else if (link_usb) {
        link_text = "USB";
    } else if (link_ble) {
        link_text = "BLE";
    }
    overlay_row(134, box_str(BOX_STR_ABOUT_LINK), link_text,
                (link_usb || link_ble) ? BT_OK : BT_MUTED);
    box_text_uptime(value, sizeof(value), lv_tick_get() / 1000u);
    overlay_row(160, box_str(BOX_STR_ABOUT_UPTIME), value, BT_TEXT);
    if (s_heap_kb >= 0) {
        snprintf(value, sizeof(value), "%d KB", s_heap_kb);
        overlay_row(186, box_str(BOX_STR_ABOUT_HEAP), value, BT_TEXT);
    }
    if (s_battery_soc >= 0) {
        snprintf(value, sizeof(value), "%d%%", s_battery_soc);
        overlay_row(212, box_str(BOX_STR_ABOUT_BAT), value, BT_TEXT);
    }
}

// ─── SAY 横幅 ───

static void hide_say(void) {
    if (s_say_panel != NULL) {
        lv_obj_add_flag(s_say_panel, LV_OBJ_FLAG_HIDDEN);
    }
    s_say_visible = false;
}

static void show_say_with(const char *text) {
    if (s_main_scr == NULL) return;
    if (s_say_panel == NULL) {
        s_say_panel = lv_obj_create(s_main_scr);
        lv_obj_remove_style_all(s_say_panel);
        lv_obj_set_pos(s_say_panel, 0, 0);
        lv_obj_set_size(s_say_panel, BT_SCREEN_W, 58);
        lv_obj_set_style_bg_color(s_say_panel, lv_color_hex(BT_SURFACE), 0);
        lv_obj_set_style_bg_opa(s_say_panel, LV_OPA_COVER, 0);
        lv_obj_clear_flag(s_say_panel, LV_OBJ_FLAG_SCROLLABLE);
        bt_vline(s_say_panel, 0, 0, 58, BT_ACCENT);
        lv_obj_t *caption = label_new(s_say_panel, &box_font_12, BT_ACCENT,
                                      box_str(BOX_STR_SAY_CAPTION));
        lv_obj_set_pos(caption, BT_MARGIN, 8);
        s_say_text = label_new(s_say_panel, &box_font_16, BT_TEXT, "");
        lv_obj_set_pos(s_say_text, BT_MARGIN, 26);
        lv_obj_set_width(s_say_text, BODY_W);
        lv_label_set_long_mode(s_say_text, LV_LABEL_LONG_WRAP);
    }
    char clean[BOX_SAY_TEXT_MAX];
    box_text_sanitize(text, clean, sizeof(clean));
    label_set(s_say_text, clean[0] != '\0' ? clean : "--");
    lv_obj_clear_flag(s_say_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_say_panel);
    s_say_visible = true;
    s_say_hide_at = lv_tick_get() + 4500;
}

// ─── 页面切换与刷新 ───

static void refresh_title(void) {
    static const box_str_id_t titles[PAGE_COUNT] = {
        BOX_STR_PAGE_DASH, BOX_STR_PAGE_POS, BOX_STR_PAGE_RADAR,
        BOX_STR_PAGE_NEAR, BOX_STR_PAGE_EVT, BOX_STR_PAGE_SET,
    };
    label_set(s_title, box_str(titles[s_page]));
    for (int i = 0; i < PAGE_COUNT; i++) {
        uint32_t color = BT_DIM;
        if (i == s_page) {
            color = BT_ACCENT;
        } else if (page_enabled(i)) {
            color = BT_MUTED;
        }
        lv_obj_set_style_bg_color(s_page_dots[i], lv_color_hex(color), 0);
    }
}

static void refresh_hint(void) {
    switch (s_page) {
        case PAGE_DASH:
            label_set(s_hint, box_str(BOX_STR_HINT_DASH));
            break;
        case PAGE_POS:
            label_set(s_hint, box_str(BOX_STR_HINT_POS));
            break;
        case PAGE_RADAR:
            label_set(s_hint, box_str(s_snap.near_count > 0
                                          ? BOX_STR_HINT_RADAR
                                          : BOX_STR_HINT_EMPTY_PAGE));
            break;
        case PAGE_NEAR:
            label_set(s_hint, box_str(s_snap.near_count > 0
                                          ? BOX_STR_HINT_NEAR
                                          : BOX_STR_HINT_EMPTY_PAGE));
            break;
        case PAGE_EVT:
            label_set(s_hint, box_str(BOX_STR_HINT_EVT));
            break;
        default:
            label_set(s_hint, box_str(BOX_STR_HINT_SET));
            break;
    }
}

static void refresh_page(int page) {
    refresh_title();
    switch (page) {
        case PAGE_DASH:
            refresh_dash();
            break;
        case PAGE_POS:
            refresh_pos();
            break;
        case PAGE_RADAR:
            refresh_radar();
            break;
        case PAGE_NEAR:
            refresh_near();
            break;
        case PAGE_EVT:
            refresh_evt();
            break;
        default:
            refresh_set();
            break;
    }
    refresh_hint();
}

static void set_page(int page) {
    if (page < 0) page = PAGE_COUNT - 1;
    if (page >= PAGE_COUNT) page = 0;
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (page_enabled(page)) break;
        page = (page + 1) % PAGE_COUNT;
    }
    s_page = page;
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (i == s_page) {
            lv_obj_clear_flag(s_page_obj[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_page_obj[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    refresh_page(s_page);
}

static void page_switch(int delta) {
    int page = s_page;
    for (int step = 0; step < PAGE_COUNT; step++) {
        page = (page + delta + PAGE_COUNT) % PAGE_COUNT;
        if (page_enabled(page)) break;
    }
    set_page(page);
}

// ─── 设置项调整 ───

static uint8_t cycle_u8(uint8_t current, const uint8_t *values, size_t count) {
    size_t index = 0;
    for (size_t i = 0; i < count; i++) {
        if (values[i] == current) {
            index = i;
            break;
        }
    }
    return values[(index + 1) % count];
}

static uint16_t cycle_u16(uint16_t current, const uint16_t *values,
                          size_t count) {
    size_t index = 0;
    for (size_t i = 0; i < count; i++) {
        if (values[i] == current) {
            index = i;
            break;
        }
    }
    return values[(index + 1) % count];
}

static void apply_and_save(void) {
    if (s_hooks.save_cfg != NULL) s_hooks.save_cfg(s_hooks.ctx);
    if (s_hooks.apply_cfg != NULL) s_hooks.apply_cfg(s_hooks.ctx);
}

static void adjust_setting(void) {
    static const uint8_t BRIGHT[] = {30, 50, 70, 85, 100};
    static const uint16_t DIM[] = {0, 15, 30, 60, 120, 300};
    static const uint8_t DIM_PCT[] = {0, 5, 10, 15, 25, 40};
    static const uint16_t SLEEP[] = {0, 30, 60, 300};
    static const uint8_t VOL[] = {0, 25, 50, 75, 100};
    switch (s_set_sel) {
        case SET_BRIGHT:
            s_cfg->bright = cycle_u8(s_cfg->bright, BRIGHT,
                                     sizeof(BRIGHT) / sizeof(BRIGHT[0]));
            break;
        case SET_DIM:
            s_cfg->dim_s = cycle_u16(s_cfg->dim_s, DIM,
                                     sizeof(DIM) / sizeof(DIM[0]));
            break;
        case SET_DIM_PCT:
            s_cfg->dim_pct = cycle_u8(s_cfg->dim_pct, DIM_PCT,
                                      sizeof(DIM_PCT) / sizeof(DIM_PCT[0]));
            break;
        case SET_SLEEP:
            s_cfg->sleep_s = cycle_u16(s_cfg->sleep_s, SLEEP,
                                       sizeof(SLEEP) / sizeof(SLEEP[0]));
            break;
        case SET_BEEP:
            s_cfg->beep = (uint8_t)!s_cfg->beep;
            break;
        case SET_BEEP_VOL:
            s_cfg->beep_vol = cycle_u8(s_cfg->beep_vol, VOL,
                                       sizeof(VOL) / sizeof(VOL[0]));
            break;
        case SET_PAGE_NEAR:
            s_cfg->page_near = (uint8_t)!s_cfg->page_near;
            break;
        case SET_PAGE_EVT:
            s_cfg->page_evt = (uint8_t)!s_cfg->page_evt;
            break;
        case SET_BLE: {
            const box_ble_state_t st = box_ble_state();
            if (!s_cfg->ble) {
                s_cfg->ble = 1;
                box_ble_start();  // 打开并启动
            } else if (st == BOX_BLE_FAILED || st == BOX_BLE_SKIPPED) {
                box_ble_start();  // 重新尝试（失败/上次被跳过）
            } else {
                s_cfg->ble = 0;
                box_ble_set_enabled(false);  // 停止广播并断开
            }
            break;
        }
        case SET_RESET:
            if (!s_reset_confirm) {
                s_reset_confirm = true;
                s_reset_confirm_at = lv_tick_get();
                refresh_set();
                return;
            }
            box_cfg_defaults(s_cfg);
            s_reset_confirm = false;
            break;
        case SET_ABOUT:
            open_about();
            return;
        default:
            return;
    }
    apply_and_save();
    refresh_set();
}

// ─── 定时刷新 ───

static void update_topbar(void) {
    char text[16];
    if (s_battery_soc >= 0) {
        snprintf(text, sizeof(text), "%d%%", s_battery_soc);
    } else {
        snprintf(text, sizeof(text), "--");
    }
    label_set(s_battery, text);
    const bool linked = s_snap.usb_connected || s_snap.ble_connected;
    lv_obj_set_style_bg_color(s_usb_dot, lv_color_hex(linked ? BT_ACCENT : BT_DIM),
                              0);
}

static void tick_cb(lv_timer_t *timer) {
    (void)timer;
    box_state_snapshot(s_state, &s_snap);
    update_topbar();

    if (s_snap.pos_at_ms != s_pos_lv_seen_ms) {
        // POS 刚更新：用 LVGL tick 记下本地时刻，位置页据此算「N 秒前」。
        s_pos_lv_seen_ms = s_snap.pos_at_ms;
        s_pos_lv_at = lv_tick_get();
    }
    if (s_snap.say_seq != s_say_seq_rendered) {
        s_say_seq_rendered = s_snap.say_seq;
        show_say_with(s_snap.say_text);
    }
    if (s_say_visible && lv_tick_get() >= s_say_hide_at) {
        hide_say();
    }
    if (s_reset_confirm && lv_tick_get() - s_reset_confirm_at > 3000) {
        s_reset_confirm = false;
        if (s_page == PAGE_SET) refresh_set();
    }
    if (s_snap.version != s_rendered_version) {
        s_rendered_version = s_snap.version;
        refresh_page(s_page);
    }
    // 蓝牙状态是异步变化的（启动/广播/连接/失败），设置页打开时每 350ms 刷新该项。
    if (s_page == PAGE_SET && s_overlay == NULL) {
        char ble_text[48];
        setting_text(SET_BLE, ble_text, sizeof(ble_text));
        for (int i = 0; i < SET_ROWS; i++) {
            if (s_set_off + i == SET_BLE) {
                label_set(s_set_value[i], ble_text);
                break;
            }
        }
    }
}

// ─── 开机页 ───

static void splash_done_cb(lv_timer_t *timer) {
    lv_timer_delete(timer);
    lv_screen_load(s_main_scr);
    if (s_splash_scr != NULL) {
        lv_obj_delete(s_splash_scr);
        s_splash_scr = NULL;
    }
}

static uint32_t s_prev_boot_stage;

static void build_splash(void) {
    s_splash_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_splash_scr);
    lv_obj_set_style_bg_color(s_splash_scr, lv_color_hex(BT_BG), 0);
    lv_obj_set_style_bg_opa(s_splash_scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_splash_scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *brand = label_new(s_splash_scr, &lv_font_montserrat_24, BT_TEXT,
                                "APRSlocusBOX");
    lv_obj_set_width(brand, BT_SCREEN_W);
    lv_obj_set_style_text_align(brand, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(brand, 0, 122);
    bt_hline(s_splash_scr, BT_SCREEN_W / 2 - 20, 156, 40, BT_ACCENT);

    lv_obj_t *tag = label_new(s_splash_scr, &lv_font_montserrat_12, BT_MUTED,
                              box_str(BOX_STR_BOOT_TAG));
    lv_obj_set_style_text_letter_space(tag, 3, 0);
    lv_obj_set_width(tag, BT_SCREEN_W);
    lv_obj_set_style_text_align(tag, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(tag, 0, 172);

    lv_obj_t *sub = label_new(s_splash_scr, &box_font_12, BT_DIM,
                              box_str(BOX_STR_BRAND_SUB));
    lv_obj_set_width(sub, BT_SCREEN_W);
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(sub, 0, 196);

    if (s_prev_boot_stage > 0) {
        // 上一次启动没跑完：把停住的阶段号留在屏幕上，用户不用接串口也能反馈。
        char text[48];
        format_uint(text, sizeof(text), box_str(BOX_STR_BOOT_STAGE_FMT),
                    s_prev_boot_stage);
        lv_obj_t *diag = label_new(s_splash_scr, &box_font_12, BT_ERR, text);
        lv_obj_set_width(diag, BT_SCREEN_W);
        lv_obj_set_style_text_align(diag, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(diag, 0, 230);
    }
}

// ─── 对外接口 ───

void box_ui_start(box_cfg_t *cfg, box_state_t *state,
                  const box_ui_hooks_t *hooks, uint32_t prev_boot_stage) {
    s_cfg = cfg;
    s_state = state;
    s_prev_boot_stage = prev_boot_stage;
    if (hooks != NULL) s_hooks = *hooks;
    box_state_snapshot(state, &s_snap);
    s_rendered_version = s_snap.version;
    s_say_seq_rendered = s_snap.say_seq;
    s_pos_lv_seen_ms = s_snap.pos_at_ms;
    s_pos_lv_at = lv_tick_get();

    s_main_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_main_scr);
    lv_obj_set_style_bg_color(s_main_scr, lv_color_hex(BT_BG), 0);
    lv_obj_set_style_bg_opa(s_main_scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_main_scr, LV_OBJ_FLAG_SCROLLABLE);

    build_chrome();

    for (int i = 0; i < PAGE_COUNT; i++) {
        s_page_obj[i] = body_panel();
    }
    build_dash();
    build_pos();
    build_radar();
    build_near();
    build_evt();
    build_set();

    build_splash();
    lv_screen_load(s_splash_scr);
    // 正常启动 1.4 秒淡出；上次异常重启则多停 4 秒，让阶段号看得清。
    lv_timer_create(splash_done_cb, s_prev_boot_stage > 0 ? 4000 : 1400, NULL);

    set_page(PAGE_DASH);
    lv_timer_create(tick_cb, 350, NULL);
    // 倒计时独立定时器：200ms 轮询，值只在整秒变化时才真正改字（见 update_next_label）。
    lv_timer_create(countdown_tick_cb, 200, NULL);
    lv_timer_create(radar_tick_cb, 90, NULL);
}

void box_ui_refresh_cfg(void) {
    if (s_main_scr == NULL) return;
    // 串口任务调用：自己拿锁，界面任务里不要重复调用。
    if (!bsp_lvgl_lock(400)) return;
    if (!page_enabled(s_page)) {
        set_page(PAGE_DASH);
    } else {
        refresh_page(s_page);
    }
    bsp_lvgl_unlock();
}

void box_ui_show_say(const char *text) {
    if (!bsp_lvgl_lock(400)) return;
    show_say_with(text);
    bsp_lvgl_unlock();
}

void box_ui_set_battery(int soc) {
    if (!bsp_lvgl_lock(300)) return;
    s_battery_soc = soc;
    update_topbar();
    bsp_lvgl_unlock();
}

void box_ui_set_heap_kb(int heap_kb) {
    if (!bsp_lvgl_lock(300)) return;
    s_heap_kb = heap_kb;
    bsp_lvgl_unlock();
}

static lv_obj_t *overlay_open(void) { return s_overlay; }

// 短按上下键在列表页上的"移动一格"。
static void move_selection(bool up) {
    switch (s_page) {
        case PAGE_NEAR:
            if (up) {
                if (s_near_sel > 0) s_near_sel--;
            } else if (s_near_sel + 1 < s_snap.near_count) {
                s_near_sel++;
            }
            refresh_near();
            refresh_hint();
            break;
        case PAGE_RADAR:
            if (up) {
                if (s_near_sel > 0) s_near_sel--;
            } else if (s_near_sel + 1 < s_snap.near_count) {
                s_near_sel++;
            }
            refresh_radar();
            refresh_hint();
            break;
        case PAGE_EVT:
            if (up) {
                if (s_evt_off > 0) s_evt_off--;
            } else {
                s_evt_off++;
            }
            refresh_evt();
            break;
        case PAGE_SET:
            if (up) {
                if (s_set_sel > 0) s_set_sel--;
            } else if (s_set_sel + 1 < SET_ITEM_COUNT) {
                s_set_sel++;
            }
            refresh_set();
            break;
        default:
            // 仪表 / 位置页没有列表：短按上下键无动作（长按翻页）。
            break;
    }
}

// 短按语义：
//   短按 ↑/↓ ：列表页在页内移动选中项/滚动（雷达=切换信标、附近=切换台站、事件=滚动、
//               设置=选项）；仪表/位置页无动作。
//   短按 OK  ：台站详情（雷达/附近）、调整设置（设置）；其余页无动作。
//   长按 OK  ：关闭浮层 / 回到仪表页。
//   长按 ↑/↓ ：上一页 / 下一页（任何页面；浮层/留言打开时不响应）。
// 按键由 PRESS/RELEASE 自行判定单击（松手即响应），长按由组件的 LONG 事件触发。
static void click_action(int btn) {
    const bool up = btn == BSP_BTN_UP;
    const bool down = btn == BSP_BTN_DOWN;
    const bool ok = btn == BSP_BTN_OK;

    if (ok) {
        if (s_page == PAGE_NEAR || s_page == PAGE_RADAR) {
            open_detail(near_selected());
        } else if (s_page == PAGE_SET) {
            adjust_setting();
        }
        return;
    }
    if (!up && !down) return;
    if (s_page == PAGE_NEAR || s_page == PAGE_RADAR || s_page == PAGE_EVT ||
        s_page == PAGE_SET) {
        move_selection(up);
    }
    // 台站页短按 ↑ 到第一个信标时再按 ↑ 只夹在第一个（不翻页）；空列表短按也无效。
}

// 三键定义（自己按 PRESS/RELEASE 判定单击，不依赖组件的 SINGLE_CLICK/DOUBLE_CLICK）：
//   短按 ↑/↓ ：列表页移动选中项/滚动（雷达切信标、附近切台站、事件滚动、设置选项）
//   短按 OK  ：台站详情 / 调整设置 / 蓝牙开关
//   长按 OK  ：关闭浮层 / 回到仪表页
//   长按 ↑/↓ ：上一页 / 下一页（不占用短按，不会和信标/设置菜单冲突）
void box_ui_handle_key(int btn, int event) {
    if (s_main_scr == NULL) return;

    if (s_say_visible) {
        // 留言横幅：任意键关闭（提示里已写明）。
        if (event == BSP_BTN_PRESS || event == BSP_BTN_CLICK ||
            event == BSP_BTN_DOUBLE || event == BSP_BTN_LONG) {
            hide_say();
            s_pressed_btn = -1;
        }
        return;
    }

    if (event == BSP_BTN_PRESS) {
        s_pressed_btn = btn;
        s_press_at = lv_tick_get();
        s_long_fired = false;
        return;
    }
    if (event == BSP_BTN_LONG) {
        if (s_overlay != NULL) {
            if (btn == BSP_BTN_OK) {
                s_long_fired = true;
                close_overlay();
            }
            return;
        }
        if (btn == BSP_BTN_OK) {
            s_long_fired = true;
            set_page(PAGE_DASH);
        } else if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            s_long_fired = true;
            page_switch(btn == BSP_BTN_UP ? -1 : 1);
        }
        return;
    }
    if (event == BSP_BTN_RELEASE) {
        if (s_pressed_btn != btn) return;
        s_pressed_btn = -1;
        const uint32_t held = lv_tick_get() - s_press_at;
        // 长按已触发 / 达到长按门限：松手不算一次单击。
        if (s_long_fired || held >= BSP_BTN_LONG_PRESS_MS) return;
        if (s_overlay != NULL) {
            if (btn == BSP_BTN_OK) close_overlay();
            return;
        }
        click_action(btn);
        return;
    }
}
