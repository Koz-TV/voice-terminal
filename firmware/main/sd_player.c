#include "sd_player.h"
#include "app_config.h"
#include "wav_file.h"
#include "mp3_decoder.h"
#include "sd_card.h"
#include "i2c_bus.h"
#include "ui.h"
#include "audio_player.h"

#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SD_PLAY_RINGBUF_SIZE (32 * 1024)
#define SD_PLAY_CHUNK_BYTES 2048
#define MP3_FILE_BUF_SIZE 4096

#define EVT_FILE_DONE BIT0
#define EVT_AUDIO_DONE BIT1
#define EVT_STOP_REQ BIT2
#define EVT_PAUSE_REQ BIT3
#define EVT_RESUME_REQ BIT4

static const char* TAG = "sd_player";

typedef struct {
    FILE* file;
    wav_info_t wav_info;
    mp3_decoder_t mp3_dec;
    RingbufHandle_t rb;
    EventGroupHandle_t eg;
    uint8_t* file_buf;
    int16_t* stereo_buf;
    int16_t* resample_buf;  // For sample rate conversion
    size_t stereo_len;
    uint32_t bytes_played;
    uint32_t file_size;
    uint32_t file_pos;
    bool paused;
    bool is_mp3;
    char filepath[128];
} sd_play_ctx_t;

static i2s_chan_handle_t s_i2s_tx;
static bool s_i2s_inited;
static bool s_tx_enabled;
static bool s_playing;
static uint32_t s_i2s_sample_rate;
static sd_play_ctx_t s_ctx;
static sd_play_status_t s_status;
static uint32_t s_playback_start_ms;
static uint32_t s_paused_elapsed_ms;
static uint8_t s_volume = 50;  // Default volume 50%

#define ES8311_REG_DAC_VOL 0x32
#define VOLUME_STEP 10

static void es8311_set_volume(uint8_t vol_percent) {
    // ES8311 DAC volume: 0x00 = -95.5dB, 0xBF = 0dB (max usable)
    // Human hearing is logarithmic, so use exponential curve for linear-feeling volume
    // vol_percent 0-100 -> exponential curve -> reg value 0x00-0xBF
    if (vol_percent == 0) {
        i2c_bus_write_reg(APP_ES8311_I2C_ADDR, ES8311_REG_DAC_VOL, 0x00);
        return;
    }
    // Exponential curve: reg = 0xBF * (vol/100)^2 gives better low-volume control
    // But we want more range, so use: reg = min_val + (0xBF - min_val) * (vol/100)^1.5
    // Simpler: use lookup table for 10 steps
    static const uint8_t vol_table[11] = {
        0x00,  // 0%   - mute
        0x40,  // 10%  - very quiet but audible
        0x60,  // 20%
        0x78,  // 30%
        0x88,  // 40%
        0x98,  // 50%
        0xA4,  // 60%
        0xAC,  // 70%
        0xB4,  // 80%
        0xBA,  // 90%
        0xBF,  // 100% - max (0 dB)
    };
    uint8_t idx = vol_percent / 10;
    if (idx > 10) idx = 10;
    i2c_bus_write_reg(APP_ES8311_I2C_ADDR, ES8311_REG_DAC_VOL, vol_table[idx]);
}

