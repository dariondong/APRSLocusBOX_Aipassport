// main/box_text.c
#include "box_text.h"

#include <stdio.h>
#include <string.h>

#include "box_font_coverage.h"
#include "box_ui_strings.h"
#include "box_utf8.h"

bool box_font_has_glyph(uint32_t cp) {
    size_t low = 0;
    size_t high = BOX_FONT_COVERAGE_COUNT;
    while (low < high) {
        const size_t mid = low + (high - low) / 2;
        if (box_font_coverage[mid] < cp) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low < BOX_FONT_COVERAGE_COUNT && box_font_coverage[low] == cp;
}

size_t box_text_sanitize(const char *text, char *out, size_t out_size) {
    if (out == NULL || out_size == 0) return 0;
    out[0] = '\0';
    if (text == NULL) return 0;
    size_t used = 0;
    bool last_space = true;  // 丢掉开头空格
    const char *cursor = text;
    while (*cursor != '\0') {
        uint32_t cp = 0;
        const size_t step = box_utf8_decode(cursor, &cp);
        if (step == 0) break;
        cursor += step;
        char encoded[4];
        size_t length = 0;
        if (cp == BOX_UTF8_INVALID) {
            // 非法字节序列：给一个明确可见的占位符，而不是静默吞掉。
            encoded[0] = '?';
            length = 1;
            last_space = false;
        } else if (cp < 0x20u || cp == 0x7Fu) {
            if (last_space) continue;
            encoded[0] = ' ';
            length = 1;
            last_space = true;
        } else if (!box_font_has_glyph(cp)) {
            encoded[0] = '?';
            length = 1;
            last_space = false;
        } else {
            if (cp == ' ') {
                if (last_space) continue;
                last_space = true;
            } else {
                last_space = false;
            }
            length = box_utf8_encode(cp, encoded, sizeof(encoded));
            if (length == 0) continue;
        }
        if (used + length + 1 >= out_size) break;
        memcpy(out + used, encoded, length);
        used += length;
    }
    // 去掉末尾留下的空格（追加写法会保留一个尾空格，列表里很难看）。
    while (used > 0 && out[used - 1] == ' ') used--;
    out[used] = '\0';
    return used;
}

size_t box_text_distance(char *out, size_t out_size, int meters) {
    if (out == NULL || out_size == 0) return 0;
    if (meters < 0) return (size_t)snprintf(out, out_size, "-");
    if (meters < 1000) return (size_t)snprintf(out, out_size, "%dm", meters);
    return (size_t)snprintf(out, out_size, "%.1fkm", meters / 1000.0);
}

size_t box_text_bearing(char *out, size_t out_size, int degrees) {
    if (out == NULL || out_size == 0) return 0;
    if (degrees < 0) return (size_t)snprintf(out, out_size, "-");
    return (size_t)snprintf(out, out_size, "%03d%s", degrees % 360,
                            box_str(BOX_STR_DEGREE));
}

size_t box_text_age(char *out, size_t out_size, int seconds) {
    if (out == NULL || out_size == 0) return 0;
    if (seconds < 0 || seconds > 86400) return (size_t)snprintf(out, out_size, "-");
    if (seconds < 60) return (size_t)snprintf(out, out_size, "%ds", seconds);
    if (seconds < 3600) return (size_t)snprintf(out, out_size, "%dm", seconds / 60);
    return (size_t)snprintf(out, out_size, "%dh", seconds / 3600);
}

size_t box_text_duration(char *out, size_t out_size, int seconds) {
    if (out == NULL || out_size == 0) return 0;
    if (seconds < 0) return (size_t)snprintf(out, out_size, "-");
    if (seconds >= 3600) {
        return (size_t)snprintf(out, out_size, "%d:%02d:%02d", seconds / 3600,
                                (seconds % 3600) / 60, seconds % 60);
    }
    return (size_t)snprintf(out, out_size, "%02d:%02d", seconds / 60, seconds % 60);
}

int box_text_countdown(int next_s, uint32_t anchor_ms, uint32_t now_ms) {
    if (next_s < 0) return -1;  // 手动模式
    // 无符号差：49.7 天回绕时依然得到正确的经过毫秒数。
    const uint32_t elapsed_s = (uint32_t)(now_ms - anchor_ms) / 1000u;
    if (elapsed_s >= (uint32_t)next_s) return 0;
    return next_s - (int)elapsed_s;
}

// 本地化格式串只有一个 %u：手写替换，避免非字面量格式串。
static size_t format_uint(char *out, size_t out_size, const char *fmt,
                          unsigned first, unsigned second) {
    const char *marker = strstr(fmt, "%u");
    if (marker == NULL) return (size_t)snprintf(out, out_size, "%s", fmt);
    char prefix[48];
    const size_t prefix_len = (size_t)(marker - fmt);
    const size_t copy =
        prefix_len < sizeof(prefix) - 1 ? prefix_len : sizeof(prefix) - 1;
    memcpy(prefix, fmt, copy);
    prefix[copy] = '\0';
    const char *rest = marker + 2;
    const char *second_marker = strstr(rest, "%u");
    if (second_marker == NULL) {
        return (size_t)snprintf(out, out_size, "%s%u%s", prefix, first, rest);
    }
    char middle[32];
    const size_t middle_len = (size_t)(second_marker - rest);
    const size_t middle_copy = middle_len < sizeof(middle) - 1
                                   ? middle_len
                                   : sizeof(middle) - 1;
    memcpy(middle, rest, middle_copy);
    middle[middle_copy] = '\0';
    return (size_t)snprintf(out, out_size, "%s%u%s%u%s", prefix, first, middle,
                            second, second_marker + 2);
}

size_t box_text_uptime(char *out, size_t out_size, uint32_t seconds) {
    if (out == NULL || out_size == 0) return 0;
    if (seconds < 60) {
        return format_uint(out, out_size, box_str(BOX_STR_UPTIME_S_FMT),
                           (unsigned)seconds, 0);
    }
    if (seconds < 3600) {
        return format_uint(out, out_size, box_str(BOX_STR_UPTIME_M_FMT),
                           (unsigned)(seconds / 60), 0);
    }
    return format_uint(out, out_size, box_str(BOX_STR_UPTIME_HM_FMT),
                       (unsigned)(seconds / 3600),
                       (unsigned)((seconds % 3600) / 60));
}

void box_text_grid(double lat, double lon, char *out, size_t out_size) {
    if (out == NULL || out_size == 0) return;
    if (lat < -90.0) lat = -90.0;
    if (lat > 90.0) lat = 90.0;
    if (lon < -180.0) lon = -180.0;
    if (lon > 180.0) lon = 180.0;
    double x = lon + 180.0;
    double y = lat + 90.0;
    const int field_lon = (int)(x / 20.0);
    const int field_lat = (int)(y / 10.0);
    x -= field_lon * 20.0;
    y -= field_lat * 10.0;
    const int square_lon = (int)(x / 2.0);
    const int square_lat = (int)(y / 1.0);
    x -= square_lon * 2.0;
    y -= square_lat * 1.0;
    int sub_lon = (int)(x * 12.0 / 1.0);
    int sub_lat = (int)(y * 24.0 / 1.0);
    if (sub_lon > 23) sub_lon = 23;
    if (sub_lat > 23) sub_lat = 23;
    snprintf(out, out_size, "%c%c%d%d%c%c", 'A' + field_lon, 'A' + field_lat,
             square_lon, square_lat, 'A' + sub_lon, 'A' + sub_lat);
}
