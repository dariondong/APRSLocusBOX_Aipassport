// main/box_proto.c
// APRSlocusBOX 串口行协议实现（设备侧）。
//
// 设计约束（来自手机端 lib/box.dart 的真实行为）：
//   * 手机连上后只发一条 `CFG` 回读，没有握手/没有版本协商；
//   * `CFG k=v` 必须有可见结果：成功回 `OK` + `EVT CFG k`，失败回 `EVT ERR …`；
//   * 高频数据行（POS/APP/TEL/NEAR）不需要回执，回了只会刷满手机日志；
//   * 手机把 `unknown…` / `usage…` 开头的行当错误记，所以未知命令要如实回。
#include "box_proto.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "box_ui_strings.h"
#include "box_utf8.h"

#define KEYWORD_MAX 12
#define VALUE_MAX 64

static const char *skip_spaces(const char *text) {
    while (*text == ' ' || *text == '\t') text++;
    return text;
}

static bool next_token(const char **cursor, char *out, size_t out_size) {
    const char *p = skip_spaces(*cursor);
    if (*p == '\0') return false;
    size_t used = 0;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        if (used + 1 < out_size) out[used++] = *p;
        p++;
    }
    out[used] = '\0';
    *cursor = p;
    return true;
}

static bool parse_int(const char *text, long *out) {
    if (text == NULL || *text == '\0') return false;
    char *end = NULL;
    const long value = strtol(text, &end, 10);
    if (end == text || *end != '\0') return false;
    if (out != NULL) *out = value;
    return true;
}

static bool parse_float(const char *text, float *out) {
    if (text == NULL || *text == '\0') return false;
    char *end = NULL;
    const double value = strtod(text, &end);
    if (end == text || *end != '\0') return false;
    if (out != NULL) *out = (float)value;
    return true;
}