// ES8311 speaker enable sequence (same as audio_player.c)
static void es8311_speaker_enable(void) {
    static const uint8_t seq[] = {
        2, 0x00, 0x80,
        2, 0x01, 0xB5,
        2, 0x02, 0x18,
        2, 0x0D, 0x01,
        2, 0x12, 0x00,
        2, 0x13, 0x10,
        2, 0x37, 0x08,
        0
    };
    for (size_t i = 0; seq[i] != 0;) {
        uint8_t len = seq[i++];
        if (len != 2) break;
        uint8_t reg = seq[i++];
        uint8_t val = seq[i++];
        i2c_bus_write_reg(APP_ES8311_I2C_ADDR, reg, val);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static sd_play_format_t detect_format(const char* filepath) {
    if (!filepath) return SD_PLAY_FORMAT_UNKNOWN;

    const char* ext = strrchr(filepath, '.');
    if (!ext) return SD_PLAY_FORMAT_UNKNOWN;

    if (strcasecmp(ext, ".wav") == 0) return SD_PLAY_FORMAT_WAV;
    if (strcasecmp(ext, ".mp3") == 0) return SD_PLAY_FORMAT_MP3;

    return SD_PLAY_FORMAT_UNKNOWN;
}

// File reading task - reads from file and puts into ring buffer
static void sd_file_task(void* arg) {
    sd_play_ctx_t* ctx = (sd_play_ctx_t*)arg;
    if (!ctx || !ctx->file || !ctx->file_buf) {
        xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
        vTaskDelete(NULL);
        return;
    }

    // Seek to audio data start
    fseek(ctx->file, ctx->wav_info.data_offset, SEEK_SET);

    uint32_t bytes_remaining = ctx->wav_info.data_size;

    while (bytes_remaining > 0) {
        // Check for stop request
        EventBits_t bits = xEventGroupGetBits(ctx->eg);
        if (bits & EVT_STOP_REQ) {
            break;
        }

        // Handle pause
        if (bits & EVT_PAUSE_REQ) {
            xEventGroupClearBits(ctx->eg, EVT_PAUSE_REQ);
            ctx->paused = true;
            // Wait for resume or stop
            bits = xEventGroupWaitBits(ctx->eg, EVT_RESUME_REQ | EVT_STOP_REQ,
                                        pdTRUE, pdFALSE, portMAX_DELAY);
            if (bits & EVT_STOP_REQ) {
                break;
            }
            ctx->paused = false;
        }

        // Read chunk from file
        size_t to_read = SD_PLAY_CHUNK_BYTES;
        if (to_read > bytes_remaining) {
            to_read = bytes_remaining;
        }

        size_t read = fread(ctx->file_buf, 1, to_read, ctx->file);
        if (read == 0) {
            break;
        }

        // Send to ring buffer
        if (xRingbufferSend(ctx->rb, ctx->file_buf, read, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_LOGW(TAG, "Ring buffer full");
        }

        bytes_remaining -= read;
    }

    xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
    vTaskDelete(NULL);
}

// Audio playback task - reads from ring buffer and writes to I2S
static void sd_audio_task(void* arg) {
    sd_play_ctx_t* ctx = (sd_play_ctx_t*)arg;
    if (!ctx || !ctx->stereo_buf) {
        xEventGroupSetBits(ctx->eg, EVT_AUDIO_DONE);
        vTaskDelete(NULL);
        return;
    }

    while (1) {
        // Check for stop request
        EventBits_t bits = xEventGroupGetBits(ctx->eg);
        if (bits & EVT_STOP_REQ) {
            break;
        }

        size_t item_size = 0;
        uint8_t* data = (uint8_t*)xRingbufferReceiveUpTo(
            ctx->rb, &item_size, pdMS_TO_TICKS(200), SD_PLAY_CHUNK_BYTES);

        if (data && item_size > 0) {
            // Convert mono to stereo and calculate peak
            size_t samples = item_size / 2;  // 16-bit samples
            if (samples * 2 <= ctx->stereo_len) {
                int32_t peak = 0;
                for (size_t i = 0; i < samples; i++) {
                    int16_t sample = (int16_t)(data[i * 2] | (data[i * 2 + 1] << 8));
                    ctx->stereo_buf[i * 2] = sample;
                    ctx->stereo_buf[i * 2 + 1] = sample;
                }

                // Write to I2S
                size_t written = 0;
                i2s_channel_write(s_i2s_tx, ctx->stereo_buf,
                                  samples * 2 * sizeof(int16_t),
                                  &written, UINT32_MAX);
            }

            ctx->bytes_played += item_size;
            s_status.bytes_played = ctx->bytes_played;

            // Update position
            if (ctx->wav_info.byte_rate > 0) {
                s_status.position_ms = (uint32_t)((uint64_t)ctx->bytes_played * 1000 /
                                                   ctx->wav_info.byte_rate);
            }

            vRingbufferReturnItem(ctx->rb, data);
        } else {
            // Check if file reading is done
            bits = xEventGroupGetBits(ctx->eg);
            if (bits & EVT_FILE_DONE) {
                break;
            }
        }
    }

    // Mark playback as finished
    s_status.state = SD_PLAY_STATE_IDLE;
    s_playing = false;
    ESP_LOGI(TAG, "Playback finished");

    xEventGroupSetBits(ctx->eg, EVT_AUDIO_DONE);
    vTaskDelete(NULL);
}

static bool init_i2s(uint32_t sample_rate) {
    // If already initialized with same sample rate, reuse
    if (s_i2s_inited && s_i2s_sample_rate == sample_rate) return true;

    // If initialized with different rate, need to reinit
    if (s_i2s_inited) {
        if (s_tx_enabled) {
            i2s_channel_disable(s_i2s_tx);
            s_tx_enabled = false;
        }
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = NULL;
        s_i2s_inited = false;
    }

    // Release audio_player's I2S channel first (they share the same port)
    audio_player_deinit();

    ESP_ERROR_CHECK(i2c_bus_init());

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(APP_I2S_TX_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 256;
    chan_cfg.auto_clear = true;

    esp_err_t err = i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S channel: %s", esp_err_to_name(err));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = APP_I2S_TX_BCK,
            .ws = APP_I2S_TX_WS,
            .dout = APP_I2S_TX_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {.mclk_inv = 0, .bclk_inv = 0, .ws_inv = 0},
        },
    };

    err = i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S: %s", esp_err_to_name(err));
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = NULL;
        return false;
    }

    s_i2s_inited = true;
    s_i2s_sample_rate = sample_rate;
    ESP_LOGI(TAG, "I2S initialized at %lu Hz", (unsigned long)sample_rate);
    return true;
}

static void set_i2s_active(bool active) {
    if (!s_i2s_tx) return;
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

bool sd_player_init(void) {
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = SD_PLAY_STATE_IDLE;
    return true;
}

bool sd_player_play_wav(const char* filepath) {
    if (s_playing) {
        ESP_LOGW(TAG, "Already playing");
        return false;
    }

    // Open file
    FILE* f = fopen(filepath, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s", filepath);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "File error", sizeof(s_status.error_msg));
        return false;
    }

    // Parse WAV header
    wav_info_t info;
    if (!wav_parse_header(f, &info)) {
        ESP_LOGE(TAG, "Invalid WAV file");
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "Bad WAV", sizeof(s_status.error_msg));
        return false;
    }

    // Init I2S with WAV's sample rate
    if (!init_i2s(info.sample_rate)) {
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "I2S error", sizeof(s_status.error_msg));
        return false;
    }
    if (info.bits_per_sample != 16) {
        ESP_LOGE(TAG, "Only 16-bit WAV supported");
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "Not 16-bit", sizeof(s_status.error_msg));
        return false;
    }

    ESP_LOGI(TAG, "WAV: %luHz %d-ch %d-bit, %lu bytes, %lu ms",
             (unsigned long)info.sample_rate,
             info.num_channels,
             info.bits_per_sample,
             (unsigned long)info.data_size,
             (unsigned long)info.duration_ms);

    // Initialize context
    memset(&s_ctx, 0, sizeof(s_ctx));
    s_ctx.file = f;
    s_ctx.wav_info = info;
    strncpy(s_ctx.filepath, filepath, sizeof(s_ctx.filepath) - 1);

    // Allocate buffers
    s_ctx.file_buf = heap_caps_malloc(SD_PLAY_CHUNK_BYTES, MALLOC_CAP_INTERNAL);
    s_ctx.stereo_buf = heap_caps_malloc(SD_PLAY_CHUNK_BYTES * sizeof(int16_t), MALLOC_CAP_DMA);
    s_ctx.stereo_len = SD_PLAY_CHUNK_BYTES;

    if (!s_ctx.file_buf || !s_ctx.stereo_buf) {
        ESP_LOGE(TAG, "Buffer alloc failed");
        if (s_ctx.file_buf) heap_caps_free(s_ctx.file_buf);
        if (s_ctx.stereo_buf) heap_caps_free(s_ctx.stereo_buf);
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        return false;
    }

    // Create ring buffer
    s_ctx.rb = xRingbufferCreate(SD_PLAY_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    if (!s_ctx.rb) {
        ESP_LOGE(TAG, "Ring buffer create failed");
        heap_caps_free(s_ctx.file_buf);
        heap_caps_free(s_ctx.stereo_buf);
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        return false;
    }

    // Create event group
    s_ctx.eg = xEventGroupCreate();
    if (!s_ctx.eg) {
        vRingbufferDelete(s_ctx.rb);
        heap_caps_free(s_ctx.file_buf);
        heap_caps_free(s_ctx.stereo_buf);
        fclose(f);
        return false;
    }

    // Update status
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = SD_PLAY_STATE_PLAYING;
    s_status.format = SD_PLAY_FORMAT_WAV;
    s_status.duration_ms = info.duration_ms;
    s_status.bytes_total = info.data_size;
    const char* fname = strrchr(filepath, '/');
    strncpy(s_status.filename, fname ? fname + 1 : filepath, sizeof(s_status.filename) - 1);

    s_playing = true;
    s_playback_start_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_paused_elapsed_ms = 0;

    // Enable audio with volume at 0 (muted)
    es8311_set_volume(0);
    es8311_speaker_enable();
    set_i2s_active(true);

    // Start both tasks
    xTaskCreate(sd_file_task, "sd_file", 4096, &s_ctx, 5, NULL);
    xTaskCreate(sd_audio_task, "sd_audio", 4096, &s_ctx, 5, NULL);

    // Wait for audio to start flowing, then unmute
    vTaskDelay(pdMS_TO_TICKS(150));
    es8311_set_volume(s_volume);

    ESP_LOGI(TAG, "Playing: %s", filepath);
    return true;
}

