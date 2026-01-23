#include "net_client.h"

// TODO: Implement using esp_http_client (chunked transfer) against /v1/ask.
net_client_stream_t net_client_ask_stream(const char* text) {
    (void)text;
    net_client_stream_t s = { .ok = false, .impl = 0 };
    return s;
}
int net_client_read(net_client_stream_t* s, unsigned char* buf, size_t buf_len) {
    (void)s; (void)buf; (void)buf_len;
    return -1;
}
void net_client_close(net_client_stream_t* s) { (void)s; }
