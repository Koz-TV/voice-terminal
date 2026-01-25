/**
 * Audio Board - Unified I2S and ES8311 codec management
 */

#include "audio_board.h"
#include "board_config.h"
#include "i2c_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/i2s_std.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

static const char* TAG = "audio_board";

// I2S handles
static i2s_chan_handle_t s_i2s_tx_handle = NULL;
static i2s_chan_handle_t s_i2s_rx_handle = NULL;

// Codec handle
static esp_codec_dev_handle_t s_codec_dev = NULL;

// State
static bool s_initialized = false;
static bool s_speaker_enabled = false;
static bool s_mic_enabled = false;
static bool s_muted = false;
static uint8_t s_volume = 70;

/**
 * Initialize I2S TX and RX channels (shared bus for ES8311)
 * TX and RX share BCK/WS pins, so they must be created together.
 */
static esp_err_t init_i2s(void)
{
    // Create both TX and RX channels together on the same port
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_I2S_TX_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 240;
    chan_cfg.auto_clear = true;

    // Create both channels in one call (they share BCK/WS)
    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, &s_i2s_rx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2S channels: %s", esp_err_to_name(ret));
        return ret;
    }

    // Configure TX channel
    i2s_std_config_t tx_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_TX_BCK,
            .ws = BOARD_I2S_TX_WS,
            .dout = BOARD_I2S_TX_DOUT,
            .din = BOARD_I2S_RX_DIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(s_i2s_tx_handle, &tx_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S TX: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_tx_handle = NULL;
        s_i2s_rx_handle = NULL;
        return ret;
    }
    ESP_LOGI(TAG, "I2S TX initialized");

    // Configure RX channel (shares the same GPIO config)
    i2s_std_config_t rx_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_TX_BCK,
            .ws = BOARD_I2S_TX_WS,
            .dout = BOARD_I2S_TX_DOUT,
            .din = BOARD_I2S_RX_DIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(s_i2s_rx_handle, &rx_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init I2S RX: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_tx_handle = NULL;
        s_i2s_rx_handle = NULL;
        return ret;
    }
    ESP_LOGI(TAG, "I2S RX initialized");

    return ESP_OK;
}

/**
 * Initialize ES8311 codec
 */
static esp_err_t init_codec(void)
{
    // I2C control interface - use the shared I2C bus handle
    // ESP-ADF expects 8-bit address (shifts right by 1 internally), so we shift left
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BOARD_ES8311_I2C_PORT,
        .addr = BOARD_ES8311_I2C_ADDR << 1,  // Convert 7-bit to 8-bit format
        .bus_handle = i2c_bus_get_handle(),
    };
    const audio_codec_ctrl_if_t* ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!ctrl_if) {
        ESP_LOGE(TAG, "Failed to create I2C control interface");
        return ESP_FAIL;
    }

    // I2S data interface
    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = BOARD_I2S_TX_PORT,
        .tx_handle = s_i2s_tx_handle,
        .rx_handle = s_i2s_rx_handle,
    };
    const audio_codec_data_if_t* data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!data_if) {
        ESP_LOGE(TAG, "Failed to create I2S data interface");
        return ESP_FAIL;
    }

    // GPIO interface
    const audio_codec_gpio_if_t* gpio_if = audio_codec_new_gpio();

    // ES8311 codec
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,  // DAC + ADC
        .pa_pin = -1,
        .use_mclk = false,
    };
    const audio_codec_if_t* codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) {
        ESP_LOGE(TAG, "Failed to create ES8311 codec");
        return ESP_FAIL;
    }

    // Codec device
    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec_dev = esp_codec_dev_new(&dev_cfg);
    if (!s_codec_dev) {
        ESP_LOGE(TAG, "Failed to create codec device");
        return ESP_FAIL;
    }

    // Configure default sample format
    esp_codec_dev_sample_info_t sample_info = {
        .sample_rate = BOARD_AUDIO_SAMPLE_RATE,
        .channel = BOARD_AUDIO_CHANNELS,
        .bits_per_sample = BOARD_AUDIO_BITS,
    };
    esp_codec_dev_open(s_codec_dev, &sample_info);
    esp_codec_dev_set_out_vol(s_codec_dev, s_volume);
    esp_codec_dev_set_in_gain(s_codec_dev, 30.0);  // Mic gain

    ESP_LOGI(TAG, "ES8311 codec initialized");
    return ESP_OK;
}

esp_err_t audio_board_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing audio board");

    // Initialize I2S TX + RX (shared bus)
    esp_err_t ret = init_i2s();
    if (ret != ESP_OK) {
        return ret;
    }

    // Initialize codec
    ret = init_codec();
    if (ret != ESP_OK) {
        i2s_del_channel(s_i2s_tx_handle);
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_tx_handle = NULL;
        s_i2s_rx_handle = NULL;
        return ret;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "Audio board initialized");
    return ESP_OK;
}

void audio_board_deinit(void)
{
    if (!s_initialized) {
        return;
    }

    ESP_LOGI(TAG, "Deinitializing audio board");

    // Disable channels
    if (s_speaker_enabled) {
        i2s_channel_disable(s_i2s_tx_handle);
        s_speaker_enabled = false;
    }
    if (s_mic_enabled) {
        i2s_channel_disable(s_i2s_rx_handle);
        s_mic_enabled = false;
    }

    // Close codec
    if (s_codec_dev) {
        esp_codec_dev_close(s_codec_dev);
        esp_codec_dev_delete(s_codec_dev);
        s_codec_dev = NULL;
    }

    // Delete I2S channels
    if (s_i2s_tx_handle) {
        i2s_del_channel(s_i2s_tx_handle);
        s_i2s_tx_handle = NULL;
    }
    if (s_i2s_rx_handle) {
        i2s_del_channel(s_i2s_rx_handle);
        s_i2s_rx_handle = NULL;
    }

    s_initialized = false;
    ESP_LOGI(TAG, "Audio board deinitialized");
}