// MP3 file reading and decoding task
static void sd_mp3_file_task(void* arg) {
    sd_play_ctx_t* ctx = (sd_play_ctx_t*)arg;
    ESP_LOGI(TAG, "MP3 file task started");

    if (!ctx || !ctx->file || !ctx->file_buf) {
        ESP_LOGE(TAG, "MP3 file task: invalid context");
        xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
        vTaskDelete(NULL);
        return;
    }

    // Allocate MP3 read buffer (larger than output for decoder)
    uint8_t* mp3_buf = heap_caps_malloc(MP3_FILE_BUF_SIZE, MALLOC_CAP_INTERNAL);
    int16_t* pcm_buf = heap_caps_malloc(MP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);

    if (!mp3_buf || !pcm_buf) {
        ESP_LOGE(TAG, "Failed to allocate MP3 buffers");
        if (mp3_buf) heap_caps_free(mp3_buf);
        if (pcm_buf) heap_caps_free(pcm_buf);
        xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
        vTaskDelete(NULL);
        return;
    }

    // Skip ID3 tag if present
    size_t initial_read = fread(mp3_buf, 1, MP3_FILE_BUF_SIZE, ctx->file);
    ESP_LOGI(TAG, "MP3: initial read %zu bytes", initial_read);
    if (initial_read == 0) {
        ESP_LOGE(TAG, "MP3: failed to read file");
        heap_caps_free(mp3_buf);
        heap_caps_free(pcm_buf);
        xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
        vTaskDelete(NULL);
        return;
    }

    size_t id3_skip = mp3_decoder_skip_id3(mp3_buf, initial_read);
    const uint8_t* read_ptr = mp3_buf + id3_skip;
    size_t bytes_in_buf = initial_read - id3_skip;
    ctx->file_pos = initial_read;

    bool first_frame = true;

    while (1) {
        // Check for stop request
        EventBits_t bits = xEventGroupGetBits(ctx->eg);
        if (bits & EVT_STOP_REQ) {
            break;
        }

        // Handle pause
        if (bits & EVT_PAUSE_REQ) {
            xEventGroupClearBits(ctx->eg, EVT_PAUSE_REQ);
            ctx->paused = true;
            bits = xEventGroupWaitBits(ctx->eg, EVT_RESUME_REQ | EVT_STOP_REQ,
                                        pdTRUE, pdFALSE, portMAX_DELAY);
            if (bits & EVT_STOP_REQ) {
                break;
            }
            ctx->paused = false;
        }

        // Decode MP3 frame
        int samples = mp3_decoder_decode(&ctx->mp3_dec, &read_ptr, &bytes_in_buf,
                                          pcm_buf, MP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t));

        if (samples > 0) {
            // First frame - log format info
            if (first_frame) {
                ESP_LOGI(TAG, "MP3 decode: %luHz %d-ch %dkbps, %d samples",
                         (unsigned long)ctx->mp3_dec.sample_rate,
                         ctx->mp3_dec.channels,
                         ctx->mp3_dec.bitrate,
                         samples);
                first_frame = false;
                // Note: duration is already set from VBR header or CBR estimate in sd_player_play_mp3()
            }

            // Calculate total samples (samples * channels)
            size_t total_samples = samples * ctx->mp3_dec.channels;
            size_t pcm_bytes = total_samples * sizeof(int16_t);

            // Check for stop before sending to ring buffer
            if (xEventGroupGetBits(ctx->eg) & EVT_STOP_REQ) {
                break;
            }

            // Send decoded PCM to ring buffer (shorter timeout to check stop more often)
            if (xRingbufferSend(ctx->rb, pcm_buf, pcm_bytes, pdMS_TO_TICKS(100)) != pdTRUE) {
                // Check if we should stop
                if (xEventGroupGetBits(ctx->eg) & EVT_STOP_REQ) {
                    break;
                }
                ESP_LOGW(TAG, "Ring buffer full");
            }

            ctx->bytes_played += pcm_bytes;
            s_status.bytes_played = ctx->bytes_played;

            // Update position estimate
            if (ctx->file_size > 0) {
                s_status.position_ms = (uint32_t)((uint64_t)ctx->file_pos * s_status.duration_ms / ctx->file_size);
            }
        }

        // Refill buffer if running low
        if (bytes_in_buf < MP3_FILE_BUF_SIZE / 2) {
            // Move remaining data to beginning
            if (bytes_in_buf > 0 && read_ptr != mp3_buf) {
                memmove(mp3_buf, read_ptr, bytes_in_buf);
            }
            read_ptr = mp3_buf;

            // Read more data
            size_t space = MP3_FILE_BUF_SIZE - bytes_in_buf;
            size_t read = fread(mp3_buf + bytes_in_buf, 1, space, ctx->file);
            if (read > 0) {
                bytes_in_buf += read;
                ctx->file_pos += read;
            } else if (bytes_in_buf == 0) {
                // EOF and buffer empty
                break;
            }
        }
    }

    heap_caps_free(mp3_buf);
    heap_caps_free(pcm_buf);
    xEventGroupSetBits(ctx->eg, EVT_FILE_DONE);
    vTaskDelete(NULL);
}

