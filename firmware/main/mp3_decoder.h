#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// Maximum samples per MP3 frame (1152 for Layer III)
#define MP3_MAX_SAMPLES_PER_FRAME 1152
// Maximum output buffer size (stereo, 16-bit)
#define MP3_MAX_OUTPUT_BYTES (MP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t))

typedef struct {
    void* decoder;           // HMP3Decoder handle
    uint32_t sample_rate;    // Detected sample rate
    uint16_t channels;       // Detected channels
    uint16_t bitrate;        // Detected bitrate in kbps
    int16_t* output_buf;     // Decoded PCM output buffer
    size_t output_samples;   // Number of samples in output buffer
} mp3_decoder_t;

/**
 * Initialize MP3 decoder.
 * @param dec Decoder context to initialize
 * @return true if initialization succeeded
 */
bool mp3_decoder_init(mp3_decoder_t* dec);

/**
 * Deinitialize MP3 decoder and free resources.
 * @param dec Decoder context
 */
void mp3_decoder_deinit(mp3_decoder_t* dec);

/**
 * Decode MP3 data to PCM.
 * @param dec        Decoder context
 * @param in_buf     Input buffer pointer (will be advanced)
 * @param in_len     Input buffer length pointer (will be decreased)
 * @param out_buf    Output PCM buffer (16-bit samples)
 * @param out_size   Output buffer size in bytes
 * @return Number of samples decoded (per channel), 0 if need more data, -1 on error
 */
int mp3_decoder_decode(mp3_decoder_t* dec, const uint8_t** in_buf, size_t* in_len,
                       int16_t* out_buf, size_t out_size);

/**
 * Find MP3 sync word in buffer.
 * @param buf    Buffer to search
 * @param len    Buffer length
 * @return Offset to sync word, or -1 if not found
 */
int mp3_decoder_find_sync(const uint8_t* buf, size_t len);

/**
 * Skip ID3 tag at the beginning of MP3 data.
 * @param buf    Buffer containing MP3 data
 * @param len    Buffer length
 * @return Number of bytes to skip (0 if no ID3 tag)
 */
size_t mp3_decoder_skip_id3(const uint8_t* buf, size_t len);

/**
 * Get sample rate after decoding at least one frame.
 */
static inline uint32_t mp3_decoder_get_sample_rate(mp3_decoder_t* dec) {
    return dec ? dec->sample_rate : 0;
}

/**
 * Get number of channels after decoding at least one frame.
 */
static inline uint16_t mp3_decoder_get_channels(mp3_decoder_t* dec) {
    return dec ? dec->channels : 0;
}

/**
 * VBR header info (Xing/Info/VBRI)
 */
typedef struct {
    bool valid;
    uint32_t frames;      // Total frames in file
    uint32_t bytes;       // Total audio bytes in file
    uint32_t quality;     // VBR quality (0-100)
} mp3_vbr_info_t;

/**
 * Parse VBR header (Xing/Info) from first frame.
 * Call after decoding first frame to get accurate duration for VBR files.
 * @param buf    Buffer starting at first audio frame (after ID3)
 * @param len    Buffer length
 * @param info   Output VBR info
 * @return true if VBR header found
 */
bool mp3_decoder_parse_vbr(const uint8_t* buf, size_t len, mp3_vbr_info_t* info);
