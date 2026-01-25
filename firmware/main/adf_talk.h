#pragma once

/**
 * ADF Talk Mode - HTTP PCM to Speaker pipeline
 *
 * Uses ESP-ADF audio pipeline for streaming audio playback.
 * Provides proper fade in/out to eliminate clicks.
 */

#include <stdbool.h>
#include "net_client.h"

/**
 * Initialize the talk mode pipeline.
 * Creates audio pipeline with raw_stream → i2s_stream.
 * @return true if initialization succeeded
 */
bool adf_talk_init(void);

/**
 * Play PCM audio from a network stream.
 * Reads from the stream and outputs to speaker.
 * @param stream Network stream with PCM audio data
 */
void adf_talk_play_stream(net_client_stream_t* stream);

/**
 * Set talk mode active state.
 * Controls codec power state.
 * @param active true to enable, false to disable
 */
void adf_talk_set_active(bool active);

/**
 * Refresh codec settings.
 * Re-applies ES8311 configuration.
 */
void adf_talk_refresh_codec(void);

/**
 * Deinitialize talk mode pipeline.
 * Releases all resources.
 */
void adf_talk_deinit(void);
