#include "audio_player.h"
#include "app_config.h"
#include "i2c_bus.h"
#include "ui.h"

#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include <stdint.h>
#include <string.h>

#define AUDIO_RINGBUF_SIZE (64 * 1024)
#define AUDIO_NET_CHUNK APP_NET_RX_CHUNK

#define EVT_NET_DONE BIT0
#define EVT_AUDIO_DONE BIT1
#define EVT_NET_ERROR BIT2

static const char* TAG = "audio_player";
static i2s_chan_handle_t s_i2s_tx;
static bool s_tx_enabled;
static bool s_beeped;

typedef struct {
    net_client_stream_t* stream;
    RingbufHandle_t rb;
    EventGroupHandle_t eg;
    uint8_t* net_buf;
    int16_t* stereo_buf;
    size_t stereo_len;
} audio_ctx_t;

static void es8311_apply_sequence(void) {
    // ES8311 init sequence from M5Unified (Cardputer Adv).
    static const uint8_t enabled_bulk_data[] = {
        2, 0x00, 0x80,
        2, 0x01, 0xB5,
        2, 0x02, 0x18,
        2, 0x0D, 0x01,
        2, 0x12, 0x00,
        2, 0x13, 0x10,
        2, 0x32, 0x98,  // 50% volume
        2, 0x37, 0x08,
        0
    };

    for (size_t i = 0; enabled_bulk_data[i] != 0;) {
        uint8_t len = enabled_bulk_data[i++];
        if (len != 2) {
            break;
        }
        uint8_t reg = enabled_bulk_data[i++];
        uint8_t val = enabled_bulk_data[i++];
        i2c_bus_write_reg(APP_ES8311_I2C_ADDR, reg, val);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void audio_beep_test(void) {
    const int sample_rate = APP_PCM_SAMPLE_RATE;
    const int freq_hz = 1000;
    const int duration_ms = 200;
    const int total_samples = (sample_rate * duration_ms) / 1000;
    const int period = sample_rate / freq_hz;
    const int half_period = period / 2;
    const int16_t amp = 3000;  // Reduced amplitude for softer beep
    const int frames_per_chunk = 128;
    int16_t buf[frames_per_chunk * 2];

    int produced = 0;
    while (produced < total_samples) {
        int count = total_samples - produced;
        if (count > frames_per_chunk) {
            count = frames_per_chunk;
        }
        for (int i = 0; i < count; ++i) {
            int idx = produced + i;
            int16_t sample = ((idx % period) < half_period) ? amp : -amp;
            buf[i * 2] = sample;
            buf[i * 2 + 1] = sample;
        }
        size_t written = 0;
        if (i2s_channel_write(s_i2s_tx, buf, count * 2 * sizeof(int16_t), &written, 20) != ESP_OK) {
            break;
        }
        produced += count;
    }
}

static void audio_beep_task(void* arg) {
    (void)arg;
    audio_player_set_active(true);
    audio_beep_test();
    audio_player_set_active(false);
    vTaskDelete(NULL);
}

static void audio_net_task(void* arg) {
    audio_ctx_t* ctx = (audio_ctx_t*)arg;
    if (!ctx || !ctx->net_buf) {
        vTaskDelete(NULL);
        return;
    }
    while (1) {
        int r = net_client_read(ctx->stream, ctx->net_buf, AUDIO_NET_CHUNK);
        if (r > 0) {
            if (xRingbufferSend(ctx->rb, ctx->net_buf, r, pdMS_TO_TICKS(1000)) != pdTRUE) {
                ESP_LOGW(TAG, "Ring buffer full");
            }
        } else if (r == 0) {
            break;
        } else {
            xEventGroupSetBits(ctx->eg, EVT_NET_ERROR);
            break;
        }
    }
    xEventGroupSetBits(ctx->eg, EVT_NET_DONE);
    vTaskDelete(NULL);
}

static void audio_play_task(void* arg) {
    audio_ctx_t* ctx = (audio_ctx_t*)arg;
    size_t item_size = 0;
    if (!ctx || !ctx->stereo_buf || ctx->stereo_len == 0) {
        vTaskDelete(NULL);
        return;
    }
    while (1) {
        uint8_t* data = (uint8_t*)xRingbufferReceiveUpTo(
            ctx->rb, &item_size, pdMS_TO_TICKS(200), AUDIO_NET_CHUNK);
        if (data && item_size > 0) {
            size_t samples = item_size / 2;
            if (samples * 2 <= ctx->stereo_len) {
                const uint8_t* in = data;
                int32_t peak = 0;
                for (size_t i = 0; i < samples; ++i) {
                    int16_t sample = (int16_t)(in[i * 2] | (in[i * 2 + 1] << 8));
                    ctx->stereo_buf[i * 2] = sample;
                    ctx->stereo_buf[i * 2 + 1] = sample;
                    int32_t abs_sample = sample < 0 ? -sample : sample;
                    if (abs_sample > peak) {
                        peak = abs_sample;
                    }
                }
                uint8_t level = (uint8_t)((peak * 255) / 32767);
                ui_set_audio_level(level);
            }
            size_t written = 0;
            i2s_channel_write(s_i2s_tx, ctx->stereo_buf, samples * 2 * sizeof(int16_t), &written, UINT32_MAX);
            vRingbufferReturnItem(ctx->rb, data);
        } else {
            EventBits_t bits = xEventGroupGetBits(ctx->eg);
            if (bits & EVT_NET_DONE) {
                break;
            }
        }
    }
    xEventGroupSetBits(ctx->eg, EVT_AUDIO_DONE);
    vTaskDelete(NULL);
}

void audio_player_init(void) {
    ESP_ERROR_CHECK(i2c_bus_init());
    if (!s_i2s_tx) {
        i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(APP_I2S_TX_PORT, I2S_ROLE_MASTER);
        chan_cfg.dma_desc_num = 8;
        chan_cfg.dma_frame_num = 256;
        chan_cfg.auto_clear = true;
        ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL));

        i2s_std_config_t std_cfg = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(APP_PCM_SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = APP_I2S_TX_BCK,
                .ws = APP_I2S_TX_WS,
                .dout = APP_I2S_TX_DOUT,
                .din = I2S_GPIO_UNUSED,
                .invert_flags = {
                    .mclk_inv = 0,
                    .bclk_inv = 0,
                    .ws_inv = 0,
                },
            },
        };
        ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg));
        ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx));
        s_tx_enabled = true;
    }

    es8311_apply_sequence();
    if (!s_beeped) {
        s_beeped = true;
        xTaskCreate(audio_beep_task, "audio_beep", 2048, NULL, 3, NULL);
    }
}

