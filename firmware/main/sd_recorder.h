#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define SD_REC_FILENAME_MAX 64
#define SD_REC_RECORDINGS_DIR "/sdcard/REC"

typedef enum {
    SD_REC_STATE_IDLE = 0,
    SD_REC_STATE_RECORDING,
    SD_REC_STATE_STOPPING,
    SD_REC_STATE_ERROR,
} sd_rec_state_t;

typedef struct {
    sd_rec_state_t state;
    uint32_t duration_ms;
    uint32_t bytes_written;
    char filename[SD_REC_FILENAME_MAX];
    char error_msg[32];
} sd_rec_status_t;

/**
 * Initialize SD recorder subsystem.
 * Creates recordings directory if needed.
 * @return true if initialization succeeded
 */
bool sd_recorder_init(void);

/**
 * Start recording to a new WAV file.
 * Generates filename with current timestamp.
 * @return true if recording started
 */
bool sd_recorder_start(void);

/**
 * Stop current recording.
 * Finalizes WAV header with correct data size.
 * @return true if recording was stopped successfully
 */
bool sd_recorder_stop(void);

/**
 * Get current recording status.
 * @param status Output structure to populate
 */
void sd_recorder_get_status(sd_rec_status_t* status);

/**
 * Check if recording is active.
 */
bool sd_recorder_is_recording(void);

/**
 * Get recording duration in milliseconds.
 */
uint32_t sd_recorder_get_duration_ms(void);

/**
 * Get last recorded filename (after stop).
 * @param out      Output buffer
 * @param out_len  Buffer size
 * @return true if filename was copied
 */
bool sd_recorder_get_last_filename(char* out, size_t out_len);
