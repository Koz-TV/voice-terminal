/**
 * ADF Player - SD Card audio playback
 *
 * Uses ESP-ADF pipeline for MP3/WAV decoding, outputs PCM via audio_board.
 * Pipeline: fatfs_stream -> decoder -> raw_stream -> audio_board
 */

#include "adf_player.h"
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
#include "fatfs_stream.h"
#include "raw_stream.h"
#include "mp3_decoder.h"
#include "wav_decoder.h"

#include <string.h>
#include <sys/stat.h>

static const char* TAG = "adf_player";

#define VOLUME_STEP 5
#define VOLUME_MIN 0
#define VOLUME_MAX 100
#define PCM_BUFFER_SIZE 1024

// Pipeline components
static audio_pipeline_handle_t s_pipeline = NULL;
static audio_element_handle_t s_fatfs_reader = NULL;
static audio_element_handle_t s_mp3_decoder = NULL;
static audio_element_handle_t s_wav_decoder = NULL;
static audio_element_handle_t s_raw_writer = NULL;
static audio_event_iface_handle_t s_evt = NULL;

// State
static bool s_initialized = false;
static adf_play_state_t s_state = ADF_PLAY_STATE_IDLE;
static adf_play_format_t s_format = ADF_PLAY_FORMAT_UNKNOWN;
static char s_current_file[ADF_PLAY_FILENAME_MAX] = {0};
static char s_error_msg[32] = {0};
static uint8_t s_volume = 70;
static uint32_t s_duration_ms = 0;
static uint32_t s_file_size = 0;
static SemaphoreHandle_t s_mutex = NULL;

// Playback task
static TaskHandle_t s_play_task = NULL;
static volatile bool s_task_running = false;
static volatile bool s_music_info_received = false;

static adf_play_format_t detect_format(const char* filepath)
{
    if (!filepath) {
        return ADF_PLAY_FORMAT_UNKNOWN;
    }

    const char* ext = strrchr(filepath, '.');
    if (!ext) {
        return ADF_PLAY_FORMAT_UNKNOWN;
    }

    if (strcasecmp(ext, ".mp3") == 0) {
        return ADF_PLAY_FORMAT_MP3;
    } else if (strcasecmp(ext, ".wav") == 0) {
        return ADF_PLAY_FORMAT_WAV;
    }

    return ADF_PLAY_FORMAT_UNKNOWN;
}

static uint32_t get_file_size(const char* filepath)
{
    struct stat st;
    if (stat(filepath, &st) == 0) {
        return (uint32_t)st.st_size;
    }
    return 0;
}

/**
 * Playback task - reads decoded PCM from raw_stream and writes to audio_board
 */
