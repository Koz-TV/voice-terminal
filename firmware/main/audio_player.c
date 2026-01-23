#include "audio_player.h"
#include "app_config.h"
#include "i2c_bus.h"

#include "driver/i2s.h"
#include "esp_log.h"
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

typedef struct {
    net_client_stream_t* stream;
    RingbufHandle_t rb;
    EventGroupHandle_t eg;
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
        2, 0x32, 0xBF,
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
    const int16_t amp = 6000;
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
        i2s_write(APP_I2S_PORT, buf, count * 2 * sizeof(int16_t), &written, portMAX_DELAY);
        produced += count;
    }
}

static void audio_net_task(void* arg) {
    audio_ctx_t* ctx = (audio_ctx_t*)arg;
    uint8_t buf[AUDIO_NET_CHUNK];
    while (1) {
        int r = net_client_read(ctx->stream, buf, sizeof(buf));
        if (r > 0) {
            if (xRingbufferSend(ctx->rb, buf, r, pdMS_TO_TICKS(1000)) != pdTRUE) {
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
    int16_t stereo_buf[AUDIO_NET_CHUNK];
    while (1) {
        uint8_t* data = (uint8_t*)xRingbufferReceiveUpTo(
            ctx->rb, &item_size, pdMS_TO_TICKS(200), AUDIO_NET_CHUNK);
        if (data && item_size > 0) {
            size_t samples = item_size / 2;
            const uint8_t* in = data;
            for (size_t i = 0; i < samples; ++i) {
                int16_t sample = (int16_t)(in[i * 2] | (in[i * 2 + 1] << 8));
                stereo_buf[i * 2] = sample;
                stereo_buf[i * 2 + 1] = sample;
            }
            size_t written = 0;
            i2s_write(APP_I2S_PORT, stereo_buf, samples * 2 * sizeof(int16_t), &written, portMAX_DELAY);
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

    i2s_config_t i2s_config = {
        .mode = I2S_MODE_MASTER | I2S_MODE_TX,
        .sample_rate = APP_PCM_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = 0,
        .dma_buf_count = 8,
        .dma_buf_len = 256,
        .use_apll = false,
        .tx_desc_auto_clear = true,
        .fixed_mclk = 0,
    };
    ESP_ERROR_CHECK(i2s_driver_install(APP_I2S_PORT, &i2s_config, 0, NULL));

    i2s_pin_config_t pin_config = {
        .bck_io_num = APP_I2S_BCK,
        .ws_io_num = APP_I2S_WS,
        .data_out_num = APP_I2S_DOUT,
        .data_in_num = I2S_PIN_NO_CHANGE,
    };
    ESP_ERROR_CHECK(i2s_set_pin(APP_I2S_PORT, &pin_config));
    ESP_ERROR_CHECK(i2s_set_clk(APP_I2S_PORT, APP_PCM_SAMPLE_RATE, I2S_BITS_PER_SAMPLE_16BIT,
                                I2S_CHANNEL_STEREO));

    es8311_apply_sequence();
    audio_beep_test();
}

void audio_player_play_stream(net_client_stream_t* stream) {
    if (!stream || !stream->ok) {
        return;
    }
    audio_ctx_t ctx = {0};
    ctx.stream = stream;
    ctx.rb = xRingbufferCreate(AUDIO_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    if (!ctx.rb) {
        ESP_LOGE(TAG, "Ring buffer create failed");
        return;
    }
    ctx.eg = xEventGroupCreate();
    if (!ctx.eg) {
        vRingbufferDelete(ctx.rb);
        return;
    }

    i2s_zero_dma_buffer(APP_I2S_PORT);
    xTaskCreate(audio_net_task, "audio_net", 4096, &ctx, 5, NULL);
    xTaskCreate(audio_play_task, "audio_play", 4096, &ctx, 5, NULL);

    xEventGroupWaitBits(ctx.eg, EVT_AUDIO_DONE, pdTRUE, pdTRUE, portMAX_DELAY);
    vRingbufferDelete(ctx.rb);
    vEventGroupDelete(ctx.eg);
}
