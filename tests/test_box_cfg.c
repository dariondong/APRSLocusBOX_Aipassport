// tests/test_box_cfg.c
// 配置键表的主机测试：默认值、类型校验、规范化、持久化往返。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_cfg.h"

typedef struct {
    char keys[24][24];
    char values[24][64];
    int count;
} fake_store_t;

static bool fake_load(void *ctx, const char *key, char *out, size_t out_size) {
    fake_store_t *store = (fake_store_t *)ctx;
    for (int i = 0; i < store->count; i++) {
        if (strcmp(store->keys[i], key) == 0) {
            snprintf(out, out_size, "%s", store->values[i]);
            return true;
        }
    }
    return false;
}

static bool fake_save(void *ctx, const char *key, const char *value) {
    fake_store_t *store = (fake_store_t *)ctx;
    for (int i = 0; i < store->count; i++) {
        if (strcmp(store->keys[i], key) == 0) {
            snprintf(store->values[i], sizeof(store->values[i]), "%s", value);
            return true;
        }
    }
    if (store->count >= 24) return false;
    snprintf(store->keys[store->count], sizeof(store->keys[0]), "%s", key);
    snprintf(store->values[store->count], sizeof(store->values[0]), "%s", value);
    store->count++;
    return true;
}

static void test_defaults(void) {
    box_cfg_t cfg;
    box_cfg_defaults(&cfg);
    assert(strcmp(cfg.call, "BG7LZQ") == 0);
    assert(cfg.ssid == 9);
    assert(strcmp(cfg.name, "APRSlocusBOX") == 0);
    assert(cfg.bright == 100);
    assert(cfg.dim_s == 60);
    assert(cfg.dim_pct == 15);
    assert(cfg.sleep_s == 120);
    assert(cfg.beep == 1);
    assert(cfg.beep_vol == 60);
    assert(cfg.page_near == 1);
    assert(cfg.page_evt == 1);
    assert(cfg.ble == 1);
    assert(cfg.radar_km == 0);  // 默认自动量程
}

static void test_key_table(void) {
    assert(box_cfg_key_count() == 13);
    assert(strcmp(box_cfg_key_at(0), "call") == 0);
    assert(strcmp(box_cfg_key_at(1), "ssid") == 0);
    assert(strcmp(box_cfg_key_at(2), "name") == 0);
    assert(strcmp(box_cfg_key_at(3), "bright") == 0);
    assert(strcmp(box_cfg_key_at(10), "page_evt") == 0);
    assert(strcmp(box_cfg_key_at(11), "ble") == 0);
    assert(strcmp(box_cfg_key_at(12), "radar") == 0);
    assert(box_cfg_key_at(13) == NULL);
}

static void test_set_numbers(void) {
    box_cfg_t cfg;
    box_cfg_defaults(&cfg);
    char value[64];

    assert(box_cfg_set(&cfg, "ssid", "4") == BOX_CFG_OK);
    assert(cfg.ssid == 4);
    assert(box_cfg_get(&cfg, "ssid", value, sizeof(value)));
    assert(strcmp(value, "4") == 0);

    // 严格解析：前缀数字、负号、空、越界都不能混过去。
    assert(box_cfg_set(&cfg, "ssid", "12abc") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "ssid", "-1") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "ssid", "") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "ssid", "16") == BOX_CFG_BAD_VALUE);
    assert(cfg.ssid == 4);

    assert(box_cfg_set(&cfg, "bright", "20") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "bright", "19") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "bright", "101") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "dim", "0") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "dim", "3600") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "dim", "3601") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "dim_pct", "40") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "dim_pct", "41") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "beep", "0") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "beep", "2") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "ble", "0") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "ble", "2") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "page_near", "1") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "page_near", "2") == BOX_CFG_BAD_VALUE);

    // 雷达量程：0 = 自动，1..500 km。
    assert(box_cfg_set(&cfg, "radar", "0") == BOX_CFG_OK);
    assert(cfg.radar_km == 0);
    assert(box_cfg_set(&cfg, "radar", "25") == BOX_CFG_OK);
    assert(cfg.radar_km == 25);
    assert(box_cfg_get(&cfg, "radar", value, sizeof(value)));
    assert(strcmp(value, "25") == 0);
    assert(box_cfg_set(&cfg, "radar", "500") == BOX_CFG_OK);
    assert(cfg.radar_km == 500);
    assert(box_cfg_set(&cfg, "radar", "501") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "radar", "-1") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "radar", "12km") == BOX_CFG_BAD_VALUE);
    assert(cfg.radar_km == 500);
}

