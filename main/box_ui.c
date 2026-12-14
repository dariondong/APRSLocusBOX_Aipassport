// main/box_ui.c
// APRSlocusBOX 的 240×320 界面：石墨深色 + 单一琥珀强调，细线分隔、无卡片堆叠。
//
// 三键交互模型（分层）：
//   短按 ↑/↓ ：页面内移动（仪表页上直接翻页）
//   短按 OK  ：确认/详情/调整
//   长按 OK  ：回仪表页
//   长按 ↑/↓ ：上一页 / 下一页
// 顶部圆点指示页，底部一行提示当前上下文可做的动作。
#include "box_ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp_button.h"
#include "bsp_display.h"
#include "box_text.h"
#include "box_theme.h"
#include "box_ui_strings.h"
#include "lvgl.h"

enum { PAGE_DASH = 0, PAGE_NEAR, PAGE_EVT, PAGE_SET, PAGE_COUNT };

#define NEAR_ROWS 6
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

// 按住 UP/DOWN 连续滚动（长按不再翻页/返回）
#define HOLD_REPEAT_DELAY_MS 420u
#define HOLD_REPEAT_PERIOD_MS 110u
static int s_held_btn = -1;
static uint32_t s_hold_started;
static uint32_t s_hold_last;
static void hold_repeat_cb(lv_timer_t *timer);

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
    lv_obj_set_pos(s_hint, BT_MARGIN, BT_FOOTER_Y);
    lv_obj_set_width(s_hint, BODY_W);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    label_dot(s_hint, BODY_W);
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

    s_next = label_new(page, &lv_font_montserrat_48, BT_ACCENT, "--:--");
    lv_obj_set_pos(s_next, -1, 94);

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
    if (tel_has(tel, BOX_TEL_NEXT) && tel->next_s < 0) {
        bt_text(s_next, &box_font_20, BT_ACCENT);
        lv_obj_set_pos(s_next, 0, 108);  // CJK20 在 52px 主数字槽里居中
        label_set(s_next, box_str(BOX_STR_DASH_MANUAL));
    } else if (tel_has(tel, BOX_TEL_NEXT)) {
        bt_text(s_next, &lv_font_montserrat_48, BT_ACCENT);
        lv_obj_set_pos(s_next, -1, 94);
        box_text_duration(text, sizeof(text), tel->next_s);
        label_set(s_next, text);
    } else {
        bt_text(s_next, &lv_font_montserrat_48, BT_DIM);
        lv_obj_set_pos(s_next, -1, 94);
        label_set(s_next, "--:--");
    }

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

// ─── 附近页 ───

static void build_near(void) {
    lv_obj_t *page = s_page_obj[PAGE_NEAR];
    s_near_count = label_new(page, &box_font_12, BT_MUTED, "");
    label_right(s_near_count, 108, 0, 100);

    for (int i = 0; i < NEAR_ROWS; i++) {
        const int y = 20 + i * 32;
        s_near_bar[i] = bt_vline(page, 0, y + 5, 22, BT_ACCENT);
        s_near_call[i] = label_new(page, &lv_font_montserrat_14, BT_TEXT, "");
        lv_obj_set_pos(s_near_call[i], 10, y);
        label_dot(s_near_call[i], 92);
        s_near_cmt[i] = label_new(page, &box_font_12, BT_MUTED, "");
        lv_obj_set_pos(s_near_cmt[i], 10, y + 17);
        label_dot(s_near_cmt[i], 122);
        s_near_dist[i] = label_new(page, &lv_font_montserrat_14, BT_ACCENT, "");
        label_right(s_near_dist[i], 136, y, 72);
        s_near_meta[i] = label_new(page, &box_font_12, BT_MUTED, "");
        label_right(s_near_meta[i], 116, y + 17, 92);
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
        s_evt_text[i] = label_new(page, &box_font_16, BT_TEXT, "");
        lv_obj_set_pos(s_evt_text[i], 52, y + 5);
        label_dot(s_evt_text[i], 104);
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
    BOX_STR_SET_PAGE_NEAR, BOX_STR_SET_PAGE_EVT,  BOX_STR_SET_RESET,
    BOX_STR_ABOUT,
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
    lv_obj_t *data = label_new(s_overlay, &box_font_16, color, value);
    label_right(data, 76, y - 4, BODY_W - 68);
    label_dot(data, BODY_W - 68);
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
    overlay_row(134, box_str(BOX_STR_ABOUT_USB),
                box_str(s_snap.usb_connected ? BOX_STR_ABOUT_USB_ON
                                             : BOX_STR_ABOUT_USB_OFF),
                s_snap.usb_connected ? BT_OK : BT_MUTED);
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
        BOX_STR_PAGE_DASH, BOX_STR_PAGE_NEAR, BOX_STR_PAGE_EVT, BOX_STR_PAGE_SET,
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
        case PAGE_NEAR:
            label_set(s_hint, box_str(s_snap.near_count > 0 ? BOX_STR_HINT_NEAR
                                                           : BOX_STR_HINT_NEAR_EMPTY));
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
    lv_obj_set_style_bg_color(
        s_usb_dot, lv_color_hex(s_snap.usb_connected ? BT_ACCENT : BT_DIM), 0);
}

static void tick_cb(lv_timer_t *timer) {
    (void)timer;
    box_state_snapshot(s_state, &s_snap);
    update_topbar();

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
    build_near();
    build_evt();
    build_set();

    build_splash();
    lv_screen_load(s_splash_scr);
    // 正常启动 1.4 秒淡出；上次异常重启则多停 4 秒，让阶段号看得清。
    lv_timer_create(splash_done_cb, s_prev_boot_stage > 0 ? 4000 : 1400, NULL);

    set_page(PAGE_DASH);
    lv_timer_create(tick_cb, 350, NULL);
    lv_timer_create(hold_repeat_cb, 70, NULL);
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

// 上下键在列表页上的"移动一格"（短按与按住重复共用）。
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
            // 仪表页：按住上下键不翻页（翻页只认短按）。
            break;
    }
}

