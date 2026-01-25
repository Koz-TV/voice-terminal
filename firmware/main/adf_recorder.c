/**
 * ADF Recorder - SD Card audio recording
 *
 * Uses ESP-ADF pipeline for WAV encoding, inputs PCM via audio_board.
 * Pipeline: audio_board -> raw_stream -> wav_encoder -> fatfs_stream
 */

#include "adf_recorder.h"
#include "audio_board.h"
#include "board_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#include "audio_pipeline.h"
#include "audio_element.h"
#include "audio_event_iface.h"
#include "audio_common.h"
#include "raw_stream.h"
#include "wav_encoder.h"
#include "fatfs_stream.h"

#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>

static const char* TAG = "adf_recorder";

// Maximum recording duration (2 minutes)
#define MAX_RECORDING_MS 120000
#define PCM_BUFFER_SIZE 512

// Pipeline components
static audio_pipeline_handle_t s_pipeline = NULL;
static audio_element_handle_t s_raw_reader = NULL;
static audio_element_handle_t s_wav_encoder = NULL;
static audio_element_handle_t s_fatfs_writer = NULL;
static audio_event_iface_handle_t s_evt = NULL;

// State
static bool s_initialized = false;
static adf_rec_state_t s_state = ADF_REC_STATE_IDLE;
static char s_current_file[ADF_REC_FILENAME_MAX] = {0};
static char s_last_file[ADF_REC_FILENAME_MAX] = {0};
static char s_error_msg[32] = {0};
static uint32_t s_start_time = 0;
static uint32_t s_bytes_written = 0;
static SemaphoreHandle_t s_mutex = NULL;

// Recording task
static TaskHandle_t s_rec_task = NULL;
static volatile bool s_task_running = false;

static bool ensure_recordings_dir(void)
{
    struct stat st;
    if (stat(ADF_REC_RECORDINGS_DIR, &st) == 0) {
        return true;
    }

    if (mkdir(ADF_REC_RECORDINGS_DIR, 0755) != 0) {
        ESP_LOGE(TAG, "Failed to create recordings directory");
        return false;
    }

    ESP_LOGI(TAG, "Created recordings directory: %s", ADF_REC_RECORDINGS_DIR);
    return true;
}

static void generate_filename(char* buf, size_t buf_len)
{
    time_t now;
    struct tm timeinfo;

    time(&now);
    localtime_r(&now, &timeinfo);

    snprintf(buf, buf_len, "%s/REC_%04d%02d%02d_%02d%02d%02d.wav",
             ADF_REC_RECORDINGS_DIR,
             timeinfo.tm_year + 1900,
             timeinfo.tm_mon + 1,
             timeinfo.tm_mday,
             timeinfo.tm_hour,
             timeinfo.tm_min,
             timeinfo.tm_sec);
}

/**
 * Recorder task - reads PCM from audio_board and writes to raw_stream
 */