static bool keyword_is(const char *keyword, const char *expected) {
    while (*keyword != '\0' && *expected != '\0') {
        char a = *keyword++;
        char b = *expected++;
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return *keyword == '\0' && *expected == '\0';
}

// 回一行：统一在这里裁剪到协议上限，避免某条中文备注把整行撑爆。
static void write_line(box_proto_t *proto, const char *fmt, ...) {
    if (proto == NULL || proto->io.write == NULL) return;
    char raw[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(raw, sizeof(raw), fmt, args);
    va_end(args);
    char line[BOX_TX_LINE_MAX + 1];
    box_utf8_truncate(raw, BOX_TX_LINE_MAX, line, sizeof(line));
    proto->io.write(proto->io.ctx, line);
}

static void device_event(box_proto_t *proto, const char *kind, const char *text) {
    if (proto == NULL || proto->state == NULL) return;
    box_state_add_event(proto->state, kind, text, proto->now_ms / 1000u);
}

static void event_text(box_proto_t *proto, const char *kind,
                       box_str_id_t text_id) {
    device_event(proto, kind, box_str(text_id));
}

// CFG 回读：逐行 `CFG key=value`，手机端按 key 覆盖本地显示。
// 密码类键（本应用没有）应回 ***；这里统一走 box_cfg_get，以后加密码键只需改那层。
static void emit_cfg_table(box_proto_t *proto) {
    const size_t count = box_cfg_key_count();
    for (size_t i = 0; i < count; i++) {
        const char *key = box_cfg_key_at(i);
        char value[VALUE_MAX];
        if (!box_cfg_get(proto->cfg, key, value, sizeof(value))) continue;
        write_line(proto, "CFG %s=%s", key, value);
    }
    event_text(proto, "CFG", BOX_STR_EV_CFG_READ);
}

static void handle_cfg(box_proto_t *proto, const char *rest) {
    rest = skip_spaces(rest);
    if (*rest == '\0' || strcmp(rest, "?") == 0) {
        emit_cfg_table(proto);
        return;
    }
    const char *equals = strchr(rest, '=');
    if (equals == NULL) {
        write_line(proto, "usage: CFG [<key>=<value>]");
        return;
    }
    // key：等号左侧去掉首尾空白；value：等号右侧去掉首尾空白（字符串值内部空格保留）。
    const char *key_begin = skip_spaces(rest);
    const char *key_end = equals;
    while (key_end > key_begin && (key_end[-1] == ' ' || key_end[-1] == '\t')) {
        key_end--;
    }
    char key[KEYWORD_MAX + 1];
    const size_t key_len = (size_t)(key_end - key_begin);
    if (key_len == 0 || key_len > KEYWORD_MAX) {
        write_line(proto, "usage: CFG <key>=<value>");
        return;
    }
    memcpy(key, key_begin, key_len);
    key[key_len] = '\0';

    const char *value_begin = skip_spaces(equals + 1);
    size_t value_len = strlen(value_begin);
    while (value_len > 0) {
        const char last = value_begin[value_len - 1];
        if (last != ' ' && last != '\t') break;
        value_len--;
    }
    char value[VALUE_MAX];
    box_utf8_truncate(value_begin, sizeof(value) - 1, value, sizeof(value));
    if (strlen(value) < value_len) {
        // 值超长：不静默截断（会把 name 写成半截），按非法值拒绝。
        write_line(proto, "EVT ERR bad-value %s", key);
        box_state_note_error(proto->state);
        device_event(proto, "ERR", "value too long");
        return;
    }

    const box_cfg_result_t result = box_cfg_set(proto->cfg, key, value);
    if (result == BOX_CFG_UNKNOWN_KEY) {
        write_line(proto, "unknown key %s", key);
        box_state_note_error(proto->state);
        device_event(proto, "ERR", box_str(BOX_STR_EV_UNKNOWN_CMD));
        return;
    }
    if (result == BOX_CFG_BAD_VALUE) {
        write_line(proto, "EVT ERR bad-value %s", key);
        box_state_note_error(proto->state);
        device_event(proto, "ERR", box_str(BOX_STR_EV_BAD_VALUE));
        return;
    }

    if (proto->store != NULL) {
        box_cfg_save_key(proto->cfg, key, proto->store);
    }
    write_line(proto, "OK");
    write_line(proto, "EVT CFG %s", key);
    box_state_note_cfg_change(proto->state);
    char detail[BOX_EVENT_TEXT_MAX];
    char current[VALUE_MAX];
    if (box_cfg_get(proto->cfg, key, current, sizeof(current))) {
        snprintf(detail, sizeof(detail), "%s=%s", key, current);
    } else {
        snprintf(detail, sizeof(detail), "%s", key);
    }
    device_event(proto, "CFG", detail);
    if (proto->io.cfg_changed != NULL) {
        proto->io.cfg_changed(proto->io.ctx, key);
    }
}

static void handle_pos(box_proto_t *proto, const char *rest) {
    rest = skip_spaces(rest);
    if (keyword_is(rest, "OFF")) {
        box_state_apply_pos(proto->state, true, NULL);
        return;
    }
    // 位置参数按顺序解析，中间项不能跳过（缺高度就不发速度/航向）。
    float values[5];
    size_t count = 0;
    const char *cursor = rest;
    char token[24];
    while (count < 5 && next_token(&cursor, token, sizeof(token))) {
        float parsed = 0.0f;
        if (!parse_float(token, &parsed)) {
            write_line(proto, "EVT ERR bad-value pos");
            box_state_note_error(proto->state);
            return;
        }
        values[count++] = parsed;
    }
    if (count < 2 || values[0] < -90.0f || values[0] > 90.0f ||
        values[1] < -180.0f || values[1] > 180.0f) {
        write_line(proto, "EVT ERR bad-value pos");
        box_state_note_error(proto->state);
        return;
    }
    box_pos_t pos;
    memset(&pos, 0, sizeof(pos));
    pos.valid = true;
    pos.lat = values[0];
    pos.lon = values[1];
    if (count >= 3) {
        pos.has_alt = true;
        pos.alt_m = values[2];
    }
    if (count >= 4) {
        pos.has_spd = true;
        pos.spd_mps = values[3];
    }
    if (count >= 5) {
        pos.has_crs = true;
        pos.crs_deg = values[4];
    }
    const bool first = !proto->state->pos.valid;
    box_state_apply_pos(proto->state, false, &pos);
    box_state_mark_recv(proto->state, BOX_RECV_POS, proto->now_ms);
    if (first) event_text(proto, "POS", BOX_STR_EV_POS);
}

static void handle_app(box_proto_t *proto, const char *rest) {
    const char *cursor = rest;
    char token[24];
    box_app_t app;
    memset(&app, 0, sizeof(app));
    if (!next_token(&cursor, token, sizeof(token))) return;
    if (!parse_float(token, &app.spd_kmh)) return;
    app.has_spd = app.spd_kmh >= 0.0f;
    if (!next_token(&cursor, token, sizeof(token))) return;
    if (!parse_float(token, &app.crs_deg)) return;
    app.has_crs = app.crs_deg >= 0.0f;
    if (!next_token(&cursor, token, sizeof(token))) return;
    if (!parse_float(token, &app.alt_m)) return;
    app.has_alt = app.alt_m >= 0.0f;
    long fix = 0;
    long up = 0;
    long unread = 0;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &fix)) return;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &up)) return;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &unread)) return;
    app.present = true;
    app.fix = fix == 1;
    app.is_up = up == 1;
    app.unread = unread > 0 ? (int)unread : 0;
    const box_app_effect_t effect = box_state_apply_app(proto->state, &app);
    box_state_mark_recv(proto->state, BOX_RECV_APP, proto->now_ms);
    if (effect.first) event_text(proto, "APP", BOX_STR_EV_APP);
    if (effect.unread_added > 0) {
        char detail[BOX_EVENT_TEXT_MAX];
        snprintf(detail, sizeof(detail), "%s +%d", box_str(BOX_STR_EV_NEW_MSG),
                 effect.unread_added);
        device_event(proto, "MSG", detail);
        if (proto->cfg->beep != 0 && proto->io.beep != NULL) {
            proto->io.beep(proto->io.ctx);
        }
    }
    if (effect.fix_transition > 0) {
        event_text(proto, "FIX", BOX_STR_EV_FIX_OK);
    } else if (effect.fix_transition < 0) {
        event_text(proto, "FIX", BOX_STR_EV_FIX_LOST);
    }
}

