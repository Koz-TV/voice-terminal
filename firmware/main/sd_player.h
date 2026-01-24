#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define SD_PLAY_FILENAME_MAX 64

typedef enum {
    SD_PLAY_STATE_IDLE = 0,
    SD_PLAY_STATE_PLAYING,
    SD_PLAY_STATE_PAUSED,
    SD_PLAY_STATE_STOPPING,
    SD_PLAY_STATE_ERROR,
} sd_play_state_t;

typedef enum {
    SD_PLAY_FORMAT_UNKNOWN = 0,
    SD_PLAY_FORMAT_WAV,
    SD_PLAY_FORMAT_MP3,
} sd_play_format_t;

typedef struct {
    sd_play_state_t state;
    sd_play_format_t format;
    uint32_t position_ms;
    uint32_t duration_ms;
    uint32_t bytes_played;
    uint32_t bytes_total;
    char filename[SD_PLAY_FILENAME_MAX];
    char error_msg[32];
} sd_play_status_t;

/**
 * Initialize SD player subsystem.
 * @return true if initialization succeeded
 */
bool sd_player_init(void);

/**
 * Play audio file (auto-detects format by extension).
 * @param filepath Full path to audio file
 * @return true if playback started
 */
bool sd_player_play(const char* filepath);

/**
 * Play WAV file.
 * @param filepath Full path to WAV file
 * @return true if playback started
 */
bool sd_player_play_wav(const char* filepath);

/**
 * Play MP3 file.
 * @param filepath Full path to MP3 file
 * @return true if playback started
 */
bool sd_player_play_mp3(const char* filepath);

/**
 * Pause current playback.
 * @return true if paused
 */
bool sd_player_pause(void);

/**
 * Resume paused playback.
 * @return true if resumed
 */
bool sd_player_resume(void);

/**
 * Stop current playback.
 * @return true if stopped
 */
bool sd_player_stop(void);

/**
 * Get current playback status.
 * @param status Output structure to populate
 */
void sd_player_get_status(sd_play_status_t* status);

/**
 * Check if playing.
 */
bool sd_player_is_playing(void);

/**
 * Check if paused.
 */
bool sd_player_is_paused(void);

/**
 * Get playback progress (0-100).
 */
uint8_t sd_player_get_progress(void);

/**
 * Get current volume (0-100).
 */
uint8_t sd_player_get_volume(void);

/**
 * Set volume (0-100).
 */
void sd_player_set_volume(uint8_t vol);

/**
 * Increase volume by step.
 */
void sd_player_volume_up(void);

/**
 * Decrease volume by step.
 */
void sd_player_volume_down(void);
