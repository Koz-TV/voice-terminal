#include "sd_recorder.h"
#include "app_config.h"
#include "wav_file.h"
#include "sd_card.h"
#include "ui.h"

#include "driver/i2s_std.h"
#include "i2c_bus.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>

#define SD_REC_DONE_BIT BIT0
#define SD_REC_CHUNK_BYTES 2048
#define SD_REC_MAX_DURATION_MS 120000  // 2 minutes

static const char* TAG = "sd_rec";

typedef struct {
    FILE* file;
    uint32_t start_time_ms;
    uint32_t bytes_written;
    bool stop_requested;
    char filepath[128];
} sd_rec_ctx_t;

static i2s_chan_handle_t s_i2s_rx;
static bool s_i2s_inited;
static bool s_rx_enabled;
static bool s_recording;
static EventGroupHandle_t s_events;
static sd_rec_ctx_t s_ctx;
static sd_rec_status_t s_status;
static uint32_t s_file_counter;

// ES8311 microphone control (same as audio_recorder.c)
static void es8311_mic_enable(bool enabled) {
    static const uint8_t enabled_seq[] = {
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
    static const uint8_t disabled_seq[] = {
        2, 0x0D, 0xFC,
        2, 0x0E, 0x6A,
        2, 0x00, 0x00,
        0
    };
    const uint8_t* seq = enabled ? enabled_seq : disabled_seq;
    for (size_t i = 0; seq[i] != 0;) {
        uint8_t len = seq[i++];
        if (len != 2) break;
        uint8_t reg = seq[i++];
        uint8_t val = seq[i++];
        i2c_bus_write_reg(APP_ES8311_I2C_ADDR, reg, val);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static bool ensure_recordings_dir(void) {
    struct stat st;

    // Check SD card is mounted
    if (stat("/sdcard", &st) != 0) {
        ESP_LOGE(TAG, "SD card not mounted");
        return false;
    }

    // Check if REC directory exists
    if (stat(SD_REC_RECORDINGS_DIR, &st) != 0) {
        // Create REC directory
        ESP_LOGI(TAG, "Creating recordings dir: %s", SD_REC_RECORDINGS_DIR);
        if (mkdir(SD_REC_RECORDINGS_DIR, 0755) != 0) {
            ESP_LOGE(TAG, "Failed to create %s, errno=%d", SD_REC_RECORDINGS_DIR, errno);
            return false;
        }
        ESP_LOGI(TAG, "Created %s", SD_REC_RECORDINGS_DIR);
    }

    // Test write access
    char test_path[64];
    snprintf(test_path, sizeof(test_path), "%s/test.tmp", SD_REC_RECORDINGS_DIR);
    FILE* test = fopen(test_path, "w");
    if (!test) {
        ESP_LOGE(TAG, "Directory not writable, errno=%d", errno);
        return false;
    }
    fclose(test);
    remove(test_path);

    ESP_LOGI(TAG, "Recordings dir ready: %s", SD_REC_RECORDINGS_DIR);
    return true;
}

static bool generate_filename(char* out, size_t out_len) {
    // Use 8.3 filename format (FAT without LFN)
    // Format: RNNNNNnn.WAV where NNNNN=counter, nn=random
    s_file_counter++;

    // Try to add some uniqueness from time
    time_t now = time(NULL);
    uint8_t suffix = (uint8_t)(now & 0xFF);

    // R00001XX.WAV format (8.3 compliant)
    snprintf(out, out_len, "%s/R%05lu%02X.WAV",
             SD_REC_RECORDINGS_DIR,
             (unsigned long)(s_file_counter % 100000),
             suffix);

    ESP_LOGI(TAG, "Generated filename: %s", out);
    return true;
}

static void sd_rec_task(void* arg) {
    (void)arg;

    // Allocate DMA-capable buffer for I2S reads
    uint8_t* temp = heap_caps_malloc(SD_REC_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!temp) {
        ESP_LOGE(TAG, "Failed to allocate temp buffer");
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        goto cleanup;
    }

    // Buffer for mono output (half the size of stereo input)
    int16_t* mono_buf = heap_caps_malloc(SD_REC_CHUNK_BYTES / 2, MALLOC_CAP_INTERNAL);
    if (!mono_buf) {
        ESP_LOGE(TAG, "Failed to allocate mono buffer");
        heap_caps_free(temp);
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "No memory", sizeof(s_status.error_msg));
        goto cleanup;
    }

    while (!s_ctx.stop_requested) {
        // Check max duration
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        uint32_t elapsed = now_ms - s_ctx.start_time_ms;
        if (elapsed >= SD_REC_MAX_DURATION_MS) {
            ESP_LOGI(TAG, "Max duration reached");
            break;
        }
        s_status.duration_ms = elapsed;

        // Read I2S data (stereo)
        size_t bytes_read = 0;
        esp_err_t err = i2s_channel_read(s_i2s_rx, temp, SD_REC_CHUNK_BYTES,
                                          &bytes_read, pdMS_TO_TICKS(200));
        if (err != ESP_OK || bytes_read == 0) {
            continue;
        }

        // Convert stereo to mono (same logic as audio_recorder.c)
        size_t frames = bytes_read / 4;  // 4 bytes per stereo frame (2x int16)
        if (frames == 0) continue;

        const int16_t* in = (const int16_t*)temp;

        // Calculate deviation to select better channel
        int64_t sum_left = 0, sum_right = 0;
        for (size_t i = 0; i < frames; i++) {
            sum_left += in[i * 2];
            sum_right += in[i * 2 + 1];
        }
        int32_t mean_left = (int32_t)(sum_left / (int64_t)frames);
        int32_t mean_right = (int32_t)(sum_right / (int64_t)frames);

        int64_t dev_left = 0, dev_right = 0;
        for (size_t i = 0; i < frames; i++) {
            int32_t left = in[i * 2] - mean_left;
            int32_t right = in[i * 2 + 1] - mean_right;
            dev_left += left < 0 ? -left : left;
            dev_right += right < 0 ? -right : right;
        }
        bool use_left = dev_left >= dev_right;

        // Extract mono samples and calculate peak for level display
        int32_t peak = 0;
        for (size_t i = 0; i < frames; i++) {
            int16_t sample = use_left ? in[i * 2] : in[i * 2 + 1];
            mono_buf[i] = sample;
            int32_t abs_sample = sample < 0 ? -sample : sample;
            if (abs_sample > peak) peak = abs_sample;
        }

        // Update audio level indicator
        uint8_t level = (uint8_t)((peak * 255) / 32767);
        ui_set_audio_level(level);

        // Write mono data to file
        size_t mono_bytes = frames * 2;
        size_t written = fwrite(mono_buf, 1, mono_bytes, s_ctx.file);
        if (written != mono_bytes) {
            ESP_LOGE(TAG, "Write error: %d/%d", (int)written, (int)mono_bytes);
            s_status.state = SD_REC_STATE_ERROR;
            strncpy(s_status.error_msg, "Write error", sizeof(s_status.error_msg));
            break;
        }
        s_ctx.bytes_written += written;
        s_status.bytes_written = s_ctx.bytes_written;
    }

    heap_caps_free(temp);
    heap_caps_free(mono_buf);

cleanup:
    // Disable I2S
    if (s_rx_enabled) {
        i2s_channel_disable(s_i2s_rx);
        s_rx_enabled = false;
    }

    // Finalize WAV header
    if (s_ctx.file) {
        fflush(s_ctx.file);
        if (!wav_finalize_header(s_ctx.file, s_ctx.bytes_written)) {
            ESP_LOGE(TAG, "Failed to finalize WAV header");
        }
        fclose(s_ctx.file);
        s_ctx.file = NULL;
        ESP_LOGI(TAG, "Saved %s (%lu bytes)", s_ctx.filepath,
                 (unsigned long)s_ctx.bytes_written);
    }

    // Update status
    if (s_status.state != SD_REC_STATE_ERROR) {
        s_status.state = SD_REC_STATE_IDLE;
    }
    s_recording = false;
    ui_set_audio_level(0);

    // Extract just filename for status
    const char* fname = strrchr(s_ctx.filepath, '/');
    strncpy(s_status.filename, fname ? fname + 1 : s_ctx.filepath,
            sizeof(s_status.filename) - 1);

    if (s_events) {
        xEventGroupSetBits(s_events, SD_REC_DONE_BIT);
    }

    vTaskDelete(NULL);
}

static bool init_i2s(void) {
    if (s_i2s_inited) return true;

    if (APP_I2S_MIC_DIN == GPIO_NUM_NC) {
        ESP_LOGE(TAG, "I2S DIN not configured");
        return false;
    }

    ESP_ERROR_CHECK(i2c_bus_init());

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(APP_I2S_MIC_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 240;
    chan_cfg.auto_clear = true;

    esp_err_t err = i2s_new_channel(&chan_cfg, NULL, &s_i2s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S channel: %s", esp_err_to_name(err));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(APP_PCM_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = APP_I2S_MIC_BCK,
            .ws = APP_I2S_MIC_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = APP_I2S_MIC_DIN,
            .invert_flags = {.mclk_inv = 0, .bclk_inv = 0, .ws_inv = 0},
        },
    };
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;

    err = i2s_channel_init_std_mode(s_i2s_rx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S: %s", esp_err_to_name(err));
        i2s_del_channel(s_i2s_rx);
        s_i2s_rx = NULL;
        return false;
    }

    s_i2s_inited = true;
    ESP_LOGI(TAG, "I2S initialized");
    return true;
}

bool sd_recorder_init(void) {
    if (!sd_card_is_mounted()) {
        ESP_LOGE(TAG, "SD card not mounted");
        return false;
    }

    if (!ensure_recordings_dir()) {
        return false;
    }

    // Find highest existing file number for sequential naming
    DIR* dir = opendir(SD_REC_RECORDINGS_DIR);
    if (dir) {
        struct dirent* entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strncmp(entry->d_name, "REC_", 4) == 0) {
                // Parse number from REC_XXXXX.wav
                unsigned long num = 0;
                if (sscanf(entry->d_name + 4, "%lu", &num) == 1) {
                    if (num > s_file_counter) {
                        s_file_counter = num;
                    }
                }
            }
        }
        closedir(dir);
    }

    if (!s_events) {
        s_events = xEventGroupCreate();
    }

    memset(&s_status, 0, sizeof(s_status));
    s_status.state = SD_REC_STATE_IDLE;

    ESP_LOGI(TAG, "SD recorder initialized, next file #%lu",
             (unsigned long)(s_file_counter + 1));
    return true;
}