bool audio_board_is_initialized(void)
{
    return s_initialized;
}

void audio_board_set_volume(uint8_t volume)
{
    if (volume > 100) volume = 100;
    s_volume = volume;
    if (s_codec_dev) {
        esp_codec_dev_set_out_vol(s_codec_dev, volume);
    }
}

uint8_t audio_board_get_volume(void)
{
    return s_volume;
}

void audio_board_set_mute(bool mute)
{
    s_muted = mute;
    if (s_codec_dev) {
        esp_codec_dev_set_out_mute(s_codec_dev, mute);
    }
}

void audio_board_enable_speaker(bool enable)
{
    if (!s_initialized || !s_i2s_tx_handle) return;

    if (enable && !s_speaker_enabled) {
        i2s_channel_enable(s_i2s_tx_handle);
        s_speaker_enabled = true;
        ESP_LOGD(TAG, "Speaker enabled");
    } else if (!enable && s_speaker_enabled) {
        i2s_channel_disable(s_i2s_tx_handle);
        s_speaker_enabled = false;
        ESP_LOGD(TAG, "Speaker disabled");
    }
}

void audio_board_enable_mic(bool enable)
{
    if (!s_initialized || !s_i2s_rx_handle) return;

    if (enable && !s_mic_enabled) {
        i2s_channel_enable(s_i2s_rx_handle);
        s_mic_enabled = true;
        ESP_LOGD(TAG, "Microphone enabled");
    } else if (!enable && s_mic_enabled) {
        i2s_channel_disable(s_i2s_rx_handle);
        s_mic_enabled = false;
        ESP_LOGD(TAG, "Microphone disabled");
    }
}

esp_err_t audio_board_set_speaker_rate(uint32_t sample_rate, uint8_t bits, uint8_t channels)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;

    ESP_LOGI(TAG, "Setting speaker rate: %lu Hz, %d bits, %d ch", sample_rate, bits, channels);

    // Always disable channel before reconfiguring
    i2s_channel_disable(s_i2s_tx_handle);
    s_speaker_enabled = false;

    // Reconfigure I2S TX
    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    esp_err_t ret = i2s_channel_reconfig_std_clock(s_i2s_tx_handle, &clk_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to reconfig clock: %s", esp_err_to_name(ret));
    }

    i2s_std_slot_config_t slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        bits == 16 ? I2S_DATA_BIT_WIDTH_16BIT : I2S_DATA_BIT_WIDTH_32BIT,
        channels == 1 ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_STEREO
    );
    ret = i2s_channel_reconfig_std_slot(s_i2s_tx_handle, &slot_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to reconfig slot: %s", esp_err_to_name(ret));
    }

    // Re-enable channel
    i2s_channel_enable(s_i2s_tx_handle);
    s_speaker_enabled = true;

    // Update codec (after I2S is configured)
    if (s_codec_dev) {
        esp_codec_dev_sample_info_t info = {
            .sample_rate = sample_rate,
            .channel = channels,
            .bits_per_sample = bits,
        };
        esp_codec_dev_close(s_codec_dev);
        esp_codec_dev_open(s_codec_dev, &info);
        esp_codec_dev_set_out_vol(s_codec_dev, s_volume);
        if (s_muted) {
            esp_codec_dev_set_out_mute(s_codec_dev, true);
        }
    }

    return ESP_OK;
}

esp_err_t audio_board_set_mic_rate(uint32_t sample_rate, uint8_t bits, uint8_t channels)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;

    bool was_enabled = s_mic_enabled;
    if (was_enabled) {
        i2s_channel_disable(s_i2s_rx_handle);
    }

    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    i2s_channel_reconfig_std_clock(s_i2s_rx_handle, &clk_cfg);

    i2s_std_slot_config_t slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        bits == 16 ? I2S_DATA_BIT_WIDTH_16BIT : I2S_DATA_BIT_WIDTH_32BIT,
        channels == 1 ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_STEREO
    );
    i2s_channel_reconfig_std_slot(s_i2s_rx_handle, &slot_cfg);

    if (was_enabled) {
        i2s_channel_enable(s_i2s_rx_handle);
    }

    return ESP_OK;
}

int audio_board_write(const void* data, size_t size, uint32_t timeout_ms)
{
    if (!s_initialized || !s_i2s_tx_handle || !s_speaker_enabled) {
        return -1;
    }

    size_t bytes_written = 0;
    esp_err_t ret = i2s_channel_write(s_i2s_tx_handle, data, size, &bytes_written,
                                       timeout_ms / portTICK_PERIOD_MS);
    if (ret != ESP_OK) {
        return -1;
    }
    return (int)bytes_written;
}

int audio_board_read(void* data, size_t size, uint32_t timeout_ms)
{
    if (!s_initialized || !s_i2s_rx_handle || !s_mic_enabled) {
        return -1;
    }

    size_t bytes_read = 0;
    esp_err_t ret = i2s_channel_read(s_i2s_rx_handle, data, size, &bytes_read,
                                      timeout_ms / portTICK_PERIOD_MS);
    if (ret != ESP_OK) {
        return -1;
    }
    return (int)bytes_read;
}

i2s_chan_handle_t audio_board_get_i2s_tx_handle(void)
{
    return s_i2s_tx_handle;
}

i2s_chan_handle_t audio_board_get_i2s_rx_handle(void)
{
    return s_i2s_rx_handle;
}

esp_codec_dev_handle_t audio_board_get_codec_handle(void)
{
    return s_codec_dev;
}
