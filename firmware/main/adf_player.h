#pragma once

/**
 * ADF Player - SD Card audio playback pipeline
 *
 * Uses ESP-ADF audio pipeline for MP3/WAV playback.
 * Provides proper fade in/out and volume control.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define ADF_PLAY_FILENAME_MAX 64

typedef enum {
    ADF_PLAY_STATE_IDLE = 0,
    ADF_PLAY_STATE_PLAYING,
    ADF_PLAY_STATE_PAUSED,
    ADF_PLAY_STATE_STOPPING,
    ADF_PLAY_STATE_ERROR,
} adf_play_state_t;

typedef enum {
    ADF_PLAY_FORMAT_UNKNOWN = 0,
    ADF_PLAY_FORMAT_WAV,
    ADF_PLAY_FORMAT_MP3,
} adf_play_format_t;

typedef struct {
    adf_play_state_t state;
    adf_play_format_t format;
    uint32_t position_ms;
    uint32_t duration_ms;
    uint32_t bytes_played;
    uint32_t bytes_total;
    char filename[ADF_PLAY_FILENAME_MAX];
    char error_msg[32];
} adf_play_status_t;

/**
 * Initialize SD player subsystem.
 * @return true if initialization succeeded
 */
bool adf_player_init(void);

/**
 * Play audio file (auto-detects format by extension).
 * @param filepath Full path to audio file
 * @return true if playback started
 */
bool adf_player_play(const char* filepath);

/**
 * Play WAV file.
 * @param filepath Full path to WAV file
 * @return true if playback started
 */
bool adf_player_play_wav(const char* filepath);

/**
 * Play MP3 file.
 * @param filepath Full path to MP3 file
 * @return true if playback started
 */
bool adf_player_play_mp3(const char* filepath);

/**
 * Pause current playback.
 * @return true if paused
 */
bool adf_player_pause(void);

/**
 * Resume paused playback.
 * @return true if resumed
 */
bool adf_player_resume(void);

/**
 * Stop current playback.
 * @return true if stopped
 */
bool adf_player_stop(void);

/**
 * Get current playback status.
 * @param status Output structure to populate
 */
void adf_player_get_status(adf_play_status_t* status);

/**
 * Check if playing.
 */
bool adf_player_is_playing(void);

/**
 * Check if paused.
 */
bool adf_player_is_paused(void);

/**
 * Get playback progress (0-100).
 */
uint8_t adf_player_get_progress(void);

/**
 * Get current volume (0-100).
 */
uint8_t adf_player_get_volume(void);

/**
 * Set volume (0-100).
 */
void adf_player_set_volume(uint8_t vol);

/**
 * Increase volume by step.
 */
void adf_player_volume_up(void);

/**
 * Decrease volume by step.
 */
void adf_player_volume_down(void);

/**
 * Deinitialize player.
 */
void adf_player_deinit(void);