static void player_task(void* arg)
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
        esp_err_t ret = audio_event_iface_listen(s_evt, &msg, pdMS_TO_TICKS(10));
        if (ret == ESP_OK) {
            if (msg.source_type == AUDIO_ELEMENT_TYPE_ELEMENT) {
                if (msg.cmd == AEL_MSG_CMD_REPORT_MUSIC_INFO) {
                    audio_element_info_t info = {0};
                    audio_element_getinfo(msg.source, &info);
                    ESP_LOGI(TAG, "Music info: rate=%d, bits=%d, ch=%d",
                             info.sample_rates, info.bits, info.channels);

                    // Update codec sample rate BEFORE allowing audio output
                    audio_board_set_speaker_rate(info.sample_rates, info.bits, info.channels);
                    s_music_info_received = true;

                    // Calculate duration for WAV
                    if (s_format == ADF_PLAY_FORMAT_WAV && info.sample_rates > 0 && info.channels > 0) {
                        uint32_t bytes_per_sec = info.sample_rates * info.channels * (info.bits / 8);
                        if (bytes_per_sec > 0) {
                            s_duration_ms = (s_file_size * 1000) / bytes_per_sec;
                        }
                    }
                }

                if (msg.cmd == AEL_MSG_CMD_REPORT_STATUS) {
                    audio_element_state_t state = (audio_element_state_t)msg.data;
                    if (state == AEL_STATE_FINISHED) {
                        ESP_LOGI(TAG, "Playback finished");
                        xSemaphoreTake(s_mutex, portMAX_DELAY);
                        s_state = ADF_PLAY_STATE_IDLE;
                        xSemaphoreGive(s_mutex);
                    } else if (state == AEL_STATE_ERROR) {
                        ESP_LOGE(TAG, "Playback error");
                        xSemaphoreTake(s_mutex, portMAX_DELAY);
                        s_state = ADF_PLAY_STATE_ERROR;
                        snprintf(s_error_msg, sizeof(s_error_msg), "Decode error");
                        xSemaphoreGive(s_mutex);
                    }
                }
            }
        }

        // Read PCM from raw_stream and write to audio_board
        // Wait for music info before writing (ensures correct sample rate)
        if (s_state == ADF_PLAY_STATE_PLAYING && s_music_info_received) {
            int bytes_read = raw_stream_read(s_raw_writer, (char*)pcm_buf, PCM_BUFFER_SIZE);
            if (bytes_read > 0) {
                audio_board_write(pcm_buf, bytes_read, 100);
            } else if (bytes_read == 0) {
                // No data available, small delay
                vTaskDelay(pdMS_TO_TICKS(5));
            } else {
                // Error or end of stream
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        } else if (s_state == ADF_PLAY_STATE_PLAYING && !s_music_info_received) {
            // Waiting for music info, short delay
            vTaskDelay(pdMS_TO_TICKS(5));
        } else if (s_state == ADF_PLAY_STATE_PAUSED) {
            vTaskDelay(pdMS_TO_TICKS(50));
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    free(pcm_buf);
    vTaskDelete(NULL);
}

bool adf_player_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing SD player");

    // Ensure audio board is initialized
    if (!audio_board_is_initialized()) {
        ESP_LOGE(TAG, "Audio board not initialized");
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

    // Create FatFS stream reader
    fatfs_stream_cfg_t fatfs_cfg = FATFS_STREAM_CFG_DEFAULT();
    fatfs_cfg.type = AUDIO_STREAM_READER;
    s_fatfs_reader = fatfs_stream_init(&fatfs_cfg);

    // Create MP3 decoder
    mp3_decoder_cfg_t mp3_cfg = DEFAULT_MP3_DECODER_CONFIG();
    s_mp3_decoder = mp3_decoder_init(&mp3_cfg);

    // Create WAV decoder
    wav_decoder_cfg_t wav_cfg = DEFAULT_WAV_DECODER_CONFIG();
    s_wav_decoder = wav_decoder_init(&wav_cfg);

    // Create raw stream writer (we'll read from it and write to audio_board)
    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_WRITER;
    s_raw_writer = raw_stream_init(&raw_cfg);

    // Register elements to pipeline
    audio_pipeline_register(s_pipeline, s_fatfs_reader, "file");
    audio_pipeline_register(s_pipeline, s_mp3_decoder, "mp3");
    audio_pipeline_register(s_pipeline, s_wav_decoder, "wav");
    audio_pipeline_register(s_pipeline, s_raw_writer, "raw");

    // Create event listener with larger queue
    audio_event_iface_cfg_t evt_cfg = AUDIO_EVENT_IFACE_DEFAULT_CFG();
    evt_cfg.external_queue_size = 20;  // Increase from default
    evt_cfg.internal_queue_size = 20;
    evt_cfg.queue_set_size = 20;
    s_evt = audio_event_iface_init(&evt_cfg);
    audio_pipeline_set_listener(s_pipeline, s_evt);

    // Start playback task
    xTaskCreate(player_task, "player_task", 4096, NULL, 5, &s_play_task);

    // Set initial volume
    audio_board_set_volume(s_volume);

    s_initialized = true;
    ESP_LOGI(TAG, "SD player initialized");
    return true;
}

static bool link_pipeline_for_format(adf_play_format_t format)
{
    audio_pipeline_unlink(s_pipeline);

    const char* link_tags[3];
    int num_links = 3;

    if (format == ADF_PLAY_FORMAT_MP3) {
        link_tags[0] = "file";
        link_tags[1] = "mp3";
        link_tags[2] = "raw";
    } else if (format == ADF_PLAY_FORMAT_WAV) {
        link_tags[0] = "file";
        link_tags[1] = "wav";
        link_tags[2] = "raw";
    } else {
        ESP_LOGE(TAG, "Unknown format");
        return false;
    }

    esp_err_t ret = audio_pipeline_link(s_pipeline, link_tags, num_links);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to link pipeline: %s", esp_err_to_name(ret));
        return false;
    }

    return true;
}

