/**
 * ADF Recorder Implementation
 *
 * ESP-ADF pipeline for SD card audio recording.
 * Pipeline: i2s_stream → wav_encoder → fatfs_stream → SD Card
 */

#include "adf_recorder.h"
#include "board_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#include "audio_pipeline.h"
#include "audio_element.h"
#include "audio_event_iface.h"
#include "audio_common.h"
#include "i2s_stream.h"
#include "wav_encoder.h"
#include "fatfs_stream.h"
#include "filter_resample.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>

static const char* TAG = "adf_recorder";

// Maximum recording duration (2 minutes)
#define MAX_RECORDING_MS 120000

// Pipeline components
static audio_pipeline_handle_t s_pipeline = NULL;
static audio_element_handle_t s_i2s_reader = NULL;
static audio_element_handle_t s_resample = NULL;
static audio_element_handle_t s_wav_encoder = NULL;
static audio_element_handle_t s_fatfs_writer = NULL;
static audio_event_iface_handle_t s_evt = NULL;
static esp_codec_dev_handle_t s_codec_dev = NULL;

// State
static bool s_initialized = false;
static adf_rec_state_t s_state = ADF_REC_STATE_IDLE;
static char s_current_file[ADF_REC_FILENAME_MAX] = {0};
static char s_last_file[ADF_REC_FILENAME_MAX] = {0};
static char s_error_msg[32] = {0};
static uint32_t s_start_time = 0;
static uint32_t s_bytes_written = 0;
static SemaphoreHandle_t s_mutex = NULL;

// I2S handle for IDF 5.x
static i2s_chan_handle_t s_i2s_rx_handle = NULL;

// Recording task
static TaskHandle_t s_rec_task = NULL;

/**
 * Create recordings directory if it doesn't exist
 */
static bool ensure_recordings_dir(void)
{
    struct stat st;
    if (stat(ADF_REC_RECORDINGS_DIR, &st) == 0) {
        return true;  // Directory exists
    }

    if (mkdir(ADF_REC_RECORDINGS_DIR, 0755) != 0) {
        ESP_LOGE(TAG, "Failed to create recordings directory");
        return false;
    }

    ESP_LOGI(TAG, "Created recordings directory: %s", ADF_REC_RECORDINGS_DIR);
    return true;
}

/**
 * Generate filename with timestamp
 */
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
 * Initialize I2S RX channel for IDF 5.x
 */