static void recorder_task(void* arg)
{
    uint8_t* pcm_buf = heap_caps_malloc(PCM_BUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!pcm_buf) {
        ESP_LOGE(TAG, "Failed to allocate PCM buffer");
        s_task_running = false;
        vTaskDelete(NULL);
        return;
    }

    audio_event_iface_msg_t msg;
    s_task_running = true;

    while (s_task_running) {
        // Check for events (non-blocking)
        esp_err_t ret = audio_event_iface_listen(s_evt, &msg, pdMS_TO_TICKS(5));
        if (ret == ESP_OK) {
            if (msg.source_type == AUDIO_ELEMENT_TYPE_ELEMENT) {
                if (msg.cmd == AEL_MSG_CMD_REPORT_STATUS) {
                    audio_element_state_t state = (audio_element_state_t)msg.data;
                    if (state == AEL_STATE_ERROR) {
                        ESP_LOGE(TAG, "Recording error");
                        xSemaphoreTake(s_mutex, portMAX_DELAY);
                        s_state = ADF_REC_STATE_ERROR;
                        snprintf(s_error_msg, sizeof(s_error_msg), "Recording error");
                        xSemaphoreGive(s_mutex);
                    }
                }
            }
        }

        // Check for max recording duration
        if (s_state == ADF_REC_STATE_RECORDING) {
            uint32_t elapsed = xTaskGetTickCount() * portTICK_PERIOD_MS - s_start_time;
            if (elapsed >= MAX_RECORDING_MS) {
                ESP_LOGW(TAG, "Max recording duration reached");
                // Signal to stop (will be handled in main loop)
                xSemaphoreTake(s_mutex, portMAX_DELAY);
                s_state = ADF_REC_STATE_STOPPING;
                xSemaphoreGive(s_mutex);
            }
        }

        // Read PCM from audio_board and write to raw_stream
        if (s_state == ADF_REC_STATE_RECORDING) {
            int bytes_read = audio_board_read(pcm_buf, PCM_BUFFER_SIZE, 50);
            if (bytes_read > 0) {
                raw_stream_write(s_raw_reader, (char*)pcm_buf, bytes_read);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }

    free(pcm_buf);
    vTaskDelete(NULL);
}

bool adf_recorder_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing SD recorder");

    // Ensure audio board is initialized
    if (!audio_board_is_initialized()) {
        ESP_LOGE(TAG, "Audio board not initialized");
        return false;
    }

    // Ensure recordings directory exists
    if (!ensure_recordings_dir()) {
        return false;
    }

    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    // Create audio pipeline
    audio_pipeline_cfg_t pipeline_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    s_pipeline = audio_pipeline_init(&pipeline_cfg);
    if (!s_pipeline) {
        ESP_LOGE(TAG, "Failed to create pipeline");
        vSemaphoreDelete(s_mutex);
        return false;
    }

    // Create raw stream reader (we write to it from audio_board)
    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_READER;
    s_raw_reader = raw_stream_init(&raw_cfg);

    // Create WAV encoder
    wav_encoder_cfg_t wav_cfg = DEFAULT_WAV_ENCODER_CONFIG();
    s_wav_encoder = wav_encoder_init(&wav_cfg);

    // Create FatFS stream writer
    fatfs_stream_cfg_t fatfs_cfg = FATFS_STREAM_CFG_DEFAULT();
    fatfs_cfg.type = AUDIO_STREAM_WRITER;
    s_fatfs_writer = fatfs_stream_init(&fatfs_cfg);

    // Register elements to pipeline
    audio_pipeline_register(s_pipeline, s_raw_reader, "raw");
    audio_pipeline_register(s_pipeline, s_wav_encoder, "wav");
    audio_pipeline_register(s_pipeline, s_fatfs_writer, "file");

    // Link elements: raw -> wav -> fatfs
    const char* link_tags[3] = {"raw", "wav", "file"};
    audio_pipeline_link(s_pipeline, link_tags, 3);

    // Create event listener
    audio_event_iface_cfg_t evt_cfg = AUDIO_EVENT_IFACE_DEFAULT_CFG();
    s_evt = audio_event_iface_init(&evt_cfg);
    audio_pipeline_set_listener(s_pipeline, s_evt);

    // Start recording task
    xTaskCreate(recorder_task, "recorder_task", 4096, NULL, 5, &s_rec_task);

    s_initialized = true;
    ESP_LOGI(TAG, "SD recorder initialized");
    return true;
}

bool adf_recorder_start(void)
{
    if (!s_initialized) {
        ESP_LOGE(TAG, "Recorder not initialized");
        return false;
    }

    if (s_state == ADF_REC_STATE_RECORDING) {
        ESP_LOGW(TAG, "Already recording");
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    // Generate filename
    generate_filename(s_current_file, sizeof(s_current_file));

    // Set URI for fatfs stream
    audio_element_set_uri(s_fatfs_writer, s_current_file);

    // Set audio info for WAV encoder
    audio_element_info_t info = {
        .sample_rates = BOARD_AUDIO_SAMPLE_RATE,
        .channels = BOARD_AUDIO_CHANNELS,
        .bits = BOARD_AUDIO_BITS,
    };
    audio_element_setinfo(s_wav_encoder, &info);

    // Enable microphone via audio_board
    audio_board_enable_mic(true);

    // Start pipeline
    esp_err_t ret = audio_pipeline_run(s_pipeline);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start pipeline: %s", esp_err_to_name(ret));
        snprintf(s_error_msg, sizeof(s_error_msg), "Start failed");
        s_state = ADF_REC_STATE_ERROR;
        audio_board_enable_mic(false);
        xSemaphoreGive(s_mutex);
        return false;
    }

    s_state = ADF_REC_STATE_RECORDING;
    s_start_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
    s_bytes_written = 0;
    s_error_msg[0] = '\0';

    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Recording started: %s", s_current_file);
    return true;
}

bool adf_recorder_stop(void)
{
    if (!s_initialized) {
        return false;
    }

    if (s_state != ADF_REC_STATE_RECORDING && s_state != ADF_REC_STATE_STOPPING) {
        return true;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    s_state = ADF_REC_STATE_STOPPING;

    // Disable microphone first
    audio_board_enable_mic(false);

    // Small delay to flush remaining data
    vTaskDelay(pdMS_TO_TICKS(50));

    // Stop pipeline
    audio_pipeline_stop(s_pipeline);
    audio_pipeline_wait_for_stop(s_pipeline);
    audio_pipeline_reset_ringbuffer(s_pipeline);
    audio_pipeline_reset_elements(s_pipeline);

    // Get bytes written
    audio_element_info_t info = {0};
    audio_element_getinfo(s_fatfs_writer, &info);
    s_bytes_written = info.byte_pos;

    // Save last filename
    strncpy(s_last_file, s_current_file, sizeof(s_last_file));

    s_state = ADF_REC_STATE_IDLE;

    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Recording stopped: %s (%lu bytes)", s_last_file, (unsigned long)s_bytes_written);
    return true;
}

void adf_recorder_get_status(adf_rec_status_t* status)
{
    if (!status) {
        return;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    status->state = s_state;

    if (s_state == ADF_REC_STATE_RECORDING) {
        status->duration_ms = xTaskGetTickCount() * portTICK_PERIOD_MS - s_start_time;

        audio_element_info_t info = {0};
        audio_element_getinfo(s_fatfs_writer, &info);
        status->bytes_written = info.byte_pos;

        strncpy(status->filename, s_current_file, ADF_REC_FILENAME_MAX);
    } else {
        status->duration_ms = 0;
        status->bytes_written = s_bytes_written;
        strncpy(status->filename, s_last_file, ADF_REC_FILENAME_MAX);
    }

    strncpy(status->error_msg, s_error_msg, sizeof(status->error_msg));

    xSemaphoreGive(s_mutex);
}

bool adf_recorder_is_recording(void)
{
    return s_state == ADF_REC_STATE_RECORDING;
}

uint32_t adf_recorder_get_duration_ms(void)
{
    if (s_state != ADF_REC_STATE_RECORDING) {
        return 0;
    }

    return xTaskGetTickCount() * portTICK_PERIOD_MS - s_start_time;
}

bool adf_recorder_get_last_filename(char* out, size_t out_len)
{
    if (!out || out_len == 0) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    if (s_last_file[0] == '\0') {
        xSemaphoreGive(s_mutex);
        return false;
    }

    strncpy(out, s_last_file, out_len);
    out[out_len - 1] = '\0';

    xSemaphoreGive(s_mutex);
    return true;
}

void adf_recorder_deinit(void)
{
    if (!s_initialized) {
        return;
    }

    ESP_LOGI(TAG, "Deinitializing SD recorder");

    // Stop recording if active
    if (s_state == ADF_REC_STATE_RECORDING) {
        adf_recorder_stop();
    }

    // Stop recording task
    s_task_running = false;
    vTaskDelay(pdMS_TO_TICKS(100));  // Give task time to exit

    // Cleanup event listener
    if (s_evt) {
        audio_event_iface_destroy(s_evt);
        s_evt = NULL;
    }

    // Stop and cleanup pipeline
    audio_pipeline_terminate(s_pipeline);

    audio_pipeline_unregister(s_pipeline, s_raw_reader);
    audio_pipeline_unregister(s_pipeline, s_wav_encoder);
    audio_pipeline_unregister(s_pipeline, s_fatfs_writer);

    audio_element_deinit(s_raw_reader);
    audio_element_deinit(s_wav_encoder);
    audio_element_deinit(s_fatfs_writer);
    audio_pipeline_deinit(s_pipeline);

    // Cleanup mutex
    if (s_mutex) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
    }

    s_pipeline = NULL;
    s_raw_reader = NULL;
    s_wav_encoder = NULL;
    s_fatfs_writer = NULL;
    s_rec_task = NULL;
    s_initialized = false;

    ESP_LOGI(TAG, "SD recorder deinitialized");
}