// MP3 audio playback task - similar to WAV but handles stereo MP3 output
static void sd_mp3_audio_task(void* arg) {
    sd_play_ctx_t* ctx = (sd_play_ctx_t*)arg;
    ESP_LOGI(TAG, "MP3 audio task started");

    if (!ctx || !ctx->stereo_buf) {
        ESP_LOGE(TAG, "MP3 audio task: invalid context");
        xEventGroupSetBits(ctx->eg, EVT_AUDIO_DONE);
        vTaskDelete(NULL);
        return;
    }

    uint32_t total_written = 0;

    while (1) {
        EventBits_t bits = xEventGroupGetBits(ctx->eg);
        if (bits & EVT_STOP_REQ) {
            break;
        }

        size_t item_size = 0;
        uint8_t* data = (uint8_t*)xRingbufferReceiveUpTo(
            ctx->rb, &item_size, pdMS_TO_TICKS(200), SD_PLAY_CHUNK_BYTES);

        if (data && item_size > 0) {
            size_t samples = item_size / sizeof(int16_t);
            int16_t* pcm = (int16_t*)data;

            // Check if we need to convert mono to stereo or if already stereo
            uint16_t channels = ctx->mp3_dec.channels;

            if (channels == 1) {
                // Mono - duplicate to stereo
                size_t mono_samples = samples;
                if (mono_samples * 2 <= ctx->stereo_len) {
                    for (size_t i = 0; i < mono_samples; i++) {
                        ctx->stereo_buf[i * 2] = pcm[i];
                        ctx->stereo_buf[i * 2 + 1] = pcm[i];
                    }
                    size_t written = 0;
                    i2s_channel_write(s_i2s_tx, ctx->stereo_buf,
                                      mono_samples * 2 * sizeof(int16_t),
                                      &written, UINT32_MAX);
                }
            } else {
                // Stereo - write directly
                size_t written = 0;
                i2s_channel_write(s_i2s_tx, pcm, item_size, &written, UINT32_MAX);
                total_written += written;
            }

            vRingbufferReturnItem(ctx->rb, data);

            // Log progress every ~1 second of audio
            if (total_written > 0 && (total_written % (44100 * 4)) < item_size) {
                ESP_LOGI(TAG, "MP3 audio: written %lu bytes", (unsigned long)total_written);
            }
        } else {
            bits = xEventGroupGetBits(ctx->eg);
            if (bits & EVT_FILE_DONE) {
                ESP_LOGI(TAG, "MP3 audio: file done, total written %lu", (unsigned long)total_written);
                break;
            }
        }
    }

    // Mark playback as finished
    s_status.state = SD_PLAY_STATE_IDLE;
    s_playing = false;
    ESP_LOGI(TAG, "MP3 playback finished, total %lu bytes", (unsigned long)total_written);

    xEventGroupSetBits(ctx->eg, EVT_AUDIO_DONE);
    vTaskDelete(NULL);
}