static void tel_apply_token(box_tel_t *tel, const char *key, const char *value) {
    long ivalue = 0;
    float fvalue = 0.0f;
    if (strcmp(key, "hr") == 0) {
        if (parse_int(value, &ivalue) && ivalue > 0) {
            tel->hr = (int)ivalue;
            tel->mask |= BOX_TEL_HR;
        }
    } else if (strcmp(key, "bat") == 0) {
        if (parse_int(value, &ivalue) && ivalue >= 0) {
            tel->bat = (int)ivalue;
            tel->mask |= BOX_TEL_BAT;
        }
    } else if (strcmp(key, "trip") == 0) {
        if (parse_float(value, &fvalue)) {
            tel->trip_km = fvalue;
            tel->mask |= BOX_TEL_TRIP;
        }
    } else if (strcmp(key, "odo") == 0) {
        if (parse_float(value, &fvalue)) {
            tel->odo_km = fvalue;
            tel->mask |= BOX_TEL_ODO;
        }
    } else if (strcmp(key, "next") == 0) {
        if (parse_int(value, &ivalue)) {
            tel->next_s = (int)ivalue;
            tel->mask |= BOX_TEL_NEXT;
        }
    } else if (strcmp(key, "ival") == 0) {
        if (parse_int(value, &ivalue) && ivalue > 0) {
            tel->ival_s = (int)ivalue;
            tel->mask |= BOX_TEL_IVAL;
        }
    } else if (strcmp(key, "step") == 0) {
        if (parse_int(value, &ivalue) && ivalue >= 0) {
            tel->step = (int)ivalue;
            tel->mask |= BOX_TEL_STEP;
        }
    } else if (strcmp(key, "acc") == 0) {
        if (parse_float(value, &fvalue) && fvalue > 0.0f) {
            tel->acc_m = fvalue;
            tel->mask |= BOX_TEL_ACC;
        }
    } else if (strcmp(key, "guard") == 0) {
        if (parse_int(value, &ivalue)) {
            tel->guard = ivalue != 0 ? 1 : 0;
            tel->mask |= BOX_TEL_GUARD;
        }
    }
    // 不认识的键静默忽略：应用以后加字段不用改固件。
}

