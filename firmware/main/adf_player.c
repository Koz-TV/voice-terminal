/**
 * ADF Player Implementation
 *
 * ESP-ADF pipeline for SD card audio playback.
 * Pipeline: fatfs_stream → decoder → resample → i2s_stream → ES8311
 */

#include "adf_player.h"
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
#include "i2s_stream.h"
#include "mp3_decoder.h"
#include "wav_decoder.h"
#include "filter_resample.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

#include <string.h>
#include <sys/stat.h>

static const char* TAG = "adf_player";

// Volume step size
#define VOLUME_STEP 5
#define VOLUME_MIN 0
#define VOLUME_MAX 100

// Pipeline components
static audio_pipeline_handle_t s_pipeline = NULL;
static audio_element_handle_t s_fatfs_reader = NULL;
static audio_element_handle_t s_mp3_decoder = NULL;
static audio_element_handle_t s_wav_decoder = NULL;
static audio_element_handle_t s_resample = NULL;
static audio_element_handle_t s_i2s_writer = NULL;
static audio_event_iface_handle_t s_evt = NULL;
static esp_codec_dev_handle_t s_codec_dev = NULL;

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

// I2S handle for IDF 5.x
static i2s_chan_handle_t s_i2s_tx_handle = NULL;

// Playback task
static TaskHandle_t s_play_task = NULL;

/**
 * Detect audio format from file extension
 */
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

/**
 * Get file size
 */
static uint32_t get_file_size(const char* filepath)
{
    struct stat st;
    if (stat(filepath, &st) == 0) {
        return (uint32_t)st.st_size;
    }
    return 0;
}

/**
 * Initialize I2S TX channel for IDF 5.x
 */
static bool init_i2s_tx(void)
{
    if (s_i2s_tx_handle) {
        return true;  // Already initialized
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_I2S_TX_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = BOARD_I2S_DMA_BUFFER_COUNT;
    chan_cfg.dma_frame_num = BOARD_I2S_DMA_BUFFER_SIZE * 4;  // Larger buffer for file playback

    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S channel: %s", esp_err_to_name(ret));
        return false;
    }

    // Configure for 44100 Hz by default (most common for MP3/WAV)
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(BOARD_AUDIO_BITS, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_TX_BCK,
            .ws = BOARD_I2S_TX_WS,
            .dout = BOARD_I2S_TX_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(s_i2s_tx_handle, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S std mode: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
        return false;
    }

    ret = i2s_channel_enable(s_i2s_tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable I2S channel: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
        return false;
    }

    ESP_LOGI(TAG, "I2S TX initialized");
    return true;
}

/**
 * Initialize ES8311 codec using esp_codec_dev
 */
static bool init_codec(void)
{
    if (s_codec_dev) {
        return true;  // Already initialized
    }

    // Create I2C control interface
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BOARD_ES8311_I2C_PORT,
        .addr = BOARD_ES8311_I2C_ADDR,
    };
    const audio_codec_ctrl_if_t* ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!ctrl_if) {
        ESP_LOGE(TAG, "Failed to create I2C control interface");
        return false;
    }

    // Create I2S data interface
    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = BOARD_I2S_TX_PORT,
        .tx_handle = s_i2s_tx_handle,
    };
    const audio_codec_data_if_t* data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!data_if) {
        ESP_LOGE(TAG, "Failed to create I2S data interface");
        return false;
    }

    // Create GPIO interface
    const audio_codec_gpio_if_t* gpio_if = audio_codec_new_gpio();

    // Create ES8311 codec
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = -1,
        .use_mclk = false,
    };
    const audio_codec_if_t* codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) {
        ESP_LOGE(TAG, "Failed to create ES8311 codec");
        return false;
    }

    // Create codec device
    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec_dev = esp_codec_dev_new(&dev_cfg);
    if (!s_codec_dev) {
        ESP_LOGE(TAG, "Failed to create codec device");
        return false;
    }

    // Configure sample info (will be updated per file)
    esp_codec_dev_sample_info_t sample_info = {
        .sample_rate = 44100,
        .channel = 2,
        .bits_per_sample = BOARD_AUDIO_BITS,
    };
    esp_codec_dev_open(s_codec_dev, &sample_info);
    esp_codec_dev_set_out_vol(s_codec_dev, s_volume);

    ESP_LOGI(TAG, "ES8311 codec initialized");
    return true;
}

/**
 * Pipeline event handler task
 */