bool sd_player_play_mp3(const char* filepath) {
    if (s_playing) {
        ESP_LOGW(TAG, "Already playing");
        return false;
    }

    // Get file size
    struct stat st;
    if (stat(filepath, &st) != 0) {
        ESP_LOGE(TAG, "Failed to stat %s", filepath);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "File error", sizeof(s_status.error_msg));
        return false;
    }

    // Open file
    FILE* f = fopen(filepath, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s", filepath);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "File error", sizeof(s_status.error_msg));
        return false;
    }

    // Initialize MP3 decoder
    memset(&s_ctx, 0, sizeof(s_ctx));
    if (!mp3_decoder_init(&s_ctx.mp3_dec)) {
        ESP_LOGE(TAG, "Failed to init MP3 decoder");
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "Decoder error", sizeof(s_status.error_msg));
        return false;
    }

    // Probe first frame to get sample rate and calculate duration
    uint8_t* probe_buf = heap_caps_malloc(MP3_FILE_BUF_SIZE, MALLOC_CAP_INTERNAL);
    int16_t* probe_pcm = heap_caps_malloc(MP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    uint32_t detected_rate = 44100;  // Default fallback
    uint32_t detected_bitrate = 0;
    uint32_t vbr_duration_ms = 0;

    if (probe_buf && probe_pcm) {
        size_t probe_read = fread(probe_buf, 1, MP3_FILE_BUF_SIZE, f);
        if (probe_read > 0) {
            // Skip ID3 tag if present
            size_t id3_skip = mp3_decoder_skip_id3(probe_buf, probe_read);
            const uint8_t* audio_start = probe_buf + id3_skip;
            size_t audio_len = probe_read - id3_skip;
            const uint8_t* ptr = audio_start;
            size_t len = audio_len;

            // Try to decode first frame
            int samples = mp3_decoder_decode(&s_ctx.mp3_dec, &ptr, &len, probe_pcm,
                                              MP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t));
            if (samples > 0 && s_ctx.mp3_dec.sample_rate > 0) {
                detected_rate = s_ctx.mp3_dec.sample_rate;
                detected_bitrate = s_ctx.mp3_dec.bitrate;
                ESP_LOGI(TAG, "MP3 probe: %lu Hz, %d ch, %d kbps",
                         (unsigned long)detected_rate, s_ctx.mp3_dec.channels, s_ctx.mp3_dec.bitrate);

                // Try to parse VBR header for accurate duration
                mp3_vbr_info_t vbr;
                if (mp3_decoder_parse_vbr(audio_start, audio_len, &vbr) && vbr.frames > 0) {
                    // Duration = frames * samples_per_frame / sample_rate * 1000
                    // MP3 Layer III has 1152 samples per frame (MPEG1) or 576 (MPEG2)
                    uint32_t samples_per_frame = (detected_rate >= 32000) ? 1152 : 576;
                    vbr_duration_ms = (uint32_t)((uint64_t)vbr.frames * samples_per_frame * 1000 / detected_rate);
                    ESP_LOGI(TAG, "VBR duration: %lu ms (%lu:%02lu)",
                             (unsigned long)vbr_duration_ms,
                             (unsigned long)(vbr_duration_ms / 60000),
                             (unsigned long)((vbr_duration_ms / 1000) % 60));
                }
            } else {
                ESP_LOGW(TAG, "MP3 probe failed, samples=%d, using default 44100Hz", samples);
            }
        }
        // Seek back to beginning
        fseek(f, 0, SEEK_SET);
    }
    if (probe_buf) heap_caps_free(probe_buf);
    if (probe_pcm) heap_caps_free(probe_pcm);

    // Reinitialize decoder for clean playback state
    mp3_decoder_deinit(&s_ctx.mp3_dec);
    if (!mp3_decoder_init(&s_ctx.mp3_dec)) {
        ESP_LOGE(TAG, "Failed to reinit MP3 decoder");
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "Decoder error", sizeof(s_status.error_msg));
        return false;
    }

    // Init I2S with detected sample rate
    if (!init_i2s(detected_rate)) {
        mp3_decoder_deinit(&s_ctx.mp3_dec);
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "I2S error", sizeof(s_status.error_msg));
        return false;
    }

    s_ctx.file = f;
    s_ctx.file_size = st.st_size;
    s_ctx.is_mp3 = true;
    strncpy(s_ctx.filepath, filepath, sizeof(s_ctx.filepath) - 1);

    // Allocate buffers
    s_ctx.file_buf = heap_caps_malloc(SD_PLAY_CHUNK_BYTES, MALLOC_CAP_INTERNAL);
    s_ctx.stereo_buf = heap_caps_malloc(SD_PLAY_CHUNK_BYTES * sizeof(int16_t), MALLOC_CAP_DMA);
    s_ctx.stereo_len = SD_PLAY_CHUNK_BYTES;

    if (!s_ctx.file_buf || !s_ctx.stereo_buf) {
        ESP_LOGE(TAG, "Buffer alloc failed");
        if (s_ctx.file_buf) heap_caps_free(s_ctx.file_buf);
        if (s_ctx.stereo_buf) heap_caps_free(s_ctx.stereo_buf);
        mp3_decoder_deinit(&s_ctx.mp3_dec);
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        return false;
    }

    // Create ring buffer
    s_ctx.rb = xRingbufferCreate(SD_PLAY_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    if (!s_ctx.rb) {
        ESP_LOGE(TAG, "Ring buffer create failed");
        heap_caps_free(s_ctx.file_buf);
        heap_caps_free(s_ctx.stereo_buf);
        mp3_decoder_deinit(&s_ctx.mp3_dec);
        fclose(f);
        s_status.state = SD_PLAY_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        return false;
    }

    // Create event group
    s_ctx.eg = xEventGroupCreate();
    if (!s_ctx.eg) {
        vRingbufferDelete(s_ctx.rb);
        heap_caps_free(s_ctx.file_buf);
        heap_caps_free(s_ctx.stereo_buf);
        mp3_decoder_deinit(&s_ctx.mp3_dec);
        fclose(f);
        return false;
    }

    // Update status
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = SD_PLAY_STATE_PLAYING;
    s_status.format = SD_PLAY_FORMAT_MP3;
    s_status.bytes_total = st.st_size;
    // Use VBR duration if available, otherwise estimate from bitrate
    if (vbr_duration_ms > 0) {
        s_status.duration_ms = vbr_duration_ms;
        ESP_LOGI(TAG, "Using VBR duration: %lu ms (%lu:%02lu)",
                 (unsigned long)s_status.duration_ms,
                 (unsigned long)(s_status.duration_ms / 60000),
                 (unsigned long)((s_status.duration_ms / 1000) % 60));
    } else if (detected_bitrate > 0) {
        // Fallback: estimate from CBR bitrate (may be inaccurate for VBR)
        s_status.duration_ms = (uint32_t)((uint64_t)st.st_size * 8 / detected_bitrate);
        ESP_LOGI(TAG, "CBR duration estimate: size=%lu, bitrate=%lu kbps, duration=%lu ms (%lu:%02lu)",
                 (unsigned long)st.st_size, (unsigned long)detected_bitrate,
                 (unsigned long)s_status.duration_ms,
                 (unsigned long)(s_status.duration_ms / 60000),
                 (unsigned long)((s_status.duration_ms / 1000) % 60));
    } else {
        ESP_LOGW(TAG, "No bitrate detected, cannot calculate duration");
    }
    const char* fname = strrchr(filepath, '/');
    strncpy(s_status.filename, fname ? fname + 1 : filepath, sizeof(s_status.filename) - 1);

    s_playing = true;
    s_playback_start_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_paused_elapsed_ms = 0;

    // Enable audio with volume at 0 (muted)
    es8311_set_volume(0);
    es8311_speaker_enable();
    set_i2s_active(true);

    // Start both tasks
    xTaskCreate(sd_mp3_file_task, "mp3_file", 8192, &s_ctx, 5, NULL);
    xTaskCreate(sd_mp3_audio_task, "mp3_audio", 4096, &s_ctx, 5, NULL);

    // Wait for audio to start flowing, then unmute
    vTaskDelay(pdMS_TO_TICKS(150));
    es8311_set_volume(s_volume);

    ESP_LOGI(TAG, "Playing MP3: %s", filepath);
    return true;
}

