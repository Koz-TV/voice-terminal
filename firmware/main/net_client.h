#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool ok;
    void* impl; // opaque
} net_client_stream_t;

// Start a streaming request to backend for a prompt.
net_client_stream_t net_client_ask_stream(const char* text);
net_client_stream_t net_client_ask_audio_stream(const uint8_t* audio, size_t audio_len, int sample_rate);

// Read bytes from the stream. Returns number of bytes read, 0 on EOF, <0 on error.
int net_client_read(net_client_stream_t* s, unsigned char* buf, size_t buf_len);

// Retrieve subtitle from X-Text header if present.
bool net_client_get_subtitle(net_client_stream_t* s, char* out, size_t out_len);

void net_client_close(net_client_stream_t* s);
