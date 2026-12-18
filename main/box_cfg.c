// main/box_cfg.c
// APRSlocusBOX 配置键表与校验实现。
#include "box_cfg.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "box_utf8.h"

typedef enum {
    CFG_T_STR = 0,  // 以 NUL 结尾的文本
    CFG_T_U8,
    CFG_T_U16,
} cfg_type_t;

typedef struct {
    const char *key;
    cfg_type_t type;
    size_t offset;
    size_t size;      // CFG_T_STR 的缓冲区大小
    uint32_t min;     // 数值下限
    uint32_t max;     // 数值上限
} cfg_key_t;

// 键表顺序 = 手机端 `CFG` 回读的显示顺序。只增不改：删键/改名会让用户
// 已经存在盒子里的设置失去归属。
static const cfg_key_t KEYS[] = {
    {"call", CFG_T_STR, offsetof(box_cfg_t, call), BOX_CFG_CALL_MAX, 0, 0},
    {"ssid", CFG_T_U8, offsetof(box_cfg_t, ssid), 0, 0, 15},
    {"name", CFG_T_STR, offsetof(box_cfg_t, name), BOX_CFG_NAME_MAX, 0, 0},
    {"bright", CFG_T_U8, offsetof(box_cfg_t, bright), 0, 20, 100},
    {"dim", CFG_T_U16, offsetof(box_cfg_t, dim_s), 0, 0, 3600},
    {"dim_pct", CFG_T_U8, offsetof(box_cfg_t, dim_pct), 0, 0, 40},
    {"sleep", CFG_T_U16, offsetof(box_cfg_t, sleep_s), 0, 0, 3600},
    {"beep", CFG_T_U8, offsetof(box_cfg_t, beep), 0, 0, 1},
    {"beep_vol", CFG_T_U8, offsetof(box_cfg_t, beep_vol), 0, 0, 100},
    {"page_near", CFG_T_U8, offsetof(box_cfg_t, page_near), 0, 0, 1},
    {"page_evt", CFG_T_U8, offsetof(box_cfg_t, page_evt), 0, 0, 1},
    {"ble", CFG_T_U8, offsetof(box_cfg_t, ble), 0, 0, 1},
    // 雷达固定量程（km）。追加在末尾，保持已有键的下标/持久化不变。
    // 0 = 自动（按最远台站取 1/2/5 档）；1..500 = 固定量程。
    {"radar", CFG_T_U16, offsetof(box_cfg_t, radar_km), 0, 0, 500},
};

#define KEY_COUNT (sizeof(KEYS) / sizeof(KEYS[0]))

static const cfg_key_t *find_key(const char *key) {
    if (key == NULL) return NULL;
    for (size_t i = 0; i < KEY_COUNT; i++) {
        if (strcmp(KEYS[i].key, key) == 0) return &KEYS[i];
    }
    return NULL;
}

void box_cfg_defaults(box_cfg_t *cfg) {
    if (cfg == NULL) return;
    memset(cfg, 0, sizeof(*cfg));
    // 出厂值偏向"拿起来就能用"：呼号留空占位、背光全亮、60 秒变暗、
    // 120 秒息屏、提示音开。手机端首次回读就能看到一组非空配置。
    snprintf(cfg->call, sizeof(cfg->call), "%s", "BG7LZQ");
    cfg->ssid = 9;
    snprintf(cfg->name, sizeof(cfg->name), "%s", "APRSlocusBOX");
    cfg->bright = 100;
    cfg->dim_s = 60;
    cfg->dim_pct = 15;
    cfg->sleep_s = 120;
    cfg->beep = 1;
    cfg->beep_vol = 60;
    cfg->page_near = 1;
    cfg->page_evt = 1;
    cfg->ble = 1;
    cfg->radar_km = 0;  // 自动量程
}

size_t box_cfg_key_count(void) { return KEY_COUNT; }

const char *box_cfg_key_at(size_t index) {
    if (index >= KEY_COUNT) return NULL;
    return KEYS[index].key;
}

static bool parse_u32(const char *text, uint32_t *out) {
    if (text == NULL || *text == '\0') return false;
    uint32_t value = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') return false;
        if (value > 100000u) return false;  // 远超任何键的上限，先挡住溢出
        value = value * 10u + (uint32_t)(*p - '0');
    }
    *out = value;
    return true;
}

static bool valid_call(const char *text) {
    if (text == NULL) return false;
    const size_t len = strlen(text);
    if (len > BOX_CFG_CALL_MAX - 1) return false;
    for (size_t i = 0; i < len; i++) {
        const char c = text[i];
        const bool digit = c >= '0' && c <= '9';
        const bool upper = c >= 'A' && c <= 'Z';
        if (!digit && !upper) return false;
    }
    return true;
}

// 显示名：合法 UTF-8、不超过缓冲、去掉 ASCII 控制字符与首尾空白；允许中文。
static bool normalize_name(const char *text, char *out, size_t out_size) {
    if (text == NULL) return false;
    if (!box_utf8_valid(text)) return false;
    if (strlen(text) >= out_size) return false;
    size_t used = 0;
    const unsigned char *p = (const unsigned char *)text;
    while (*p != 0) {
        if (*p < 0x20u || *p == 0x7Fu) {
            p++;
            continue;
        }
        out[used++] = (char)*p++;
    }
    out[used] = '\0';
    // 首尾空白会让顶栏与「关于」的排版出现诡异的缩进，统一裁掉。
    size_t begin = 0;
    while (out[begin] == ' ') begin++;
    size_t end = used;
    while (end > begin && out[end - 1] == ' ') end--;
    const size_t length = end - begin;
    if (begin > 0) memmove(out, out + begin, length);
    out[length] = '\0';
    return true;
}

