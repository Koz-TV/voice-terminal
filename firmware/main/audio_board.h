/**
 * Audio Board - Unified I2S and ES8311 codec management
 *
 * This module provides centralized audio hardware control:
 * - I2S TX (speaker output)
 * - I2S RX (microphone input)
 * - ES8311 codec configuration
 *
 * All audio modules (talk, player, recorder) should use this
 * instead of initializing I2S/codec themselves.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize audio board (I2S + ES8311 codec)
 * Call once at startup before any audio operations
 */
esp_err_t audio_board_init(void);

/**
 * Deinitialize audio board
 * Releases all audio resources
 */
void audio_board_deinit(void);

/**
 * Check if audio board is initialized
 */
bool audio_board_is_initialized(void);

/**
 * Set output volume (0-100)
 */
void audio_board_set_volume(uint8_t volume);

/**
 * Get current volume
 */
uint8_t audio_board_get_volume(void);

/**
 * Mute/unmute speaker output
 */
void audio_board_set_mute(bool mute);

/**
 * Enable/disable speaker output (I2S TX)
 */
void audio_board_enable_speaker(bool enable);

/**
 * Enable/disable microphone input (I2S RX)
 */
void audio_board_enable_mic(bool enable);

/**
 * Configure speaker sample rate
 * Call before starting playback if rate differs from default
 */
esp_err_t audio_board_set_speaker_rate(uint32_t sample_rate, uint8_t bits, uint8_t channels);

/**
 * Configure microphone sample rate
 */
esp_err_t audio_board_set_mic_rate(uint32_t sample_rate, uint8_t bits, uint8_t channels);

/**
 * Write audio data to speaker (blocking)
 * Returns number of bytes written
 */
int audio_board_write(const void* data, size_t size, uint32_t timeout_ms);

/**
 * Read audio data from microphone (blocking)
 * Returns number of bytes read
 */
int audio_board_read(void* data, size_t size, uint32_t timeout_ms);

/**
 * Get I2S TX handle for use with ESP-ADF i2s_stream
 * Returns NULL if not initialized
 */
i2s_chan_handle_t audio_board_get_i2s_tx_handle(void);

/**
 * Get I2S RX handle for use with ESP-ADF i2s_stream
 * Returns NULL if not initialized
 */
i2s_chan_handle_t audio_board_get_i2s_rx_handle(void);

/**
 * Get codec device handle for direct control
 * Returns NULL if not initialized
 */
esp_codec_dev_handle_t audio_board_get_codec_handle(void);

#ifdef __cplusplus
}
#endif