bool sd_recorder_start(void) {
    if (s_recording) {
        ESP_LOGW(TAG, "Already recording");
        return false;
    }

    if (!sd_card_is_mounted()) {
        ESP_LOGE(TAG, "SD card not mounted");
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "No SD card", sizeof(s_status.error_msg));
        return false;
    }

    if (!init_i2s()) {
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "I2S error", sizeof(s_status.error_msg));
        return false;
    }

    // Generate filename
    if (!generate_filename(s_ctx.filepath, sizeof(s_ctx.filepath))) {
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "Filename error", sizeof(s_status.error_msg));
        return false;
    }

    // Open file for read+write (need read for header finalization)
    ESP_LOGI(TAG, "Opening file: %s", s_ctx.filepath);
    s_ctx.file = fopen(s_ctx.filepath, "w+b");
    if (!s_ctx.file) {
        ESP_LOGE(TAG, "Failed to open %s, errno=%d", s_ctx.filepath, errno);
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "File error", sizeof(s_status.error_msg));
        return false;
    }

    // Write WAV header (will be finalized on stop)
    if (!wav_write_header(s_ctx.file, APP_PCM_SAMPLE_RATE, 1, 16)) {
        ESP_LOGE(TAG, "Failed to write WAV header");
        fclose(s_ctx.file);
        s_ctx.file = NULL;
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "Header error", sizeof(s_status.error_msg));
        return false;
    }

    // Initialize context
    s_ctx.bytes_written = 0;
    s_ctx.start_time_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_ctx.stop_requested = false;

    // Update status
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = SD_REC_STATE_RECORDING;
    const char* fname = strrchr(s_ctx.filepath, '/');
    strncpy(s_status.filename, fname ? fname + 1 : s_ctx.filepath,
            sizeof(s_status.filename) - 1);

    // Enable I2S and codec
    xEventGroupClearBits(s_events, SD_REC_DONE_BIT);
    es8311_mic_enable(true);
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_rx));
    s_rx_enabled = true;
    s_recording = true;

    // Start recording task
    if (xTaskCreate(sd_rec_task, "sd_rec", 6144, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create recording task");
        i2s_channel_disable(s_i2s_rx);
        s_rx_enabled = false;
        es8311_mic_enable(false);
        fclose(s_ctx.file);
        s_ctx.file = NULL;
        s_recording = false;
        s_status.state = SD_REC_STATE_ERROR;
        strncpy(s_status.error_msg, "Task error", sizeof(s_status.error_msg));
        return false;
    }

    ESP_LOGI(TAG, "Recording started: %s", s_ctx.filepath);
    return true;
}

bool sd_recorder_stop(void) {
    if (!s_recording) {
        return false;
    }

    s_status.state = SD_REC_STATE_STOPPING;
    s_ctx.stop_requested = true;
    es8311_mic_enable(false);

    // Wait for task to finish
    if (s_events) {
        xEventGroupWaitBits(s_events, SD_REC_DONE_BIT, pdTRUE, pdTRUE,
                            pdMS_TO_TICKS(3000));
    }

    return true;
}

void sd_recorder_get_status(sd_rec_status_t* status) {
    if (status) {
        *status = s_status;
    }
}

bool sd_recorder_is_recording(void) {
    return s_recording;
}

uint32_t sd_recorder_get_duration_ms(void) {
    if (!s_recording) {
        return s_status.duration_ms;
    }
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    return now_ms - s_ctx.start_time_ms;
}

bool sd_recorder_get_last_filename(char* out, size_t out_len) {
    if (!out || out_len == 0 || s_status.filename[0] == '\0') {
        return false;
    }
    strncpy(out, s_status.filename, out_len - 1);
    out[out_len - 1] = '\0';
    return true;
}