void audio_player_set_active(bool active) {
    if (!s_i2s_tx) {
        return;
    }
    if (active) {
        if (!s_tx_enabled && i2s_channel_enable(s_i2s_tx) == ESP_OK) {
            s_tx_enabled = true;
        }
    } else {
        if (s_tx_enabled && i2s_channel_disable(s_i2s_tx) == ESP_OK) {
            s_tx_enabled = false;
        }
    }
}

void audio_player_refresh_codec(void) {
    if (!s_i2s_tx) {
        return;
    }
    es8311_apply_sequence();
}

void audio_player_deinit(void) {
    if (!s_i2s_tx) {
        return;
    }
    if (s_tx_enabled) {
        i2s_channel_disable(s_i2s_tx);
        s_tx_enabled = false;
    }
    i2s_del_channel(s_i2s_tx);
    s_i2s_tx = NULL;
}

void audio_player_play_stream(net_client_stream_t* stream) {
    if (!stream || !stream->ok || !s_i2s_tx) {
        return;
    }
    audio_player_refresh_codec();
    vTaskDelay(pdMS_TO_TICKS(10));
    audio_player_set_active(true);
    audio_ctx_t ctx = {0};
    ctx.stream = stream;
    ctx.net_buf = heap_caps_malloc(AUDIO_NET_CHUNK, MALLOC_CAP_INTERNAL);
    ctx.stereo_buf = heap_caps_malloc(AUDIO_NET_CHUNK * sizeof(int16_t), MALLOC_CAP_DMA);
    ctx.stereo_len = AUDIO_NET_CHUNK;
    if (!ctx.net_buf || !ctx.stereo_buf) {
        ESP_LOGE(TAG, "Audio buffers alloc failed");
        if (ctx.net_buf) {
            heap_caps_free(ctx.net_buf);
        }
        if (ctx.stereo_buf) {
            heap_caps_free(ctx.stereo_buf);
        }
        return;
    }
    ctx.rb = xRingbufferCreate(AUDIO_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    if (!ctx.rb) {
        ESP_LOGE(TAG, "Ring buffer create failed");
        heap_caps_free(ctx.net_buf);
        heap_caps_free(ctx.stereo_buf);
        return;
    }
    ctx.eg = xEventGroupCreate();
    if (!ctx.eg) {
        vRingbufferDelete(ctx.rb);
        heap_caps_free(ctx.net_buf);
        heap_caps_free(ctx.stereo_buf);
        return;
    }

    ui_set_audio_level(0);
    xTaskCreate(audio_net_task, "audio_net", 6144, &ctx, 5, NULL);
    xTaskCreate(audio_play_task, "audio_play", 6144, &ctx, 5, NULL);

    xEventGroupWaitBits(ctx.eg, EVT_AUDIO_DONE, pdTRUE, pdTRUE, portMAX_DELAY);
    audio_player_set_active(false);
    vRingbufferDelete(ctx.rb);
    vEventGroupDelete(ctx.eg);
    heap_caps_free(ctx.net_buf);
    heap_caps_free(ctx.stereo_buf);
}
