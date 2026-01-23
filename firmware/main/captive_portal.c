#include "captive_portal.h"
#include "app_config.h"
#include "wifi_mgr.h"

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"
#include <stdlib.h>
#include <string.h>

static const char* TAG = "captive_portal";
static httpd_handle_t s_httpd;
static TaskHandle_t s_dns_task;
static esp_netif_t* s_ap_netif;
static bool s_portal_running;
static bool s_got_creds;

static void url_decode(char* dst, const char* src, size_t dst_len) {
    size_t di = 0;
    for (size_t si = 0; src[si] && di + 1 < dst_len; ++si) {
        if (src[si] == '+') {
            dst[di++] = ' ';
        } else if (src[si] == '%' && src[si + 1] && src[si + 2]) {
            char hex[3] = {src[si + 1], src[si + 2], 0};
            dst[di++] = (char)strtol(hex, NULL, 16);
            si += 2;
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

static bool parse_form_field(const char* body, const char* key, char* out, size_t out_len) {
    const char* found = strstr(body, key);
    if (!found) {
        return false;
    }
    found += strlen(key);
    if (*found != '=') {
        return false;
    }
    found++;
    const char* end = strchr(found, '&');
    size_t len = end ? (size_t)(end - found) : strlen(found);
    char tmp[128] = {0};
    if (len >= sizeof(tmp)) {
        len = sizeof(tmp) - 1;
    }
    memcpy(tmp, found, len);
    url_decode(out, tmp, out_len);
    return true;
}

static esp_err_t portal_root_get(httpd_req_t* req) {
    const char* html =
        "<!doctype html><html><head><meta charset='utf-8'/>"
        "<meta name='viewport' content='width=device-width, initial-scale=1'/>"
        "<title>Voice Terminal Setup</title>"
        "<style>body{font-family:sans-serif;padding:24px;background:#111;color:#eee}"
        "input{width:100%;padding:10px;margin:8px 0;border-radius:6px;border:1px solid #444;background:#222;color:#eee}"
        "button{padding:10px 16px;border:0;border-radius:6px;background:#2ecc71;color:#111;font-weight:600}</style>"
        "</head><body>"
        "<h2>Voice Terminal Wi-Fi</h2>"
        "<form method='POST' action='/save'>"
        "<label>SSID</label><input name='ssid'/>"
        "<label>Password</label><input name='password' type='password'/>"
        "<button type='submit'>Save</button>"
        "</form></body></html>";
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t portal_save_post(httpd_req_t* req) {
    char body[256] = {0};
    int total = req->content_len;
    if (total <= 0 || total >= (int)sizeof(body)) {
        httpd_resp_sendstr(req, "Invalid request");
        return ESP_FAIL;
    }
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, body + received, sizeof(body) - received - 1);
        if (r <= 0) {
            return ESP_FAIL;
        }
        received += r;
    }

    char ssid[33] = {0};
    char pass[65] = {0};
    parse_form_field(body, "ssid", ssid, sizeof(ssid));
    parse_form_field(body, "password", pass, sizeof(pass));

    if (!wifi_mgr_save_credentials(ssid, pass)) {
        httpd_resp_sendstr(req, "Failed to save credentials");
        return ESP_FAIL;
    }

    s_got_creds = true;
    httpd_resp_sendstr(req, "Saved. You can close this page.");
    return ESP_OK;
}

static void dns_server_task(void* arg) {
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "DNS socket create failed");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "DNS bind failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    while (s_portal_running) {
        uint8_t buf[512];
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int len = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr*)&from, &from_len);
        if (len <= 0) {
            continue;
        }
        if (len < 12) {
            continue;
        }

        uint8_t resp[512];
        memcpy(resp, buf, len);
        resp[2] = 0x81;
        resp[3] = 0x80;
        resp[6] = 0x00;
        resp[7] = 0x01;
        resp[8] = 0x00;
        resp[9] = 0x00;
        resp[10] = 0x00;
        resp[11] = 0x00;

        size_t qname_end = 12;
        while (qname_end < (size_t)len && resp[qname_end] != 0) {
            qname_end += resp[qname_end] + 1;
        }
        if (qname_end + 5 >= (size_t)len) {
            continue;
        }
        qname_end += 1 + 4;

        size_t offset = qname_end;
        resp[offset++] = 0xC0;
        resp[offset++] = 0x0C;
        resp[offset++] = 0x00;
        resp[offset++] = 0x01;
        resp[offset++] = 0x00;
        resp[offset++] = 0x01;
        resp[offset++] = 0x00;
        resp[offset++] = 0x00;
        resp[offset++] = 0x01;
        resp[offset++] = 0x2C;
        resp[offset++] = 0x00;
        resp[offset++] = 0x04;

        esp_netif_ip_info_t ip_info;
        esp_netif_get_ip_info(s_ap_netif, &ip_info);
        resp[offset++] = ip4_addr1(&ip_info.ip);
        resp[offset++] = ip4_addr2(&ip_info.ip);
        resp[offset++] = ip4_addr3(&ip_info.ip);
        resp[offset++] = ip4_addr4(&ip_info.ip);

        sendto(sock, resp, offset, 0, (struct sockaddr*)&from, from_len);
    }
    close(sock);
    vTaskDelete(NULL);
}

void captive_portal_start(void) {
    s_got_creds = false;
    s_portal_running = true;

    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }

    wifi_config_t ap_config = {0};
    strncpy((char*)ap_config.ap.ssid, APP_DEFAULT_AP_SSID, sizeof(ap_config.ap.ssid) - 1);
    strncpy((char*)ap_config.ap.password, APP_DEFAULT_AP_PASS, sizeof(ap_config.ap.password) - 1);
    ap_config.ap.ssid_len = strlen(APP_DEFAULT_AP_SSID);
    ap_config.ap.max_connection = 4;
    ap_config.ap.authmode = WIFI_AUTH_OPEN;
    if (APP_DEFAULT_AP_PASS[0]) {
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 4096;
    if (httpd_start(&s_httpd, &config) == ESP_OK) {
        httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = portal_root_get};
        httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = portal_save_post};
        httpd_register_uri_handler(s_httpd, &root);
        httpd_register_uri_handler(s_httpd, &save);
    }

    xTaskCreate(dns_server_task, "dns_server", 4096, NULL, 4, &s_dns_task);

    while (!s_got_creds) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    s_portal_running = false;
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    if (s_dns_task) {
        vTaskDelay(pdMS_TO_TICKS(200));
        s_dns_task = NULL;
    }
    ESP_ERROR_CHECK(esp_wifi_stop());
}
