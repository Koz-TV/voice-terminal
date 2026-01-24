#include "wav_file.h"
#include <string.h>

void wav_create_header(wav_header_t* hdr, uint32_t sample_rate, uint16_t channels,
                       uint16_t bits, uint32_t data_size) {
    if (!hdr) return;

    memcpy(hdr->riff, "RIFF", 4);
    hdr->file_size = data_size + sizeof(wav_header_t) - 8;
    memcpy(hdr->wave, "WAVE", 4);
    memcpy(hdr->fmt, "fmt ", 4);
    hdr->fmt_size = 16;  // PCM format
    hdr->audio_format = 1;  // PCM
    hdr->num_channels = channels;
    hdr->sample_rate = sample_rate;
    hdr->bits_per_sample = bits;
    hdr->block_align = channels * bits / 8;
    hdr->byte_rate = sample_rate * hdr->block_align;
    memcpy(hdr->data, "data", 4);
    hdr->data_size = data_size;
}

bool wav_write_header(FILE* f, uint32_t sample_rate, uint16_t channels, uint16_t bits) {
    if (!f) return false;

    wav_header_t hdr;
    wav_create_header(&hdr, sample_rate, channels, bits, 0);

    size_t written = fwrite(&hdr, 1, sizeof(hdr), f);
    return written == sizeof(hdr);
}

bool wav_finalize_header(FILE* f, uint32_t data_bytes) {
    if (!f) return false;

    // Seek to beginning
    if (fseek(f, 0, SEEK_SET) != 0) {
        return false;
    }

    // Read existing header to preserve format info
    wav_header_t hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        return false;
    }

    // Update sizes
    hdr.data_size = data_bytes;
    hdr.file_size = data_bytes + sizeof(wav_header_t) - 8;

    // Seek back to beginning and write updated header
    if (fseek(f, 0, SEEK_SET) != 0) {
        return false;
    }

    size_t written = fwrite(&hdr, 1, sizeof(hdr), f);
    return written == sizeof(hdr);
}

bool wav_parse_header(FILE* f, wav_info_t* info) {
    if (!f || !info) return false;

    // Seek to beginning
    if (fseek(f, 0, SEEK_SET) != 0) {
        return false;
    }

    wav_header_t hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        return false;
    }

    // Validate RIFF header
    if (memcmp(hdr.riff, "RIFF", 4) != 0) {
        return false;
    }
    if (memcmp(hdr.wave, "WAVE", 4) != 0) {
        return false;
    }
    if (memcmp(hdr.fmt, "fmt ", 4) != 0) {
        return false;
    }

    // Only support PCM format
    if (hdr.audio_format != 1) {
        return false;
    }

    // Validate data chunk
    if (memcmp(hdr.data, "data", 4) != 0) {
        // Some WAV files have extra chunks before data
        // For now, we only support canonical 44-byte header
        return false;
    }

    // Populate info
    info->sample_rate = hdr.sample_rate;
    info->num_channels = hdr.num_channels;
    info->bits_per_sample = hdr.bits_per_sample;
    info->data_size = hdr.data_size;
    info->data_offset = sizeof(wav_header_t);
    info->byte_rate = hdr.byte_rate;

    // Calculate duration
    if (hdr.byte_rate > 0) {
        info->duration_ms = (uint32_t)((uint64_t)hdr.data_size * 1000 / hdr.byte_rate);
    } else {
        info->duration_ms = 0;
    }

    return true;
}
