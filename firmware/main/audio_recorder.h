#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
    bool overflow;
    uint32_t duration_ms;
} audio_recording_t;

bool audio_recorder_init(void);
bool audio_recorder_start(audio_recording_t* rec);
bool audio_recorder_stop(audio_recording_t* rec);
void audio_recorder_free(audio_recording_t* rec);
bool audio_recorder_is_recording(void);
void audio_recorder_release_i2s(void);
