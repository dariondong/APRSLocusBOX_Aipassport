// main/box_beep.c
// ES8311 提示音：16 kHz 单声道 16 bit，两段短音 + 淡入淡出避免爆音。
//
// 音频初始化是懒加载的：只在真的要响的时候才开 codec/I2S，失败一次就永久
// 关闭（板上没有音频也照常工作，不反复重试拖慢启动）。
#include "box_beep.h"

#include <math.h>
#include <string.h>

#include "bsp_audio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "box_beep";
#define BEEP_SAMPLE_RATE 16000
#define BEEP_MAX_SAMPLES 1600  // 100 ms

static QueueHandle_t s_requests;
static volatile uint8_t s_volume = 60;
static bool s_audio_ready;
static bool s_audio_failed;
static int16_t s_pcm[BEEP_MAX_SAMPLES];

static size_t render_tone(size_t offset, int frequency, int milliseconds,
                          int amplitude) {
    const size_t samples =
        (size_t)(BEEP_SAMPLE_RATE / 1000 * milliseconds);
    const size_t fade = (size_t)(BEEP_SAMPLE_RATE / 1000 * 6);  // 6ms 淡入淡出
    for (size_t i = 0; i < samples && offset + i < BEEP_MAX_SAMPLES; i++) {
        const double phase =
            2.0 * 3.141592653589793 * frequency * (double)i / BEEP_SAMPLE_RATE;
        double envelope = 1.0;
        if (i < fade) envelope = (double)i / (double)fade;
        if (samples - i < fade) envelope = (double)(samples - i) / (double)fade;
        s_pcm[offset + i] = (int16_t)(sin(phase) * envelope * amplitude);
    }
    return samples;
}

static void beep_task(void *argument) {
    (void)argument;
    for (;;) {
        bool request = false;
        if (xQueueReceive(s_requests, &request, portMAX_DELAY) != pdTRUE) continue;
        if (!request || s_volume == 0 || s_audio_failed) continue;
        if (!s_audio_ready) {
            if (bsp_audio_init() != ESP_OK) {
                ESP_LOGW(TAG, "音频初始化失败，提示音关闭");
                s_audio_failed = true;
                continue;
            }
            if (bsp_audio_set_format(BEEP_SAMPLE_RATE, 16, 1) != ESP_OK) {
                ESP_LOGW(TAG, "音频格式设置失败，提示音关闭");
                s_audio_failed = true;
                continue;
            }
            s_audio_ready = true;
        }
        bsp_audio_set_volume(s_volume);
        // 两段上行的短音：听起来像"叮-咚"，比单音更清楚但不吵。
        size_t samples = render_tone(0, 1180, 55, 7000);
        samples += render_tone(samples, 1560, 70, 7000);
        (void)bsp_audio_write(s_pcm, samples * sizeof(int16_t));
    }
}

void box_beep_init(uint8_t volume) {
    s_volume = volume;
    if (s_requests != NULL) return;
    s_requests = xQueueCreate(4, sizeof(bool));
    if (s_requests == NULL) {
        ESP_LOGW(TAG, "提示音队列创建失败");
        return;
    }
    if (xTaskCreate(beep_task, "box_beep", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "提示音任务创建失败");
        vQueueDelete(s_requests);
        s_requests = NULL;
    }
}

void box_beep_set_volume(uint8_t volume) { s_volume = volume; }

void box_beep_request(void) {
    if (s_requests == NULL) return;
    const bool request = true;
    (void)xQueueSend(s_requests, &request, 0);
}