static bool start_playback(const char* filepath, adf_play_format_t format)
{
    if (!s_initialized) {
        ESP_LOGE(TAG, "Player not initialized");
        return false;
    }

    // Stop any current playback
    if (s_state == ADF_PLAY_STATE_PLAYING || s_state == ADF_PLAY_STATE_PAUSED) {
        adf_player_stop();
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    if (!link_pipeline_for_format(format)) {
        xSemaphoreGive(s_mutex);
        return false;
    }

    // Store file info
    s_format = format;
    strncpy(s_current_file, filepath, ADF_PLAY_FILENAME_MAX - 1);
    s_current_file[ADF_PLAY_FILENAME_MAX - 1] = '\0';
    s_file_size = get_file_size(filepath);
    s_duration_ms = 0;
    s_error_msg[0] = '\0';
    s_music_info_received = false;  // Wait for new music info

    // Set URI for fatfs stream
    audio_element_set_uri(s_fatfs_reader, filepath);

    // Enable speaker and unmute
    audio_board_enable_speaker(true);
    audio_board_set_mute(false);

    esp_err_t ret = audio_pipeline_run(s_pipeline);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to run pipeline: %s", esp_err_to_name(ret));
        snprintf(s_error_msg, sizeof(s_error_msg), "Start failed");
        s_state = ADF_PLAY_STATE_ERROR;
        xSemaphoreGive(s_mutex);
        return false;
    }

    s_state = ADF_PLAY_STATE_PLAYING;
    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Playing: %s (%s)", filepath,
             format == ADF_PLAY_FORMAT_MP3 ? "MP3" : "WAV");
    return true;
}

bool adf_player_play(const char* filepath)
{
    adf_play_format_t format = detect_format(filepath);
    if (format == ADF_PLAY_FORMAT_UNKNOWN) {
        ESP_LOGE(TAG, "Unknown audio format: %s", filepath);
        return false;
    }
    return start_playback(filepath, format);
}

bool adf_player_play_wav(const char* filepath)
{
    return start_playback(filepath, ADF_PLAY_FORMAT_WAV);
}

bool adf_player_play_mp3(const char* filepath)
{
    return start_playback(filepath, ADF_PLAY_FORMAT_MP3);
}

bool adf_player_pause(void)
{
    if (!s_initialized || s_state != ADF_PLAY_STATE_PLAYING) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    // Fade out
    audio_board_set_mute(true);
    vTaskDelay(pdMS_TO_TICKS(10));

    audio_pipeline_pause(s_pipeline);
    s_state = ADF_PLAY_STATE_PAUSED;

    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Playback paused");
    return true;
}

bool adf_player_resume(void)
{
    if (!s_initialized || s_state != ADF_PLAY_STATE_PAUSED) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    audio_pipeline_resume(s_pipeline);

    // Fade in
    audio_board_set_mute(false);

    s_state = ADF_PLAY_STATE_PLAYING;

    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Playback resumed");
    return true;
}

