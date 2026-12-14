// main/box_utf8.c
// UTF-8 工具实现。纯函数，无静态状态，可重入。
#include "box_utf8.h"

#include <string.h>

size_t box_utf8_seq_len(uint8_t lead) {
    if (lead < 0x80) return 1;
    if (lead < 0xC2) return 0;  // 续字节或超长编码的首字节
    if (lead < 0xE0) return 2;
    if (lead < 0xF0) return 3;
    if (lead < 0xF5) return 4;
    return 0;
}

static bool continuation(const unsigned char *p, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if ((p[i] & 0xC0u) != 0x80u) return false;
    }
    return true;
}

static size_t decode_at(const unsigned char *p, uint32_t *cp) {
    const size_t len = box_utf8_seq_len(p[0]);
    if (len == 0) {
        *cp = BOX_UTF8_INVALID;
        return 1;
    }
    if (len == 1) {
        *cp = p[0];
        return 1;
    }
    if (!continuation(p + 1, len - 1)) {
        *cp = BOX_UTF8_INVALID;
        return 1;
    }
    uint32_t value = 0;
    switch (len) {
        case 2:
            value = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
            break;
        case 3:
            value = ((uint32_t)(p[0] & 0x0Fu) << 12) |
                    ((uint32_t)(p[1] & 0x3Fu) << 6) | (uint32_t)(p[2] & 0x3Fu);
            if (value < 0x800u || (value >= 0xD800u && value <= 0xDFFFu)) {
                *cp = BOX_UTF8_INVALID;
                return 1;
            }
            break;
        default:
            value = ((uint32_t)(p[0] & 0x07u) << 18) |
                    ((uint32_t)(p[1] & 0x3Fu) << 12) |
                    ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu);
            if (value < 0x10000u || value > 0x10FFFFu) {
                *cp = BOX_UTF8_INVALID;
                return 1;
            }
            break;
    }
    *cp = value;
    return len;
}

bool box_utf8_valid(const char *text) {
    if (text == NULL) return false;
    const unsigned char *p = (const unsigned char *)text;
    while (*p != 0) {
        uint32_t cp = 0;
        const size_t used = decode_at(p, &cp);
        if (cp == BOX_UTF8_INVALID) return false;
        p += used;
    }
    return true;
}

void box_utf8_truncate(const char *text, size_t max_bytes, char *dst,
                       size_t dst_size) {
    if (dst == NULL || dst_size == 0) return;
    if (text == NULL || max_bytes == 0) {
        dst[0] = '\0';
        return;
    }
    const unsigned char *p = (const unsigned char *)text;
    size_t used = 0;
    while (*p != 0) {
        const size_t len = box_utf8_seq_len(p[0]);
        const size_t step = len == 0 ? 1 : len;  // 非法字节原样保留一个字节
        if (used + step > max_bytes || used + step >= dst_size) break;
        memcpy(dst + used, p, step);
        used += step;
        p += step;
    }
    dst[used] = '\0';
}

size_t box_utf8_count(const char *text, size_t *invalid) {
    size_t count = 0;
    size_t bad = 0;
    if (text != NULL) {
        const unsigned char *p = (const unsigned char *)text;
        while (*p != 0) {
            uint32_t cp = 0;
            const size_t used = decode_at(p, &cp);
            if (cp == BOX_UTF8_INVALID) {
                bad++;
            } else {
                count++;
            }
            p += used;
        }
    }
    if (invalid != NULL) *invalid = bad;
    return count;
}

size_t box_utf8_decode(const char *text, uint32_t *cp) {
    uint32_t value = BOX_UTF8_INVALID;
    if (text == NULL || *text == 0) {
        if (cp != NULL) *cp = BOX_UTF8_INVALID;
        return 0;
    }
    const size_t used = decode_at((const unsigned char *)text, &value);
    if (cp != NULL) *cp = value;
    return used;
}

size_t box_utf8_encode(uint32_t cp, char *dst, size_t dst_size) {
    uint8_t buf[4];
    size_t len = 0;
    if (cp <= 0x7Fu) {
        buf[0] = (uint8_t)cp;
        len = 1;
    } else if (cp <= 0x7FFu) {
        buf[0] = (uint8_t)(0xC0u | (cp >> 6));
        buf[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        len = 2;
    } else if (cp >= 0xD800u && cp <= 0xDFFFu) {
        return 0;
    } else if (cp <= 0xFFFFu) {
        buf[0] = (uint8_t)(0xE0u | (cp >> 12));
        buf[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        len = 3;
    } else if (cp <= 0x10FFFFu) {
        buf[0] = (uint8_t)(0xF0u | (cp >> 18));
        buf[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
        buf[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        len = 4;
    } else {
        return 0;
    }
    if (dst == NULL || dst_size < len) return 0;
    memcpy(dst, buf, len);
    return len;
}