bool sd_player_play(const char* filepath) {
    sd_play_format_t fmt = detect_format(filepath);
    switch (fmt) {
        case SD_PLAY_FORMAT_WAV:
            return sd_player_play_wav(filepath);
        case SD_PLAY_FORMAT_MP3:
            return sd_player_play_mp3(filepath);
        default:
            ESP_LOGE(TAG, "Unknown format: %s", filepath);
            s_status.state = SD_PLAY_STATE_ERROR;
            strncpy(s_status.error_msg, "Unknown format", sizeof(s_status.error_msg));
            return false;
    }
}

bool sd_player_pause(void) {
    if (!s_playing || s_ctx.paused) return false;

    // Save elapsed time before pausing
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    s_paused_elapsed_ms += now - s_playback_start_ms;

    // Mute before stopping I2S to prevent click
    es8311_set_volume(0);
    vTaskDelay(pdMS_TO_TICKS(20));

    xEventGroupSetBits(s_ctx.eg, EVT_PAUSE_REQ);
    s_status.state = SD_PLAY_STATE_PAUSED;
    set_i2s_active(false);
    ESP_LOGI(TAG, "Paused at %lu ms", (unsigned long)s_paused_elapsed_ms);
    return true;
}

bool sd_player_resume(void) {
    if (!s_playing || !s_ctx.paused) return false;

    // Reset start time for resumed playback
    s_playback_start_ms = (uint32_t)(esp_timer_get_time() / 1000);

    set_i2s_active(true);
    xEventGroupSetBits(s_ctx.eg, EVT_RESUME_REQ);
    s_status.state = SD_PLAY_STATE_PLAYING;

    // Wait for audio to flow, then unmute
    vTaskDelay(pdMS_TO_TICKS(50));
    es8311_set_volume(s_volume);

    ESP_LOGI(TAG, "Resumed");
    return true;
}

