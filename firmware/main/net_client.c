#include "net_client.h"
#include "app_config.h"

#include "esp_http_client.h"
#include "esp_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char* TAG = "net_client";

typedef struct {
    esp_http_client_handle_t client;
    char subtitle[2048];     // UTF-8 subtitle from body prefix
    bool subtitle_read;      // Flag: already extracted subtitle from stream
} net_client_impl_t;

static esp_err_t net_client_event_handler(esp_http_client_event_t* evt) {
    // Subtitle now in body, not header
    return ESP_OK;
}

static void build_url_path(const char* base, const char* path, char* out, size_t out_len) {
    size_t base_len = strlen(base);
    if (base_len > 0 && base[base_len - 1] == '/') {
        snprintf(out, out_len, "%s%s", base, path);
    } else {
        snprintf(out, out_len, "%s/%s", base, path);
    }
}

static void json_escape(const char* in, char* out, size_t out_len) {
    size_t oi = 0;
    for (size_t i = 0; in[i] && oi + 2 < out_len; ++i) {
        char c = in[i];
        if (c == '\\' || c == '"') {
            out[oi++] = '\\';
            out[oi++] = c;
        } else if (c == '\n') {
            out[oi++] = '\\';
            out[oi++] = 'n';
        } else if (c == '\r') {
            out[oi++] = '\\';
            out[oi++] = 'r';
        } else if (c == '\t') {
            out[oi++] = '\\';
            out[oi++] = 't';
        } else {
            out[oi++] = c;
        }
    }
    out[oi] = '\0';
}