bool box_cfg_get(const box_cfg_t *cfg, const char *key, char *out,
                 size_t out_size) {
    if (out != NULL && out_size > 0) out[0] = '\0';
    if (cfg == NULL || out == NULL || out_size == 0) return false;
    const cfg_key_t *item = find_key(key);
    if (item == NULL) return false;
    const uint8_t *base = (const uint8_t *)cfg;
    switch (item->type) {
        case CFG_T_STR: {
            const char *value = (const char *)(base + item->offset);
            snprintf(out, out_size, "%s", value);
            return true;
        }
        case CFG_T_U8: {
            const uint8_t value = *(const uint8_t *)(base + item->offset);
            snprintf(out, out_size, "%u", (unsigned)value);
            return true;
        }
        case CFG_T_U16: {
            const uint16_t value = *(const uint16_t *)(base + item->offset);
            snprintf(out, out_size, "%u", (unsigned)value);
            return true;
        }
        default:
            return false;
    }
}

box_cfg_result_t box_cfg_set(box_cfg_t *cfg, const char *key,
                             const char *value) {
    if (cfg == NULL || key == NULL || value == NULL) return BOX_CFG_BAD_VALUE;
    const cfg_key_t *item = find_key(key);
    if (item == NULL) return BOX_CFG_UNKNOWN_KEY;
    uint8_t *base = (uint8_t *)cfg;

    if (item->type == CFG_T_STR) {
        char *slot = (char *)(base + item->offset);
        if (strcmp(item->key, "call") == 0) {
            char upper[BOX_CFG_CALL_MAX];
            size_t i = 0;
            for (; value[i] != '\0'; i++) {
                if (i >= sizeof(upper) - 1) return BOX_CFG_BAD_VALUE;
                upper[i] = (char)toupper((unsigned char)value[i]);
            }
            upper[i] = '\0';
            if (!valid_call(upper)) return BOX_CFG_BAD_VALUE;
            snprintf(slot, item->size, "%s", upper);
            return BOX_CFG_OK;
        }
        if (strcmp(item->key, "name") == 0) {
            char cleaned[BOX_CFG_NAME_MAX];
            if (!normalize_name(value, cleaned, sizeof(cleaned))) {
                return BOX_CFG_BAD_VALUE;
            }
            snprintf(slot, item->size, "%s", cleaned);
            return BOX_CFG_OK;
        }
        return BOX_CFG_BAD_VALUE;
    }

    uint32_t number = 0;
    if (!parse_u32(value, &number)) return BOX_CFG_BAD_VALUE;
    if (number < item->min || number > item->max) return BOX_CFG_BAD_VALUE;
    if (item->type == CFG_T_U8) {
        *(uint8_t *)(base + item->offset) = (uint8_t)number;
    } else {
        *(uint16_t *)(base + item->offset) = (uint16_t)number;
    }
    return BOX_CFG_OK;
}

size_t box_cfg_load(box_cfg_t *cfg, const box_cfg_store_t *store) {
    if (cfg == NULL) return 0;
    box_cfg_defaults(cfg);
    if (store == NULL || store->load == NULL) return 0;
    size_t restored = 0;
    for (size_t i = 0; i < KEY_COUNT; i++) {
        char value[BOX_CFG_NAME_MAX + 8];
        if (!store->load(store->ctx, KEYS[i].key, value, sizeof(value))) {
            continue;
        }
        if (box_cfg_set(cfg, KEYS[i].key, value) == BOX_CFG_OK) restored++;
    }
    return restored;
}

size_t box_cfg_save_all(const box_cfg_t *cfg, const box_cfg_store_t *store) {
    if (cfg == NULL || store == NULL || store->save == NULL) return 0;
    size_t saved = 0;
    for (size_t i = 0; i < KEY_COUNT; i++) {
        char value[BOX_CFG_NAME_MAX + 8];
        if (!box_cfg_get(cfg, KEYS[i].key, value, sizeof(value))) continue;
        if (store->save(store->ctx, KEYS[i].key, value)) saved++;
    }
    return saved;
}

bool box_cfg_save_key(const box_cfg_t *cfg, const char *key,
                      const box_cfg_store_t *store) {
    if (cfg == NULL || key == NULL) return false;
    if (store == NULL || store->save == NULL) return false;
    char value[BOX_CFG_NAME_MAX + 8];
    if (!box_cfg_get(cfg, key, value, sizeof(value))) return false;
    return store->save(store->ctx, key, value);
}

void box_cfg_full_call(const box_cfg_t *cfg, char *out, size_t out_size) {
    if (out == NULL || out_size == 0) return;
    out[0] = '\0';
    if (cfg == NULL || cfg->call[0] == '\0') return;
    if (cfg->ssid == 0) {
        snprintf(out, out_size, "%s", cfg->call);
    } else {
        snprintf(out, out_size, "%s-%u", cfg->call, (unsigned)cfg->ssid);
    }
}
