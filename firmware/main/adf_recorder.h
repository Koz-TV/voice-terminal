#pragma once

/**
 * ADF Recorder - SD Card audio recording pipeline
 *
 * Uses ESP-ADF audio pipeline for microphone recording to WAV files.
 * Pipeline: i2s_stream → wav_encoder → fatfs_stream
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define ADF_REC_FILENAME_MAX 64
#define ADF_REC_RECORDINGS_DIR "/sdcard/REC"

typedef enum {
    ADF_REC_STATE_IDLE = 0,
    ADF_REC_STATE_RECORDING,
    ADF_REC_STATE_STOPPING,
    ADF_REC_STATE_ERROR,
} adf_rec_state_t;

typedef struct {
    adf_rec_state_t state;
    uint32_t duration_ms;
    uint32_t bytes_written;
    char filename[ADF_REC_FILENAME_MAX];
    char error_msg[32];
} adf_rec_status_t;

/**
 * Initialize SD recorder subsystem.
 * Creates recordings directory if needed.
 * @return true if initialization succeeded
 */
bool adf_recorder_init(void);

/**
 * Start recording to a new WAV file.
 * Generates filename with current timestamp.
 * @return true if recording started
 */
bool adf_recorder_start(void);

/**
 * Stop current recording.
 * Finalizes WAV header with correct data size.
 * @return true if recording was stopped successfully
 */
bool adf_recorder_stop(void);

/**
 * Get current recording status.
 * @param status Output structure to populate
 */
void adf_recorder_get_status(adf_rec_status_t* status);

/**
 * Check if recording is active.
 */
bool adf_recorder_is_recording(void);

/**
 * Get recording duration in milliseconds.
 */
uint32_t adf_recorder_get_duration_ms(void);

/**
 * Get last recorded filename (after stop).
 * @param out      Output buffer
 * @param out_len  Buffer size
 * @return true if filename was copied
 */
bool adf_recorder_get_last_filename(char* out, size_t out_len);

/**
 * Deinitialize recorder.
 */
void adf_recorder_deinit(void);