net_client_stream_t net_client_ask_stream(const char* text) {
    net_client_stream_t s = {.ok = false, .impl = NULL};
    if (!text) {
        return s;
    }

    char url[256];
    build_url_path(APP_DEFAULT_BACKEND_URL, "v1/ask", url, sizeof(url));

    char escaped[512];
    json_escape(text, escaped, sizeof(escaped));
    char body[640];
    int body_len = snprintf(body, sizeof(body), "{\"text\":\"%s\"}", escaped);
    if (body_len <= 0 || body_len >= (int)sizeof(body)) {
        ESP_LOGE(TAG, "Prompt too long");
        return s;
    }

    net_client_impl_t* impl = calloc(1, sizeof(*impl));
    if (!impl) {
        return s;
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = APP_HTTP_TIMEOUT_MS,
        .buffer_size = APP_NET_RX_CHUNK,
        .buffer_size_tx = 1024,
        .transport_type = HTTP_TRANSPORT_OVER_TCP,
        .event_handler = net_client_event_handler,
        .user_data = impl,
    };
    impl->client = esp_http_client_init(&cfg);
    if (!impl->client) {
        free(impl);
        return s;
    }

    esp_http_client_set_method(impl->client, HTTP_METHOD_POST);
    esp_http_client_set_header(impl->client, "Content-Type", "application/json");

    if (esp_http_client_open(impl->client, body_len) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP open failed");
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }
    int written = esp_http_client_write(impl->client, body, body_len);
    if (written != body_len) {
        ESP_LOGE(TAG, "HTTP write failed");
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    if (esp_http_client_fetch_headers(impl->client) < 0) {
        ESP_LOGE(TAG, "HTTP fetch headers failed");
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }
    int status = esp_http_client_get_status_code(impl->client);
    if (status != 200) {
        char err_buf[192] = {0};
        int r = esp_http_client_read(impl->client, err_buf, sizeof(err_buf) - 1);
        if (r > 0) {
            err_buf[r] = '\0';
            ESP_LOGE(TAG, "HTTP status %d: %s", status, err_buf);
        } else {
            ESP_LOGE(TAG, "HTTP status %d", status);
        }
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    // Read subtitle prefix from body immediately
    uint32_t text_len = 0;
    int r = esp_http_client_read(impl->client, (char*)&text_len, 4);
    if (r != 4) {
        ESP_LOGE(TAG, "Failed to read subtitle length");
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    if (text_len > 0 && text_len < sizeof(impl->subtitle)) {
        r = esp_http_client_read(impl->client, impl->subtitle, text_len);
        if (r != (int)text_len) {
            ESP_LOGE(TAG, "Failed to read subtitle text");
            esp_http_client_close(impl->client);
            esp_http_client_cleanup(impl->client);
            free(impl);
            return s;
        }
        impl->subtitle[text_len] = '\0';
        ESP_LOGI(TAG, "Subtitle (%d bytes): %s", (int)strlen(impl->subtitle), impl->subtitle);
    } else if (text_len >= sizeof(impl->subtitle)) {
        ESP_LOGW(TAG, "Subtitle too long (%lu bytes), truncating", text_len);
        r = esp_http_client_read(impl->client, impl->subtitle, sizeof(impl->subtitle) - 1);
        impl->subtitle[sizeof(impl->subtitle) - 1] = '\0';
        uint32_t remaining = text_len - r;
        char discard[128];
        while (remaining > 0) {
            int to_read = remaining > sizeof(discard) ? sizeof(discard) : remaining;
            int discarded = esp_http_client_read(impl->client, discard, to_read);
            if (discarded <= 0) break;
            remaining -= discarded;
        }
    }
    impl->subtitle_read = true;

    ESP_LOGI(TAG, "/v1/ask stream ready");
    s.ok = true;
    s.impl = impl;
    return s;
}

net_client_stream_t net_client_ask_audio_stream(const uint8_t* audio, size_t audio_len, int sample_rate) {
    net_client_stream_t s = {.ok = false, .impl = NULL};
    if (!audio || audio_len == 0) {
        return s;
    }

    char url[256];
    build_url_path(APP_DEFAULT_BACKEND_URL, "v1/ask_audio", url, sizeof(url));

    net_client_impl_t* impl = calloc(1, sizeof(*impl));
    if (!impl) {
        return s;
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = APP_HTTP_TIMEOUT_MS,
        .buffer_size = APP_NET_RX_CHUNK,
        .buffer_size_tx = 1024,
        .transport_type = HTTP_TRANSPORT_OVER_TCP,
        .event_handler = net_client_event_handler,
        .user_data = impl,
    };
    impl->client = esp_http_client_init(&cfg);
    if (!impl->client) {
        free(impl);
        return s;
    }

    esp_http_client_set_method(impl->client, HTTP_METHOD_POST);
    esp_http_client_set_header(impl->client, "Content-Type", "audio/pcm");
    char sr_header[16];
    snprintf(sr_header, sizeof(sr_header), "%d", sample_rate);
    esp_http_client_set_header(impl->client, "X-Sample-Rate", sr_header);

    if (esp_http_client_open(impl->client, audio_len) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP open failed");
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }
    size_t sent = 0;
    while (sent < audio_len) {
        int to_write = (audio_len - sent) > 1024 ? 1024 : (int)(audio_len - sent);
        int written = esp_http_client_write(impl->client, (const char*)(audio + sent), to_write);
        if (written <= 0) {
            ESP_LOGE(TAG, "HTTP write failed");
            esp_http_client_close(impl->client);
            esp_http_client_cleanup(impl->client);
            free(impl);
            return s;
        }
        sent += (size_t)written;
    }

    if (esp_http_client_fetch_headers(impl->client) < 0) {
        ESP_LOGE(TAG, "HTTP fetch headers failed");
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }
    int status = esp_http_client_get_status_code(impl->client);
    if (status != 200) {
        char err_buf[192] = {0};
        int r = esp_http_client_read(impl->client, err_buf, sizeof(err_buf) - 1);
        if (r > 0) {
            err_buf[r] = '\0';
            ESP_LOGE(TAG, "HTTP status %d: %s", status, err_buf);
        } else {
            ESP_LOGE(TAG, "HTTP status %d", status);
        }
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    // Read subtitle prefix from body immediately
    uint32_t text_len = 0;
    int r = esp_http_client_read(impl->client, (char*)&text_len, 4);
    if (r != 4) {
        ESP_LOGE(TAG, "Failed to read subtitle length");
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    if (text_len > 0 && text_len < sizeof(impl->subtitle)) {
        r = esp_http_client_read(impl->client, impl->subtitle, text_len);
        if (r != (int)text_len) {
            ESP_LOGE(TAG, "Failed to read subtitle text");
            esp_http_client_close(impl->client);
            esp_http_client_cleanup(impl->client);
            free(impl);
            return s;
        }
        impl->subtitle[text_len] = '\0';
        ESP_LOGI(TAG, "Subtitle (%d bytes): %s", (int)strlen(impl->subtitle), impl->subtitle);
    } else if (text_len >= sizeof(impl->subtitle)) {
        ESP_LOGW(TAG, "Subtitle too long (%lu bytes), truncating", text_len);
        r = esp_http_client_read(impl->client, impl->subtitle, sizeof(impl->subtitle) - 1);
        impl->subtitle[sizeof(impl->subtitle) - 1] = '\0';
        uint32_t remaining = text_len - r;
        char discard[128];
        while (remaining > 0) {
            int to_read = remaining > sizeof(discard) ? sizeof(discard) : remaining;
            int discarded = esp_http_client_read(impl->client, discard, to_read);
            if (discarded <= 0) break;
            remaining -= discarded;
        }
    }
    impl->subtitle_read = true;

    ESP_LOGI(TAG, "/v1/ask_audio stream ready");
    s.ok = true;
    s.impl = impl;
    return s;
}

int net_client_read(net_client_stream_t* s, unsigned char* buf, size_t buf_len) {
    if (!s || !s->impl || !buf || buf_len == 0) {
        return -1;
    }
    net_client_impl_t* impl = (net_client_impl_t*)s->impl;

    // Read PCM audio data (subtitle already extracted during stream setup)
    int r = esp_http_client_read(impl->client, (char*)buf, buf_len);
    return r;
}

bool net_client_get_subtitle(net_client_stream_t* s, char* out, size_t out_len) {
    if (!s || !s->impl || !out || out_len == 0) {
        return false;
    }
    net_client_impl_t* impl = (net_client_impl_t*)s->impl;
    if (impl->subtitle[0] == '\0') {
        return false;
    }
    strncpy(out, impl->subtitle, out_len - 1);
    out[out_len - 1] = '\0';
    return true;
}

void net_client_close(net_client_stream_t* s) {
    if (!s || !s->impl) {
        return;
    }
    net_client_impl_t* impl = (net_client_impl_t*)s->impl;
    esp_http_client_close(impl->client);
    esp_http_client_cleanup(impl->client);
    free(impl);
    s->impl = NULL;
    s->ok = false;
}
