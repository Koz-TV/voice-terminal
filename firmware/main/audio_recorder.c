#include "audio_recorder.h"
#include "app_config.h"
#include "ui.h"

#include "driver/i2s_std.h"
#include "i2c_bus.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "soc/soc_caps.h"
#include <string.h>

#define REC_DONE_BIT BIT0

typedef struct {
    audio_recording_t* rec;
    bool stop;
} rec_ctx_t;

static const char* TAG = "audio_rec";
static i2s_chan_handle_t s_i2s_rx;
static bool s_inited;
static bool s_recording;
static bool s_rx_enabled;
static EventGroupHandle_t s_events;
static rec_ctx_t s_ctx;

static size_t record_max_bytes(void) {
    return (size_t)((APP_PCM_SAMPLE_RATE * 2 * APP_RECORD_MAX_MS) / 1000);
}

static size_t record_min_bytes(void) {
    return (size_t)((APP_PCM_SAMPLE_RATE * 2 * APP_RECORD_MIN_MS) / 1000);
}

static uint8_t* alloc_record_buffer(size_t requested, size_t min_bytes, size_t* out_cap) {
    if (!out_cap) {
        return NULL;
    }
    *out_cap = 0;
    size_t cap = requested;
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (largest >= min_bytes) {
        if (cap > largest) {
            cap = largest;
        }
        uint8_t* buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf) {
            *out_cap = cap;
            ESP_LOGI(TAG, "Record buffer cap %u bytes (PSRAM)", (unsigned)cap);
            return buf;
        }
    }

    largest = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
    if (largest < min_bytes) {
        return NULL;
    }
    if (cap > largest) {
        cap = largest;
    }
    uint8_t* buf = heap_caps_malloc(cap, MALLOC_CAP_DEFAULT);
    if (buf) {
        *out_cap = cap;
        ESP_LOGI(TAG, "Record buffer cap %u bytes (internal)", (unsigned)cap);
    }
    return buf;
}

static void es8311_mic_enable(bool enabled) {
    static const uint8_t enabled_bulk_data[] = {
        2, 0x00, 0x80,
        2, 0x01, 0xBA,
        2, 0x02, 0x18,
        2, 0x0D, 0x01,
        2, 0x0E, 0x02,
        2, 0x14, APP_ES8311_ADC_PGA,
        2, 0x17, APP_ES8311_ADC_VOLUME,
        2, 0x1C, 0x6A,
        0
    };
    static const uint8_t disabled_bulk_data[] = {
        2, 0x0D, 0xFC,
        2, 0x0E, 0x6A,
        2, 0x00, 0x00,
        0
    };
    const uint8_t* seq = enabled ? enabled_bulk_data : disabled_bulk_data;
    for (size_t i = 0; seq[i] != 0;) {
        uint8_t len = seq[i++];
        if (len != 2) {
            break;
        }
        uint8_t reg = seq[i++];
        uint8_t val = seq[i++];
        i2c_bus_write_reg(APP_ES8311_I2C_ADDR, reg, val);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void rec_task(void* arg) {
    (void)arg;
    uint8_t* temp = heap_caps_malloc(APP_RECORD_CHUNK_BYTES, MALLOC_CAP_INTERNAL);
    if (!temp || !s_ctx.rec) {
        ESP_LOGE(TAG, "Record temp alloc failed");
        if (temp) {
            heap_caps_free(temp);
        }
        s_recording = false;
        if (s_events) {
            xEventGroupSetBits(s_events, REC_DONE_BIT);
        }
        vTaskDelete(NULL);
        return;
    }

    while (!s_ctx.stop) {
        size_t bytes_read = 0;
        esp_err_t err = i2s_channel_read(
            s_i2s_rx, temp, APP_RECORD_CHUNK_BYTES, &bytes_read, pdMS_TO_TICKS(200));
        if (err != ESP_OK || bytes_read == 0) {
            continue;
        }

        size_t frames = bytes_read / 4;
        if (frames == 0) {
            continue;
        }
        size_t mono_bytes = frames * 2;
        if (s_ctx.rec->len + mono_bytes > s_ctx.rec->cap) {
            mono_bytes = s_ctx.rec->cap - s_ctx.rec->len;
            frames = mono_bytes / 2;
            s_ctx.rec->overflow = true;
        }

        const int16_t* in = (const int16_t*)temp;
        int64_t sum_left = 0;
        int64_t sum_right = 0;
        for (size_t i = 0; i < frames; ++i) {
            sum_left += in[i * 2];
            sum_right += in[i * 2 + 1];
        }
        int32_t mean_left = (int32_t)(sum_left / (int64_t)frames);
        int32_t mean_right = (int32_t)(sum_right / (int64_t)frames);
        int64_t dev_left = 0;
        int64_t dev_right = 0;
        for (size_t i = 0; i < frames; ++i) {
            int32_t left = in[i * 2] - mean_left;
            int32_t right = in[i * 2 + 1] - mean_right;
            dev_left += left < 0 ? -left : left;
            dev_right += right < 0 ? -right : right;
        }
        bool use_left = dev_left >= dev_right;
        int16_t* out = (int16_t*)(s_ctx.rec->data + s_ctx.rec->len);
        int32_t peak = 0;
        for (size_t i = 0; i < frames; ++i) {
            int16_t sample = use_left ? in[i * 2] : in[i * 2 + 1];
            out[i] = sample;
            int32_t abs_sample = sample < 0 ? -sample : sample;
            if (abs_sample > peak) {
                peak = abs_sample;
            }
        }
        s_ctx.rec->len += frames * 2;
        uint8_t level = (uint8_t)((peak * 255) / 32767);
        ui_set_audio_level(level);

        if (s_ctx.rec->len >= s_ctx.rec->cap || s_ctx.rec->overflow) {
            break;
        }
    }

    if (s_rx_enabled) {
        i2s_channel_disable(s_i2s_rx);
        s_rx_enabled = false;
    }
    heap_caps_free(temp);
    s_recording = false;
    ui_set_audio_level(0);
    if (s_events) {
        xEventGroupSetBits(s_events, REC_DONE_BIT);
    }
    vTaskDelete(NULL);
}

bool audio_recorder_init(void) {
    if (s_inited) {
        return true;
    }
    if (APP_I2S_MIC_DIN == GPIO_NUM_NC || APP_I2S_MIC_WS == GPIO_NUM_NC || APP_I2S_MIC_BCK == GPIO_NUM_NC) {
        ESP_LOGE(TAG, "I2S DIN not set");
        return false;
    }
    ESP_ERROR_CHECK(i2c_bus_init());
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(APP_I2S_MIC_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 240;
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &s_i2s_rx));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(APP_PCM_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = APP_I2S_MIC_BCK,
            .ws = APP_I2S_MIC_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = APP_I2S_MIC_DIN,
            .invert_flags = {
                .mclk_inv = 0,
                .bclk_inv = 0,
                .ws_inv = 0,
            },
        },
    };
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_rx, &std_cfg));
    ESP_LOGI(TAG, "Mic I2S std cfg: bck=%d ws=%d din=%d", APP_I2S_MIC_BCK, APP_I2S_MIC_WS, APP_I2S_MIC_DIN);
    s_inited = true;
    return true;
}