static bool init_i2s_rx(void)
{
    if (s_i2s_rx_handle) {
        return true;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_I2S_RX_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = BOARD_I2S_DMA_BUFFER_COUNT;
    chan_cfg.dma_frame_num = BOARD_I2S_DMA_BUFFER_SIZE;

    esp_err_t ret = i2s_new_channel(&chan_cfg, NULL, &s_i2s_rx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S RX channel: %s", esp_err_to_name(ret));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(BOARD_AUDIO_BITS, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_RX_BCK,
            .ws = BOARD_I2S_RX_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = BOARD_I2S_RX_DIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(s_i2s_rx_handle, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S std mode: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_rx_handle = NULL;
        return false;
    }

    ret = i2s_channel_enable(s_i2s_rx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable I2S RX channel: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_rx_handle = NULL;
        return false;
    }

    ESP_LOGI(TAG, "I2S RX initialized at %d Hz", BOARD_AUDIO_SAMPLE_RATE);
    return true;
}

/**
 * Initialize ES8311 codec for ADC (microphone) using esp_codec_dev
 */
static bool init_codec(void)
{
    if (s_codec_dev) {
        return true;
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
        .port = BOARD_I2S_RX_PORT,
        .rx_handle = s_i2s_rx_handle,
    };
    const audio_codec_data_if_t* data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!data_if) {
        ESP_LOGE(TAG, "Failed to create I2S data interface");
        return false;
    }

    // Create GPIO interface
    const audio_codec_gpio_if_t* gpio_if = audio_codec_new_gpio();

    // Create ES8311 codec for ADC (microphone)
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_ADC,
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
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec_dev = esp_codec_dev_new(&dev_cfg);
    if (!s_codec_dev) {
        ESP_LOGE(TAG, "Failed to create codec device");
        return false;
    }

    // Configure sample info
    esp_codec_dev_sample_info_t sample_info = {
        .sample_rate = BOARD_AUDIO_SAMPLE_RATE,
        .channel = BOARD_AUDIO_CHANNELS,
        .bits_per_sample = BOARD_AUDIO_BITS,
    };
    esp_codec_dev_open(s_codec_dev, &sample_info);
    esp_codec_dev_set_in_gain(s_codec_dev, 30);  // Microphone gain

    ESP_LOGI(TAG, "ES8311 ADC codec initialized");
    return true;
}

/**
 * Recorder event handler task
 */
static void recorder_task(void* arg)
{
    audio_event_iface_msg_t msg;

    while (1) {
        esp_err_t ret = audio_event_iface_listen(s_evt, &msg, pdMS_TO_TICKS(100));
        if (ret != ESP_OK) {
            // Check for max recording duration
            if (s_state == ADF_REC_STATE_RECORDING) {
                uint32_t elapsed = xTaskGetTickCount() * portTICK_PERIOD_MS - s_start_time;
                if (elapsed >= MAX_RECORDING_MS) {
                    ESP_LOGW(TAG, "Max recording duration reached");
                    adf_recorder_stop();
                }
            }
            continue;
        }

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
}

bool adf_recorder_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing SD recorder");

    // Ensure recordings directory exists
    if (!ensure_recordings_dir()) {
        return false;
    }

    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    // Initialize I2S RX
    if (!init_i2s_rx()) {
        vSemaphoreDelete(s_mutex);
        return false;
    }

    // Initialize codec
    if (!init_codec()) {
        i2s_channel_disable(s_i2s_rx_handle);
        i2s_del_channel(s_i2s_rx_handle);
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

    // Create I2S stream reader (microphone input)
    i2s_stream_cfg_t i2s_cfg = I2S_STREAM_CFG_DEFAULT_WITH_PARA(
        BOARD_I2S_RX_PORT,
        BOARD_AUDIO_SAMPLE_RATE,
        BOARD_AUDIO_BITS,
        AUDIO_STREAM_READER
    );
    s_i2s_reader = i2s_stream_init(&i2s_cfg);

    // Create WAV encoder
    wav_encoder_cfg_t wav_cfg = DEFAULT_WAV_ENCODER_CONFIG();
    s_wav_encoder = wav_encoder_init(&wav_cfg);

    // Create FatFS stream writer
    fatfs_stream_cfg_t fatfs_cfg = FATFS_STREAM_CFG_DEFAULT();
    fatfs_cfg.type = AUDIO_STREAM_WRITER;
    s_fatfs_writer = fatfs_stream_init(&fatfs_cfg);

    // Register elements to pipeline
    audio_pipeline_register(s_pipeline, s_i2s_reader, "i2s");
    audio_pipeline_register(s_pipeline, s_wav_encoder, "wav");
    audio_pipeline_register(s_pipeline, s_fatfs_writer, "file");

    // Link elements: i2s → wav → fatfs
    const char* link_tags[3] = {"i2s", "wav", "file"};
    audio_pipeline_link(s_pipeline, link_tags, 3);

    // Create event listener
    audio_event_iface_cfg_t evt_cfg = AUDIO_EVENT_IFACE_DEFAULT_CFG();
    s_evt = audio_event_iface_init(&evt_cfg);
    audio_pipeline_set_listener(s_pipeline, s_evt);

    // Start event handler task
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

    // Enable codec input
    esp_codec_dev_set_in_mute(s_codec_dev, false);

    // Start pipeline
    esp_err_t ret = audio_pipeline_run(s_pipeline);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start pipeline: %s", esp_err_to_name(ret));
        snprintf(s_error_msg, sizeof(s_error_msg), "Start failed");
        s_state = ADF_REC_STATE_ERROR;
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

    if (s_state != ADF_REC_STATE_RECORDING) {
        return true;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    s_state = ADF_REC_STATE_STOPPING;

    // Mute input
    esp_codec_dev_set_in_mute(s_codec_dev, true);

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

        // Get current bytes written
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

    // Stop event task
    if (s_rec_task) {
        vTaskDelete(s_rec_task);
        s_rec_task = NULL;
    }

    // Cleanup event listener
    if (s_evt) {
        audio_event_iface_destroy(s_evt);
        s_evt = NULL;
    }

    // Stop and cleanup pipeline
    audio_pipeline_terminate(s_pipeline);

    audio_pipeline_unregister(s_pipeline, s_i2s_reader);
    audio_pipeline_unregister(s_pipeline, s_wav_encoder);
    audio_pipeline_unregister(s_pipeline, s_fatfs_writer);

    if (s_resample) {
        audio_pipeline_unregister(s_pipeline, s_resample);
        audio_element_deinit(s_resample);
    }

    audio_element_deinit(s_i2s_reader);
    audio_element_deinit(s_wav_encoder);
    audio_element_deinit(s_fatfs_writer);
    audio_pipeline_deinit(s_pipeline);

    // Close codec
    if (s_codec_dev) {
        esp_codec_dev_close(s_codec_dev);
        esp_codec_dev_delete(s_codec_dev);
        s_codec_dev = NULL;
    }

    // Cleanup I2S
    if (s_i2s_rx_handle) {
        i2s_channel_disable(s_i2s_rx_handle);
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_rx_handle = NULL;
    }

    // Cleanup mutex
    if (s_mutex) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
    }

    s_pipeline = NULL;
    s_i2s_reader = NULL;
    s_resample = NULL;
    s_wav_encoder = NULL;
    s_fatfs_writer = NULL;
    s_initialized = false;

    ESP_LOGI(TAG, "SD recorder deinitialized");
}
