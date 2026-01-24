#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// Canonical 44-byte WAV header for PCM audio
typedef struct __attribute__((packed)) {
    char riff[4];             // "RIFF"
    uint32_t file_size;       // Total file size - 8
    char wave[4];             // "WAVE"
    char fmt[4];              // "fmt "
    uint32_t fmt_size;        // 16 for PCM
    uint16_t audio_format;    // 1 = PCM
    uint16_t num_channels;    // 1 = mono, 2 = stereo
    uint32_t sample_rate;     // e.g., 16000
    uint32_t byte_rate;       // sample_rate * num_channels * bits_per_sample / 8
    uint16_t block_align;     // num_channels * bits_per_sample / 8
    uint16_t bits_per_sample; // e.g., 16
    char data[4];             // "data"
    uint32_t data_size;       // Size of audio data in bytes
} wav_header_t;

// Parsed WAV file info
typedef struct {
    uint32_t sample_rate;
    uint16_t num_channels;
    uint16_t bits_per_sample;
    uint32_t data_size;       // Size of audio data
    uint32_t data_offset;     // File offset where audio data starts
    uint32_t duration_ms;     // Calculated duration
    uint32_t byte_rate;       // Bytes per second
} wav_info_t;

/**
 * Create WAV header structure in memory.
 * @param hdr         Output header structure
 * @param sample_rate Sample rate in Hz (e.g., 16000)
 * @param channels    Number of channels (1 = mono, 2 = stereo)
 * @param bits        Bits per sample (8, 16, 24, 32)
 * @param data_size   Size of audio data in bytes (0 if unknown, update later)
 */
void wav_create_header(wav_header_t* hdr, uint32_t sample_rate, uint16_t channels,
                       uint16_t bits, uint32_t data_size);

/**
 * Write WAV header to file at current position.
 * Call at start of recording, then call wav_finalize_header() when done.
 * @param f           Open file handle (write mode)
 * @param sample_rate Sample rate in Hz
 * @param channels    Number of channels
 * @param bits        Bits per sample
 * @return true on success
 */
bool wav_write_header(FILE* f, uint32_t sample_rate, uint16_t channels, uint16_t bits);

/**
 * Update WAV header with final data size.
 * Seeks to beginning, rewrites header with correct sizes.
 * @param f          Open file handle (read+write mode)
 * @param data_bytes Total bytes of audio data written
 * @return true on success
 */
bool wav_finalize_header(FILE* f, uint32_t data_bytes);

/**
 * Parse WAV header from file.
 * Validates format and extracts audio parameters.
 * @param f    Open file handle (read mode)
 * @param info Output structure with parsed info
 * @return true if valid WAV file, false on error
 */
bool wav_parse_header(FILE* f, wav_info_t* info);

/**
 * Get WAV header size (always 44 bytes for canonical format).
 */
static inline size_t wav_header_size(void) {
    return sizeof(wav_header_t);
}