static void hold_repeat_cb(lv_timer_t *timer) {
    (void)timer;
    if (s_held_btn < 0) return;
    if (s_say_visible || s_overlay != NULL) {
        s_held_btn = -1;
        return;
    }
    const uint32_t now = lv_tick_get();
    if (now - s_hold_started < HOLD_REPEAT_DELAY_MS) return;
    if (now - s_hold_last < HOLD_REPEAT_PERIOD_MS) return;
    s_hold_last = now;
    move_selection(s_held_btn == BSP_BTN_UP);
}

void box_ui_handle_key(int btn, int event) {
    if (s_main_scr == NULL) return;

    if (s_say_visible) {
        // 留言横幅：任意键关闭（提示里已写明）。
        if (event == BSP_BTN_CLICK || event == BSP_BTN_LONG) hide_say();
        if (event == BSP_BTN_RELEASE) s_held_btn = -1;
        return;
    }
    if (overlay_open() != NULL) {
        // 浮层只认 OK（短按或长按）返回：上下键不再意外把详情页关掉。
        if ((event == BSP_BTN_CLICK || event == BSP_BTN_LONG) && btn == BSP_BTN_OK) {
            close_overlay();
        } else if (event == BSP_BTN_RELEASE) {
            s_held_btn = -1;
        }
        return;
    }

    if (event == BSP_BTN_PRESS) {
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            s_held_btn = btn;
            s_hold_started = lv_tick_get();
            s_hold_last = s_hold_started;
        }
        return;
    }
    if (event == BSP_BTN_RELEASE) {
        s_held_btn = -1;
        return;
    }
    if (event == BSP_BTN_LONG) {
        // 长按 OK 回仪表页；上下键的长按交给按住连续滚动，不再翻页/返回。
        if (btn == BSP_BTN_OK) set_page(PAGE_DASH);
        return;
    }
    if (event != BSP_BTN_CLICK) return;

    s_held_btn = -1;
    const bool up = btn == BSP_BTN_UP;
    const bool down = btn == BSP_BTN_DOWN;
    const bool ok = btn == BSP_BTN_OK;

    if (s_page == PAGE_DASH) {
        if (up) {
            page_switch(-1);
        } else if (down) {
            page_switch(1);
        } else if (ok && page_enabled(PAGE_NEAR)) {
            set_page(PAGE_NEAR);
        }
        return;
    }
    if (s_page == PAGE_NEAR && ok) {
        open_detail(near_selected());
        return;
    }
    if (s_page == PAGE_SET && ok) {
        adjust_setting();
        return;
    }
    if (up || down) {
        move_selection(up);
    }
}