bool sd_player_stop(void) {
    if (!s_playing) return false;

    // Mute before stopping to prevent click
    es8311_set_volume(0);
    vTaskDelay(pdMS_TO_TICKS(20));

    s_status.state = SD_PLAY_STATE_STOPPING;
    xEventGroupSetBits(s_ctx.eg, EVT_STOP_REQ);

    // Also set resume in case we're paused
    xEventGroupSetBits(s_ctx.eg, EVT_RESUME_REQ);

    // Wait for both tasks to finish
    xEventGroupWaitBits(s_ctx.eg, EVT_FILE_DONE | EVT_AUDIO_DONE, pdTRUE, pdTRUE, pdMS_TO_TICKS(3000));

    // Cleanup
    set_i2s_active(false);

    if (s_ctx.file) {
        fclose(s_ctx.file);
        s_ctx.file = NULL;
    }
    if (s_ctx.rb) {
        vRingbufferDelete(s_ctx.rb);
        s_ctx.rb = NULL;
    }
    if (s_ctx.eg) {
        vEventGroupDelete(s_ctx.eg);
        s_ctx.eg = NULL;
    }
    if (s_ctx.file_buf) {
        heap_caps_free(s_ctx.file_buf);
        s_ctx.file_buf = NULL;
    }
    if (s_ctx.stereo_buf) {
        heap_caps_free(s_ctx.stereo_buf);
        s_ctx.stereo_buf = NULL;
    }
    if (s_ctx.is_mp3) {
        mp3_decoder_deinit(&s_ctx.mp3_dec);
    }

    // Release I2S and reinit audio_player for Talk mode
    if (s_i2s_tx) {
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = NULL;
        s_i2s_inited = false;
    }
    audio_player_init();

    s_playing = false;
    s_status.state = SD_PLAY_STATE_IDLE;
    ESP_LOGI(TAG, "Stopped");
    return true;
}