static void handle_tel(box_proto_t *proto, const char *rest) {
    box_tel_t tel;
    memset(&tel, 0, sizeof(tel));
    const char *cursor = rest;
    char token[40];
    while (next_token(&cursor, token, sizeof(token))) {
        char *equals = strchr(token, '=');
        if (equals == NULL) continue;
        *equals = '\0';
        tel_apply_token(&tel, token, equals + 1);
    }
    if (tel.mask == 0) return;
    box_state_apply_tel(proto->state, &tel);
    if (tel.mask & BOX_TEL_NEXT) {
        // 带 next 的 TEL 才算一次「手机校准」；倒计时以本机到达时刻为锚点。
        box_state_mark_tel_next(proto->state, proto->now_ms);
    }
    box_state_mark_recv(proto->state, BOX_RECV_TEL, proto->now_ms);
}

static void handle_near(box_proto_t *proto, const char *rest) {
    const char *cursor = rest;
    char token[32];
    long total = 0;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &total)) {
        return;
    }
    if (total <= 0) {
        box_state_apply_near_begin(proto->state, 0);
        return;
    }
    long idx = 0;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &idx)) return;
    if (idx <= 0 || idx > total) return;
    box_station_t row;
    memset(&row, 0, sizeof(row));
    if (!next_token(&cursor, token, sizeof(token))) return;
    box_utf8_truncate(token, sizeof(row.call) - 1, row.call, sizeof(row.call));
    long dist = -1;
    long brg = -1;
    long age = -1;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &dist)) return;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &brg)) return;
    if (!next_token(&cursor, token, sizeof(token)) || !parse_int(token, &age)) return;
    row.dist_m = (int)dist;
    row.brg_deg = (int)brg;
    row.age_s = (int)age;
    // 备注是行尾剩余部分（可含空格）；换行由传输层处理，控制字符替换成空格。
    const char *comment = skip_spaces(cursor);
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)comment; *p != 0; p++) {
        const char c = (*p < 0x20u) ? ' ' : (char)*p;
        if (used + 1 < sizeof(row.comment)) {
            row.comment[used++] = c;
        }
    }
    row.comment[used] = '\0';
    box_utf8_truncate(row.comment, sizeof(row.comment) - 1, row.comment,
                      sizeof(row.comment));
    box_state_apply_near_row(proto->state, (int)total, (int)idx, &row);
    if (idx == total) {
        box_state_mark_recv(proto->state, BOX_RECV_NEAR, proto->now_ms);
        char detail[BOX_EVENT_TEXT_MAX];
        snprintf(detail, sizeof(detail), "%s %u", box_str(BOX_STR_EV_NEAR_UPDATE),
                 (unsigned)proto->state->near_count);
        device_event(proto, "NEAR", detail);
    }
}

static void handle_say(box_proto_t *proto, const char *rest) {
    rest = skip_spaces(rest);
    if (*rest == '\0') {
        write_line(proto, "usage: SAY <text>");
        return;
    }
    box_state_set_say(proto->state, rest);
    if (proto->io.say != NULL) proto->io.say(proto->io.ctx, rest);
    write_line(proto, "OK");
    device_event(proto, "SAY", rest);
}

static void handle_unknown(box_proto_t *proto, const char *keyword) {
    write_line(proto, "unknown %s", keyword);
    box_state_note_error(proto->state);
    char detail[BOX_EVENT_TEXT_MAX];
    snprintf(detail, sizeof(detail), "%s %s", box_str(BOX_STR_EV_UNKNOWN_CMD),
             keyword);
    device_event(proto, "ERR", detail);
}

void box_proto_init(box_proto_t *proto, box_cfg_t *cfg,
                    const box_cfg_store_t *store, box_state_t *state) {
    if (proto == NULL) return;
    memset(proto, 0, sizeof(*proto));
    proto->cfg = cfg;
    proto->store = store;
    proto->state = state;
    memset(&proto->io, 0, sizeof(proto->io));
}

void box_proto_set_io(box_proto_t *proto, const box_proto_io_t *io) {
    if (proto == NULL || io == NULL) return;
    proto->io = *io;
}