static void player_task(void* arg)
{
    audio_event_iface_msg_t msg;

    while (1) {
        esp_err_t ret = audio_event_iface_listen(s_evt, &msg, portMAX_DELAY);
        if (ret != ESP_OK) {
            continue;
        }

        if (msg.source_type == AUDIO_ELEMENT_TYPE_ELEMENT) {
            // Check for music info from decoder
            if (msg.cmd == AEL_MSG_CMD_REPORT_MUSIC_INFO) {
                audio_element_info_t info = {0};
                audio_element_getinfo(msg.source, &info);
                ESP_LOGI(TAG, "Music info: rate=%d, bits=%d, ch=%d",
                         info.sample_rates, info.bits, info.channels);

                // Update codec sample rate
                if (s_codec_dev) {
                    esp_codec_dev_sample_info_t sample_info = {
                        .sample_rate = info.sample_rates,
                        .channel = info.channels,
                        .bits_per_sample = info.bits,
                    };
                    esp_codec_dev_close(s_codec_dev);
                    esp_codec_dev_open(s_codec_dev, &sample_info);
                    esp_codec_dev_set_out_vol(s_codec_dev, s_volume);
                }

                // Calculate duration
                if (s_format == ADF_PLAY_FORMAT_WAV && info.sample_rates > 0 && info.channels > 0) {
                    uint32_t bytes_per_sec = info.sample_rates * info.channels * (info.bits / 8);
                    if (bytes_per_sec > 0) {
                        s_duration_ms = (s_file_size * 1000) / bytes_per_sec;
                    }
                }

                // Update I2S sample rate
                i2s_stream_set_clk(s_i2s_writer, info.sample_rates, info.bits, info.channels);
            }

            // Check for finished state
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
}

bool adf_player_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing SD player");

    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    // Initialize I2S
    if (!init_i2s_tx()) {
        vSemaphoreDelete(s_mutex);
        return false;
    }

    // Initialize codec
    if (!init_codec()) {
        i2s_channel_disable(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_tx_handle);
        vSemaphoreDelete(s_mutex);
        return false;
    }

    // Create audio pipeline
    audio_pipeline_cfg_t pipeline_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    s_pipeline = audio_pipeline_init(&pipeline_cfg);
    if (!s_pipeline) {
        ESP_LOGE(TAG, "Failed to create pipeline");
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

    // Create resample filter (for sample rate conversion if needed)
    rsp_filter_cfg_t rsp_cfg = DEFAULT_RESAMPLE_FILTER_CONFIG();
    rsp_cfg.src_rate = 44100;
    rsp_cfg.src_ch = 2;
    rsp_cfg.dest_rate = 44100;
    rsp_cfg.dest_ch = 2;
    s_resample = rsp_filter_init(&rsp_cfg);

    // Create I2S stream writer
    i2s_stream_cfg_t i2s_cfg = I2S_STREAM_CFG_DEFAULT_WITH_PARA(
        BOARD_I2S_TX_PORT,
        44100,
        BOARD_AUDIO_BITS,
        AUDIO_STREAM_WRITER
    );
    s_i2s_writer = i2s_stream_init(&i2s_cfg);

    // Register all elements to pipeline
    audio_pipeline_register(s_pipeline, s_fatfs_reader, "file");
    audio_pipeline_register(s_pipeline, s_mp3_decoder, "mp3");
    audio_pipeline_register(s_pipeline, s_wav_decoder, "wav");
    audio_pipeline_register(s_pipeline, s_resample, "rsp");
    audio_pipeline_register(s_pipeline, s_i2s_writer, "i2s");

    // Create event listener
    audio_event_iface_cfg_t evt_cfg = AUDIO_EVENT_IFACE_DEFAULT_CFG();
    s_evt = audio_event_iface_init(&evt_cfg);
    audio_pipeline_set_listener(s_pipeline, s_evt);

    // Start event handler task
    xTaskCreate(player_task, "player_task", 4096, NULL, 5, &s_play_task);

    s_initialized = true;
    ESP_LOGI(TAG, "SD player initialized");
    return true;
}

/**
 * Link pipeline for specific format
 */
static bool link_pipeline_for_format(adf_play_format_t format)
{
    // Unlink any existing links
    audio_pipeline_unlink(s_pipeline);

    const char* link_tags[4];
    int num_links;

    if (format == ADF_PLAY_FORMAT_MP3) {
        link_tags[0] = "file";
        link_tags[1] = "mp3";
        link_tags[2] = "i2s";
        num_links = 3;
    } else if (format == ADF_PLAY_FORMAT_WAV) {
        link_tags[0] = "file";
        link_tags[1] = "wav";
        link_tags[2] = "i2s";
        num_links = 3;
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

/**
 * Start playback of a file
 */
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

    // Link pipeline for format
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

    // Set URI for fatfs stream
    audio_element_set_uri(s_fatfs_reader, filepath);

    // Unmute and start pipeline
    esp_codec_dev_set_out_mute(s_codec_dev, false);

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
    esp_codec_dev_set_out_mute(s_codec_dev, true);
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
    esp_codec_dev_set_out_mute(s_codec_dev, false);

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
    esp_codec_dev_set_out_mute(s_codec_dev, true);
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

    // Get current position from fatfs stream
    if (s_fatfs_reader && (s_state == ADF_PLAY_STATE_PLAYING || s_state == ADF_PLAY_STATE_PAUSED)) {
        audio_element_info_t info = {0};
        audio_element_getinfo(s_fatfs_reader, &info);
        status->bytes_played = info.byte_pos;

        // Estimate position based on bytes played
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

    if (s_codec_dev) {
        esp_codec_dev_set_out_vol(s_codec_dev, vol);
    }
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

    // Stop playback
    adf_player_stop();

    // Stop event task
    if (s_play_task) {
        vTaskDelete(s_play_task);
        s_play_task = NULL;
    }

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
    audio_pipeline_unregister(s_pipeline, s_resample);
    audio_pipeline_unregister(s_pipeline, s_i2s_writer);

    audio_element_deinit(s_fatfs_reader);
    audio_element_deinit(s_mp3_decoder);
    audio_element_deinit(s_wav_decoder);
    audio_element_deinit(s_resample);
    audio_element_deinit(s_i2s_writer);
    audio_pipeline_deinit(s_pipeline);

    // Close codec
    if (s_codec_dev) {
        esp_codec_dev_close(s_codec_dev);
        esp_codec_dev_delete(s_codec_dev);
        s_codec_dev = NULL;
    }

    // Cleanup I2S
    if (s_i2s_tx_handle) {
        i2s_channel_disable(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
    }

    // Cleanup mutex
    if (s_mutex) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
    }

    s_pipeline = NULL;
    s_fatfs_reader = NULL;
    s_mp3_decoder = NULL;
    s_wav_decoder = NULL;
    s_resample = NULL;
    s_i2s_writer = NULL;
    s_initialized = false;

    ESP_LOGI(TAG, "SD player deinitialized");
}