bool adf_player_stop(void)
{
    if (!s_initialized) {
        return false;
    }

    if (s_state == ADF_PLAY_STATE_IDLE) {
        return true;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    s_state = ADF_PLAY_STATE_STOPPING;

    // Fade out
    audio_board_set_mute(true);
    vTaskDelay(pdMS_TO_TICKS(10));

    audio_pipeline_stop(s_pipeline);
    audio_pipeline_wait_for_stop(s_pipeline);
    audio_pipeline_reset_ringbuffer(s_pipeline);
    audio_pipeline_reset_elements(s_pipeline);

    s_state = ADF_PLAY_STATE_IDLE;
    s_format = ADF_PLAY_FORMAT_UNKNOWN;

    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Playback stopped");
    return true;
}

void adf_player_get_status(adf_play_status_t* status)
{
    if (!status) {
        return;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    status->state = s_state;
    status->format = s_format;
    status->duration_ms = s_duration_ms;
    status->bytes_total = s_file_size;

    if (s_fatfs_reader && (s_state == ADF_PLAY_STATE_PLAYING || s_state == ADF_PLAY_STATE_PAUSED)) {
        audio_element_info_t info = {0};
        audio_element_getinfo(s_fatfs_reader, &info);
        status->bytes_played = info.byte_pos;

        if (s_file_size > 0 && s_duration_ms > 0) {
            status->position_ms = (uint32_t)((uint64_t)info.byte_pos * s_duration_ms / s_file_size);
        } else {
            status->position_ms = 0;
        }
    } else {
        status->bytes_played = 0;
        status->position_ms = 0;
    }

    strncpy(status->filename, s_current_file, ADF_PLAY_FILENAME_MAX);
    strncpy(status->error_msg, s_error_msg, sizeof(status->error_msg));

    xSemaphoreGive(s_mutex);
}

bool adf_player_is_playing(void)
{
    return s_state == ADF_PLAY_STATE_PLAYING;
}

bool adf_player_is_paused(void)
{
    return s_state == ADF_PLAY_STATE_PAUSED;
}

uint8_t adf_player_get_progress(void)
{
    if (s_state != ADF_PLAY_STATE_PLAYING && s_state != ADF_PLAY_STATE_PAUSED) {
        return 0;
    }

    if (s_file_size == 0) {
        return 0;
    }

    audio_element_info_t info = {0};
    audio_element_getinfo(s_fatfs_reader, &info);

    return (uint8_t)((info.byte_pos * 100) / s_file_size);
}

uint8_t adf_player_get_volume(void)
{
    return s_volume;
}

void adf_player_set_volume(uint8_t vol)
{
    if (vol > VOLUME_MAX) {
        vol = VOLUME_MAX;
    }

    s_volume = vol;
    audio_board_set_volume(vol);
}

void adf_player_volume_up(void)
{
    uint8_t new_vol = s_volume + VOLUME_STEP;
    if (new_vol > VOLUME_MAX) {
        new_vol = VOLUME_MAX;
    }
    adf_player_set_volume(new_vol);
}

void adf_player_volume_down(void)
{
    uint8_t new_vol = s_volume > VOLUME_STEP ? s_volume - VOLUME_STEP : VOLUME_MIN;
    adf_player_set_volume(new_vol);
}

void adf_player_deinit(void)
{
    if (!s_initialized) {
        return;
    }

    ESP_LOGI(TAG, "Deinitializing SD player");

    adf_player_stop();

    // Stop playback task
    s_task_running = false;
    vTaskDelay(pdMS_TO_TICKS(100));  // Give task time to exit

    // Cleanup event listener
    if (s_evt) {
        audio_event_iface_destroy(s_evt);
        s_evt = NULL;
    }

    // Stop and cleanup pipeline
    audio_pipeline_terminate(s_pipeline);

    audio_pipeline_unregister(s_pipeline, s_fatfs_reader);
    audio_pipeline_unregister(s_pipeline, s_mp3_decoder);
    audio_pipeline_unregister(s_pipeline, s_wav_decoder);
    audio_pipeline_unregister(s_pipeline, s_raw_writer);

    audio_element_deinit(s_fatfs_reader);
    audio_element_deinit(s_mp3_decoder);
    audio_element_deinit(s_wav_decoder);
    audio_element_deinit(s_raw_writer);
    audio_pipeline_deinit(s_pipeline);

    // Cleanup mutex
    if (s_mutex) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
    }

    s_pipeline = NULL;
    s_fatfs_reader = NULL;
    s_mp3_decoder = NULL;
    s_wav_decoder = NULL;
    s_raw_writer = NULL;
    s_play_task = NULL;
    s_initialized = false;

    // Mute speaker
    audio_board_set_mute(true);

    ESP_LOGI(TAG, "SD player deinitialized");
}