static void test_set_strings(void) {
    box_cfg_t cfg;
    box_cfg_defaults(&cfg);
    char value[64];

    assert(box_cfg_set(&cfg, "call", "bg7lzq") == BOX_CFG_OK);
    assert(strcmp(cfg.call, "BG7LZQ") == 0);
    assert(box_cfg_set(&cfg, "call", "bg7lzq-9") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "call", "AB CD") == BOX_CFG_BAD_VALUE);
    assert(box_cfg_set(&cfg, "call", "") == BOX_CFG_OK);
    assert(strcmp(cfg.call, "") == 0);
    assert(box_cfg_set(&cfg, "call", "12345678") == BOX_CFG_BAD_VALUE);  // 8 字符超长

    assert(box_cfg_set(&cfg, "name", "随身屏") == BOX_CFG_OK);
    assert(strcmp(cfg.name, "随身屏") == 0);
    assert(box_cfg_set(&cfg, "name", "  APRS 屏  ") == BOX_CFG_OK);
    assert(strcmp(cfg.name, "APRS 屏") == 0);
    // 控制字符被剔除，不是整条拒绝。
    assert(box_cfg_set(&cfg, "name", "A\nB\tC") == BOX_CFG_OK);
    assert(strcmp(cfg.name, "ABC") == 0);
    // 非法 UTF-8 拒绝。
    assert(box_cfg_set(&cfg, "name", "A\xFF") == BOX_CFG_BAD_VALUE);
    assert(strcmp(cfg.name, "ABC") == 0);

    assert(box_cfg_set(&cfg, "unknown", "1") == BOX_CFG_UNKNOWN_KEY);
    assert(box_cfg_get(&cfg, "unknown", value, sizeof(value)) == false);
}

static void test_persistence(void) {
    fake_store_t store = {0};
    const box_cfg_store_t backend = {fake_load, fake_save, &store};
    box_cfg_t cfg;
    box_cfg_defaults(&cfg);
    assert(box_cfg_set(&cfg, "bright", "55") == BOX_CFG_OK);
    assert(box_cfg_set(&cfg, "name", "户外屏") == BOX_CFG_OK);
    assert(box_cfg_save_all(&cfg, &backend) == 13);
    assert(store.count == 13);

    box_cfg_t loaded;
    assert(box_cfg_load(&loaded, &backend) == 13);
    assert(loaded.bright == 55);
    assert(strcmp(loaded.name, "户外屏") == 0);

    // 存进去的坏值不能让开机崩：该键回落到默认值。
    snprintf(store.values[1], sizeof(store.values[1]), "%s", "99");  // ssid
    box_cfg_t repaired;
    assert(box_cfg_load(&repaired, &backend) == 12);
    assert(repaired.ssid == 9);

    // 单键保存只写这一项。
    assert(box_cfg_set(&cfg, "beep", "0") == BOX_CFG_OK);
    assert(box_cfg_save_key(&cfg, "beep", &backend));
    assert(strcmp(store.values[7], "0") == 0);  // beep 在键表里的位置
}

static void test_full_call(void) {
    box_cfg_t cfg;
    box_cfg_defaults(&cfg);
    char out[16];
    box_cfg_full_call(&cfg, out, sizeof(out));
    assert(strcmp(out, "BG7LZQ-9") == 0);
    cfg.ssid = 0;
    box_cfg_full_call(&cfg, out, sizeof(out));
    assert(strcmp(out, "BG7LZQ") == 0);
    cfg.call[0] = '\0';
    box_cfg_full_call(&cfg, out, sizeof(out));
    assert(strcmp(out, "") == 0);
}

int main(void) {
    test_defaults();
    test_key_table();
    test_set_numbers();
    test_set_strings();
    test_persistence();
    test_full_call();
    puts("test_box_cfg: PASS");
    return 0;
}
