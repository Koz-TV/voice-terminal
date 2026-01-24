#include "mp3_decoder.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include <string.h>

// Helix MP3 decoder headers
#include "mp3dec.h"

static const char* TAG = "mp3_dec";

bool mp3_decoder_init(mp3_decoder_t* dec) {
    if (!dec) return false;

    memset(dec, 0, sizeof(*dec));

    // Initialize Helix decoder
    dec->decoder = MP3InitDecoder();
    if (!dec->decoder) {
        ESP_LOGE(TAG, "Failed to initialize MP3 decoder");
        return false;
    }

    // Allocate output buffer (use internal memory for DMA compatibility)
    dec->output_buf = heap_caps_malloc(MP3_MAX_OUTPUT_BYTES, MALLOC_CAP_INTERNAL);
    if (!dec->output_buf) {
        ESP_LOGE(TAG, "Failed to allocate output buffer");
        MP3FreeDecoder(dec->decoder);
        dec->decoder = NULL;
        return false;
    }

    ESP_LOGI(TAG, "MP3 decoder initialized");
    return true;
}

void mp3_decoder_deinit(mp3_decoder_t* dec) {
    if (!dec) return;

    if (dec->decoder) {
        MP3FreeDecoder(dec->decoder);
        dec->decoder = NULL;
    }

    if (dec->output_buf) {
        heap_caps_free(dec->output_buf);
        dec->output_buf = NULL;
    }

    dec->sample_rate = 0;
    dec->channels = 0;
    dec->bitrate = 0;
    dec->output_samples = 0;
}

size_t mp3_decoder_skip_id3(const uint8_t* buf, size_t len) {
    if (!buf || len < 10) return 0;

    // Check for ID3v2 tag
    if (buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3') {
        // ID3v2 header: "ID3" + version (2 bytes) + flags (1 byte) + size (4 bytes syncsafe)
        // Size is 4 bytes, each byte uses only 7 bits (syncsafe integer)
        uint32_t size = ((uint32_t)(buf[6] & 0x7F) << 21) |
                        ((uint32_t)(buf[7] & 0x7F) << 14) |
                        ((uint32_t)(buf[8] & 0x7F) << 7) |
                        ((uint32_t)(buf[9] & 0x7F));
        size_t total = 10 + size;  // Header (10 bytes) + tag data
        ESP_LOGI(TAG, "ID3v2 tag found, size: %u bytes", (unsigned)total);
        return total < len ? total : len;
    }

    return 0;
}

int mp3_decoder_find_sync(const uint8_t* buf, size_t len) {
    if (!buf || len < 2) return -1;
    return MP3FindSyncWord((unsigned char*)buf, (int)len);
}

int mp3_decoder_decode(mp3_decoder_t* dec, const uint8_t** in_buf, size_t* in_len,
                       int16_t* out_buf, size_t out_size) {
    if (!dec || !dec->decoder || !in_buf || !*in_buf || !in_len || *in_len == 0) {
        return -1;
    }

    // Find sync word
    int offset = MP3FindSyncWord((unsigned char*)*in_buf, (int)*in_len);
    if (offset < 0) {
        // No sync word found, need more data
        return 0;
    }

    // Advance past any garbage before sync
    *in_buf += offset;
    *in_len -= offset;

    // Decode frame
    int bytes_left = (int)*in_len;
    unsigned char* read_ptr = (unsigned char*)*in_buf;

    // Use provided output buffer or internal one
    int16_t* pcm_out = out_buf ? out_buf : dec->output_buf;

    int err = MP3Decode(dec->decoder, &read_ptr, &bytes_left, pcm_out, 0);

    if (err == ERR_MP3_NONE) {
        // Success - update pointers
        size_t consumed = *in_len - bytes_left;
        *in_buf += consumed;
        *in_len = bytes_left;

        // Get frame info
        MP3FrameInfo info;
        MP3GetLastFrameInfo(dec->decoder, &info);

        dec->sample_rate = info.samprate;
        dec->channels = info.nChans;
        dec->bitrate = info.bitrate / 1000;
        dec->output_samples = info.outputSamps;

        return info.outputSamps / info.nChans;  // Samples per channel

    } else if (err == ERR_MP3_INDATA_UNDERFLOW) {
        // Need more data
        return 0;

    } else if (err == ERR_MP3_MAINDATA_UNDERFLOW) {
        // Decoder needs to see more frames to build up bit reservoir
        // Skip this frame and try next
        size_t consumed = *in_len - bytes_left;
        if (consumed > 0) {
            *in_buf += consumed;
            *in_len = bytes_left;
        } else {
            // Skip at least 1 byte to avoid infinite loop
            (*in_buf)++;
            (*in_len)--;
        }
        return 0;

    } else {
        // Error - try to recover by skipping byte and finding next sync
        ESP_LOGW(TAG, "MP3 decode error: %d", err);
        (*in_buf)++;
        (*in_len)--;
        return 0;
    }
}

bool mp3_decoder_parse_vbr(const uint8_t* buf, size_t len, mp3_vbr_info_t* info) {
    if (!buf || !info || len < 200) return false;

    memset(info, 0, sizeof(*info));

    // Find sync word first
    int sync = MP3FindSyncWord((unsigned char*)buf, (int)len);
    if (sync < 0) return false;

    buf += sync;
    len -= sync;
    if (len < 180) return false;

    // Search for Xing/Info tag within the first frame (more robust than fixed offset)
    // Different encoders place it at slightly different positions
    // Typically between offset 21 and 36 from frame start
    const uint8_t* xing = NULL;
    for (size_t offset = 4; offset < 100 && offset + 12 < len; offset++) {
        if ((memcmp(buf + offset, "Xing", 4) == 0) ||
            (memcmp(buf + offset, "Info", 4) == 0)) {
            xing = buf + offset;
            ESP_LOGI(TAG, "Found VBR header at offset %zu: %.4s", offset, xing);
            break;
        }
    }

    if (!xing) {
        return false;
    }
    info->valid = true;

    // Parse flags (4 bytes after tag)
    uint32_t flags = ((uint32_t)xing[4] << 24) | ((uint32_t)xing[5] << 16) |
                     ((uint32_t)xing[6] << 8) | xing[7];

    const uint8_t* ptr = xing + 8;

    // Frames field (if flag bit 0 set)
    if (flags & 0x01) {
        info->frames = ((uint32_t)ptr[0] << 24) | ((uint32_t)ptr[1] << 16) |
                       ((uint32_t)ptr[2] << 8) | ptr[3];
        ptr += 4;
        ESP_LOGI(TAG, "VBR frames: %lu", (unsigned long)info->frames);
    }

    // Bytes field (if flag bit 1 set)
    if (flags & 0x02) {
        info->bytes = ((uint32_t)ptr[0] << 24) | ((uint32_t)ptr[1] << 16) |
                      ((uint32_t)ptr[2] << 8) | ptr[3];
        ptr += 4;
        ESP_LOGI(TAG, "VBR bytes: %lu", (unsigned long)info->bytes);
    }

    // TOC (if flag bit 2 set) - skip 100 bytes
    if (flags & 0x04) {
        ptr += 100;
    }

    // Quality (if flag bit 3 set)
    if (flags & 0x08) {
        info->quality = ((uint32_t)ptr[0] << 24) | ((uint32_t)ptr[1] << 16) |
                        ((uint32_t)ptr[2] << 8) | ptr[3];
    }

    return info->frames > 0;
}
