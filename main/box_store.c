// main/box_store.c
#include "box_store.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "box_store";
#define BOX_NVS_NAMESPACE "aprsbox"

typedef struct {
    nvs_handle_t handle;
    bool ready;
} box_nvs_store_t;

static box_nvs_store_t s_nvs;

static bool nvs_load(void *ctx, const char *key, char *out, size_t out_size) {
    box_nvs_store_t *store = (box_nvs_store_t *)ctx;
    if (store == NULL || !store->ready || key == NULL || out == NULL ||
        out_size == 0) {
        return false;
    }
    size_t length = out_size;
    const esp_err_t err = nvs_get_str(store->handle, key, out, &length);
    if (err != ESP_OK) return false;
    return true;
}

static bool nvs_save(void *ctx, const char *key, const char *value) {
    box_nvs_store_t *store = (box_nvs_store_t *)ctx;
    if (store == NULL || !store->ready || key == NULL || value == NULL) {
        return false;
    }
    if (nvs_set_str(store->handle, key, value) != ESP_OK) return false;
    if (nvs_commit(store->handle) != ESP_OK) return false;
    return true;
}

esp_err_t box_store_init(box_cfg_store_t *store) {
    if (store == NULL) return ESP_ERR_INVALID_ARG;
    memset(&s_nvs, 0, sizeof(s_nvs));
    store->load = nvs_load;
    store->save = nvs_save;
    store->ctx = &s_nvs;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // 分区被别的固件写过：按可恢复数据处理，擦后重建（配置回默认）。
        ESP_LOGW(TAG, "NVS 需要重建：%s", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS 初始化失败：%s，配置将不持久", esp_err_to_name(err));
        return err;
    }
    err = nvs_open(BOX_NVS_NAMESPACE, NVS_READWRITE, &s_nvs.handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS 命名空间打开失败：%s", esp_err_to_name(err));
        return err;
    }
    s_nvs.ready = true;
    return ESP_OK;
}
