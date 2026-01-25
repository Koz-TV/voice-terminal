/**
 * ADF Talk Mode Implementation
 *
 * ESP-ADF pipeline for HTTP PCM streaming to speaker.
 * Pipeline: raw_stream → i2s_stream → ES8311
 */

#include "adf_talk.h"
#include "board_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "audio_pipeline.h"
#include "audio_element.h"
#include "raw_stream.h"
#include "i2s_stream.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

static const char* TAG = "adf_talk";

// Pipeline components
static audio_pipeline_handle_t s_pipeline = NULL;
static audio_element_handle_t s_raw_writer = NULL;
static audio_element_handle_t s_i2s_writer = NULL;
static esp_codec_dev_handle_t s_codec_dev = NULL;
static bool s_initialized = false;
static bool s_active = false;

// I2S handles for IDF 5.x
static i2s_chan_handle_t s_i2s_tx_handle = NULL;

/**
 * Initialize ES8311 codec using esp_codec_dev
 */
static bool init_codec(void)
{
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
        .pa_pin = -1,  // No PA pin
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

    // Configure sample info
    esp_codec_dev_sample_info_t sample_info = {
        .sample_rate = BOARD_AUDIO_SAMPLE_RATE,
        .channel = BOARD_AUDIO_CHANNELS,
        .bits_per_sample = BOARD_AUDIO_BITS,
    };
    esp_codec_dev_open(s_codec_dev, &sample_info);
    esp_codec_dev_set_out_vol(s_codec_dev, 70);  // Default volume

    ESP_LOGI(TAG, "ES8311 codec initialized");
    return true;
}

/**
 * Initialize I2S TX channel for IDF 5.x
 */
static bool init_i2s_tx(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_I2S_TX_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = BOARD_I2S_DMA_BUFFER_COUNT;
    chan_cfg.dma_frame_num = BOARD_I2S_DMA_BUFFER_SIZE;

    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S channel: %s", esp_err_to_name(ret));
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(BOARD_AUDIO_BITS, I2S_SLOT_MODE_MONO),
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

    ESP_LOGI(TAG, "I2S TX initialized at %d Hz", BOARD_AUDIO_SAMPLE_RATE);
    return true;
}

bool adf_talk_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing talk mode pipeline");

    // Initialize I2S
    if (!init_i2s_tx()) {
        return false;
    }

    // Initialize codec
    if (!init_codec()) {
        i2s_channel_disable(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
        return false;
    }

    // Create audio pipeline
    audio_pipeline_cfg_t pipeline_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    s_pipeline = audio_pipeline_init(&pipeline_cfg);
    if (!s_pipeline) {
        ESP_LOGE(TAG, "Failed to create pipeline");
        return false;
    }

    // Create raw stream writer (we write PCM data to this)
    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_WRITER;
    raw_cfg.out_rb_size = BOARD_RINGBUF_SIZE;
    s_raw_writer = raw_stream_init(&raw_cfg);
    if (!s_raw_writer) {
        ESP_LOGE(TAG, "Failed to create raw stream");
        audio_pipeline_deinit(s_pipeline);
        return false;
    }

    // Create I2S stream writer
    i2s_stream_cfg_t i2s_cfg = I2S_STREAM_CFG_DEFAULT_WITH_PARA(
        BOARD_I2S_TX_PORT,
        BOARD_AUDIO_SAMPLE_RATE,
        BOARD_AUDIO_BITS,
        AUDIO_STREAM_WRITER
    );
    i2s_cfg.need_expand = false;
    i2s_cfg.expand_src_bits = BOARD_AUDIO_BITS;
    s_i2s_writer = i2s_stream_init(&i2s_cfg);
    if (!s_i2s_writer) {
        ESP_LOGE(TAG, "Failed to create I2S stream");
        audio_element_deinit(s_raw_writer);
        audio_pipeline_deinit(s_pipeline);
        return false;
    }

    // Register elements to pipeline
    audio_pipeline_register(s_pipeline, s_raw_writer, "raw");
    audio_pipeline_register(s_pipeline, s_i2s_writer, "i2s");

    // Link elements: raw → i2s
    const char* link_tags[2] = {"raw", "i2s"};
    audio_pipeline_link(s_pipeline, link_tags, 2);

    s_initialized = true;
    s_active = true;
    ESP_LOGI(TAG, "Talk mode pipeline initialized");
    return true;
}

