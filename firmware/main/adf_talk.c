/**
 * ADF Talk Mode - HTTP PCM streaming to speaker
 *
 * Simple module that streams PCM data from network to speaker
 * using audio_board for hardware control.
 */

#include "adf_talk.h"
#include "audio_board.h"
#include "board_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char* TAG = "adf_talk";

static bool s_initialized = false;
static bool s_active = false;

bool adf_talk_init(void)
{
    if (s_initialized) {
        return true;
    }

    ESP_LOGI(TAG, "Initializing talk mode");

    // Ensure audio board is initialized
    if (!audio_board_is_initialized()) {
        ESP_LOGE(TAG, "Audio board not initialized");
        return false;
    }

    // Configure for talk mode sample rate
    audio_board_set_speaker_rate(BOARD_AUDIO_SAMPLE_RATE, BOARD_AUDIO_BITS, BOARD_AUDIO_CHANNELS);

    s_initialized = true;
    s_active = true;
    ESP_LOGI(TAG, "Talk mode initialized");
    return true;
}

void adf_talk_play_stream(net_client_stream_t* stream)
{
    if (!s_initialized || !stream || !stream->ok) {
        ESP_LOGW(TAG, "Cannot play: not initialized or invalid stream");
        return;
    }

    ESP_LOGI(TAG, "Starting playback");

    // Enable speaker and unmute
    audio_board_enable_speaker(true);
    audio_board_set_mute(false);

    // Read from network and write to speaker
    uint8_t buf[512];
    int bytes_read;

    while ((bytes_read = net_client_read(stream, buf, sizeof(buf))) > 0) {
        audio_board_write(buf, bytes_read, 1000);
    }

    // Small delay to let buffer drain
    vTaskDelay(pdMS_TO_TICKS(50));

    // Mute before stopping
    audio_board_set_mute(true);
    vTaskDelay(pdMS_TO_TICKS(10));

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
        audio_board_set_mute(false);
        audio_board_enable_speaker(true);
        ESP_LOGI(TAG, "Talk mode activated");
    } else {
        audio_board_set_mute(true);
        audio_board_enable_speaker(false);
        ESP_LOGI(TAG, "Talk mode deactivated");
    }
}

void adf_talk_refresh_codec(void)
{
    if (!s_initialized) {
        return;
    }

    // Re-configure for talk mode
    audio_board_set_speaker_rate(BOARD_AUDIO_SAMPLE_RATE, BOARD_AUDIO_BITS, BOARD_AUDIO_CHANNELS);
    ESP_LOGI(TAG, "Codec refreshed");
}

void adf_talk_deinit(void)
{
    if (!s_initialized) {
        return;
    }

    ESP_LOGI(TAG, "Deinitializing talk mode");

    audio_board_set_mute(true);
    audio_board_enable_speaker(false);

    s_initialized = false;
    s_active = false;

    ESP_LOGI(TAG, "Talk mode deinitialized");
}