void box_proto_set_now(box_proto_t *proto, uint32_t now_ms) {
    if (proto != NULL) proto->now_ms = now_ms;
}

void box_proto_emit_boot(box_proto_t *proto) {
    if (proto == NULL) return;
    write_line(proto, "[boot] APRSlocusBOX %s", BOX_FW_VERSION);
    event_text(proto, "BOOT", BOX_STR_EV_BOOT);
}

void box_proto_handle_line(box_proto_t *proto, const char *line) {
    if (proto == NULL || proto->state == NULL) return;
    if (line == NULL) return;
    line = skip_spaces(line);
    if (*line == '\0') return;

    box_state_note_command(proto->state);
    box_state_note_line(proto->state, proto->now_ms);

    char keyword[KEYWORD_MAX + 1];
    size_t key_len = 0;
    const char *p = line;
    while (*p != '\0' && *p != ' ' && *p != '\t' && key_len < KEYWORD_MAX) {
        keyword[key_len++] = *p++;
    }
    keyword[key_len] = '\0';
    const char *rest = p;

    if (keyword_is(keyword, "CFG") || keyword_is(keyword, "CFG?")) {
        // `CFG?` 是新固件的兼容写法，等价于不带参数的 CFG 回读。
        handle_cfg(proto, keyword_is(keyword, "CFG?") ? "" : rest);
    } else if (keyword_is(keyword, "BEACON") || keyword_is(keyword, "STATUS") ||
               keyword_is(keyword, "NET")) {
        // 本机是外接显示屏，没有射频也没有 APRS-IS 后端：如实告诉手机失败原因。
        write_line(proto, "EVT ERR no-radio");
        box_state_note_error(proto->state);
        event_text(proto, "ERR", BOX_STR_EV_NO_RADIO);
    } else if (keyword_is(keyword, "CLEAR")) {
        box_state_clear_stations(proto->state);
        write_line(proto, "OK");
        event_text(proto, "CMD", BOX_STR_EV_CLEAR);
        if (proto->io.clear != NULL) proto->io.clear(proto->io.ctx);
    } else if (keyword_is(keyword, "TEST")) {
        write_line(proto, "selftest OK");
        event_text(proto, "CMD", BOX_STR_EV_TEST);
        if (proto->io.self_test != NULL) proto->io.self_test(proto->io.ctx);
    } else if (keyword_is(keyword, "REBOOT")) {
        write_line(proto, "OK");
        event_text(proto, "CMD", BOX_STR_EV_REBOOT);
        if (proto->io.reboot != NULL) proto->io.reboot(proto->io.ctx);
    } else if (keyword_is(keyword, "SAY")) {
        handle_say(proto, rest);
    } else if (keyword_is(keyword, "POS")) {
        handle_pos(proto, rest);
    } else if (keyword_is(keyword, "APP")) {
        handle_app(proto, rest);
    } else if (keyword_is(keyword, "TEL")) {
        handle_tel(proto, rest);
    } else if (keyword_is(keyword, "NEAR")) {
        handle_near(proto, rest);
    } else {
        handle_unknown(proto, keyword);
    }
}

void box_proto_feed(box_proto_t *proto, const uint8_t *data, size_t size) {
    if (proto == NULL || data == NULL) return;
    for (size_t i = 0; i < size; i++) {
        const uint8_t byte = data[i];
        if (byte == '\n' || byte == '\r') {
            if (proto->overflow) {
                proto->dropped_long++;
                // 只在第一次与之后每 64 行提示一次：串口接错时日志不能被刷满。
                if (proto->dropped_long == 1 || (proto->dropped_long % 64) == 0) {
                    device_event(proto, "ERR", box_str(BOX_STR_EV_LINE_LONG));
                }
            } else if (proto->len > 0) {
                proto->line[proto->len] = '\0';
                box_proto_handle_line(proto, proto->line);
            }
            proto->len = 0;
            proto->overflow = false;
            continue;
        }
        if (proto->overflow) continue;
        if (proto->len < BOX_RX_LINE_MAX) {
            proto->line[proto->len++] = (char)byte;
        } else {
            proto->overflow = true;
            proto->len = 0;
        }
    }
}