void adf_talk_play_stream(net_client_stream_t* stream)
{
    if (!s_initialized || !stream || !stream->ok) {
        ESP_LOGW(TAG, "Cannot play: not initialized or invalid stream");
        return;
    }

    ESP_LOGI(TAG, "Starting playback");

    // Start pipeline with fade-in
    esp_codec_dev_set_out_mute(s_codec_dev, false);
    audio_pipeline_run(s_pipeline);

    // Read from network and write to raw stream
    uint8_t buf[APP_NET_RX_CHUNK];
    int bytes_read;

    while ((bytes_read = net_client_read(stream, buf, sizeof(buf))) > 0) {
        // Write to raw stream - this goes to the pipeline
        raw_stream_write(s_raw_writer, (char*)buf, bytes_read);
    }

    // Wait for pipeline to finish playing buffered data
    vTaskDelay(pdMS_TO_TICKS(100));

    // Fade-out and stop
    esp_codec_dev_set_out_mute(s_codec_dev, true);
    vTaskDelay(pdMS_TO_TICKS(10));

    audio_pipeline_stop(s_pipeline);
    audio_pipeline_wait_for_stop(s_pipeline);
    audio_pipeline_reset_ringbuffer(s_pipeline);
    audio_pipeline_reset_elements(s_pipeline);

    ESP_LOGI(TAG, "Playback finished");
}

void adf_talk_set_active(bool active)
{
    if (!s_initialized) {
        return;
    }

    if (active == s_active) {
        return;
    }

    s_active = active;

    if (active) {
        // Enable codec
        esp_codec_dev_set_out_mute(s_codec_dev, false);
        i2s_channel_enable(s_i2s_tx_handle);
        ESP_LOGI(TAG, "Talk mode activated");
    } else {
        // Disable codec
        esp_codec_dev_set_out_mute(s_codec_dev, true);
        i2s_channel_disable(s_i2s_tx_handle);
        ESP_LOGI(TAG, "Talk mode deactivated");
    }
}

void adf_talk_refresh_codec(void)
{
    if (!s_initialized || !s_codec_dev) {
        return;
    }

    // Re-open codec with current settings
    esp_codec_dev_sample_info_t sample_info = {
        .sample_rate = BOARD_AUDIO_SAMPLE_RATE,
        .channel = BOARD_AUDIO_CHANNELS,
        .bits_per_sample = BOARD_AUDIO_BITS,
    };
    esp_codec_dev_close(s_codec_dev);
    esp_codec_dev_open(s_codec_dev, &sample_info);
    esp_codec_dev_set_out_vol(s_codec_dev, 70);

    ESP_LOGI(TAG, "Codec refreshed");
}

void adf_talk_deinit(void)
{
    if (!s_initialized) {
        return;
    }

    ESP_LOGI(TAG, "Deinitializing talk mode");

    // Stop and cleanup pipeline
    audio_pipeline_stop(s_pipeline);
    audio_pipeline_wait_for_stop(s_pipeline);
    audio_pipeline_terminate(s_pipeline);

    audio_pipeline_unregister(s_pipeline, s_raw_writer);
    audio_pipeline_unregister(s_pipeline, s_i2s_writer);

    audio_element_deinit(s_raw_writer);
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

    s_pipeline = NULL;
    s_raw_writer = NULL;
    s_i2s_writer = NULL;
    s_initialized = false;
    s_active = false;

    ESP_LOGI(TAG, "Talk mode deinitialized");
}