void sd_player_get_status(sd_play_status_t* status) {
    if (status) {
        *status = s_status;
        // Calculate position from real elapsed time
        if (s_playing) {
            if (s_status.state == SD_PLAY_STATE_PAUSED) {
                status->position_ms = s_paused_elapsed_ms;
            } else {
                uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
                status->position_ms = s_paused_elapsed_ms + (now - s_playback_start_ms);
            }
            // Clamp to duration
            if (status->position_ms > status->duration_ms) {
                status->position_ms = status->duration_ms;
            }
        }
    }
}

bool sd_player_is_playing(void) {
    return s_playing && s_status.state == SD_PLAY_STATE_PLAYING;
}

bool sd_player_is_paused(void) {
    return s_playing && s_status.state == SD_PLAY_STATE_PAUSED;
}

uint8_t sd_player_get_progress(void) {
    if (s_status.bytes_total == 0) return 0;
    return (uint8_t)((uint64_t)s_status.bytes_played * 100 / s_status.bytes_total);
}

uint8_t sd_player_get_volume(void) {
    return s_volume;
}

void sd_player_set_volume(uint8_t vol) {
    if (vol > 100) vol = 100;
    s_volume = vol;
    es8311_set_volume(vol);
    ESP_LOGI(TAG, "Volume: %d%%", vol);
}

void sd_player_volume_up(void) {
    uint8_t new_vol = s_volume + VOLUME_STEP;
    if (new_vol > 100) new_vol = 100;
    sd_player_set_volume(new_vol);
}

void sd_player_volume_down(void) {
    uint8_t new_vol = s_volume;
    if (new_vol >= VOLUME_STEP) {
        new_vol -= VOLUME_STEP;
    } else {
        new_vol = 0;
    }
    sd_player_set_volume(new_vol);
}