bool audio_recorder_start(audio_recording_t* rec) {
    if (!rec) {
        return false;
    }
    if (!audio_recorder_init()) {
        return false;
    }
    if (s_recording) {
        return false;
    }
    memset(rec, 0, sizeof(*rec));
    size_t min_bytes = record_min_bytes();
    size_t cap = 0;
    rec->data = alloc_record_buffer(record_max_bytes(), min_bytes, &cap);
    if (!rec->data) {
        ESP_LOGE(TAG, "Record buffer alloc failed (%u bytes)", (unsigned)record_max_bytes());
        return false;
    }
    if (cap < min_bytes) {
        ESP_LOGE(TAG, "Record buffer too small (%u bytes)", (unsigned)cap);
        heap_caps_free(rec->data);
        rec->data = NULL;
        return false;
    }
    rec->cap = cap;
    rec->len = 0;
    rec->overflow = false;

    s_ctx.rec = rec;
    s_ctx.stop = false;
    if (!s_events) {
        s_events = xEventGroupCreate();
    }
    xEventGroupClearBits(s_events, REC_DONE_BIT);
    es8311_mic_enable(true);
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_rx));
    s_rx_enabled = true;
    s_recording = true;
    if (xTaskCreate(rec_task, "audio_rec", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Record task create failed");
        if (s_rx_enabled) {
            i2s_channel_disable(s_i2s_rx);
            s_rx_enabled = false;
        }
        s_recording = false;
        audio_recorder_free(rec);
        return false;
    }
    return true;
}

bool audio_recorder_stop(audio_recording_t* rec) {
    if (!s_recording || !rec) {
        return false;
    }
    s_ctx.stop = true;
    if (s_events) {
        xEventGroupWaitBits(s_events, REC_DONE_BIT, pdTRUE, pdTRUE, pdMS_TO_TICKS(2000));
    }
    es8311_mic_enable(false);
    return true;
}

void audio_recorder_free(audio_recording_t* rec) {
    if (!rec) {
        return;
    }
    if (rec->data) {
        heap_caps_free(rec->data);
        rec->data = NULL;
    }
    rec->len = 0;
    rec->cap = 0;
    rec->overflow = false;
}

bool audio_recorder_is_recording(void) {
    return s_recording;
}

void audio_recorder_release_i2s(void) {
    if (!s_i2s_rx) {
        return;
    }
    if (s_rx_enabled) {
        i2s_channel_disable(s_i2s_rx);
        s_rx_enabled = false;
    }
    i2s_del_channel(s_i2s_rx);
    s_i2s_rx = NULL;
    s_inited = false;
}
