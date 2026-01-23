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
    char subtitle[192];
} net_client_impl_t;

static esp_err_t net_client_event_handler(esp_http_client_event_t* evt) {
    if (!evt) {
        return ESP_OK;
    }
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "X-Text") == 0) {
            net_client_impl_t* impl = (net_client_impl_t*)evt->user_data;
            if (impl) {
                strncpy(impl->subtitle, evt->header_value, sizeof(impl->subtitle) - 1);
                impl->subtitle[sizeof(impl->subtitle) - 1] = '\0';
            }
        }
    }
    return ESP_OK;
}

static void build_url(const char* base, char* out, size_t out_len) {
    size_t base_len = strlen(base);
    if (base_len > 0 && base[base_len - 1] == '/') {
        snprintf(out, out_len, "%sv1/ask", base);
    } else {
        snprintf(out, out_len, "%s/v1/ask", base);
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
    build_url(APP_DEFAULT_BACKEND_URL, url, sizeof(url));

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
        ESP_LOGE(TAG, "HTTP status %d", status);
        esp_http_client_close(impl->client);
        esp_http_client_cleanup(impl->client);
        free(impl);
        return s;
    }

    if (impl->subtitle[0]) {
        ESP_LOGI(TAG, "X-Text: %.96s", impl->subtitle);
    } else {
        ESP_LOGW(TAG, "X-Text header missing");
    }
    s.ok = true;
    s.impl = impl;
    return s;
}

int net_client_read(net_client_stream_t* s, unsigned char* buf, size_t buf_len) {
    if (!s || !s->impl || !buf || buf_len == 0) {
        return -1;
    }
    net_client_impl_t* impl = (net_client_impl_t*)s->impl;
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
