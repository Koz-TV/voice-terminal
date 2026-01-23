#include "captive_portal.h"
#include "app_config.h"
#include "wifi_mgr.h"
#include "ui.h"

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
static char s_last_error[96];
static TaskHandle_t s_portal_task;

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

static void html_escape(const char* in, char* out, size_t out_len) {
    size_t used = 0;
    for (size_t i = 0; in[i] && used + 1 < out_len; ++i) {
        const char* repl = NULL;
        switch (in[i]) {
            case '&': repl = "&amp;"; break;
            case '<': repl = "&lt;"; break;
            case '>': repl = "&gt;"; break;
            case '"': repl = "&quot;"; break;
            case '\'': repl = "&#39;"; break;
            default: break;
        }
        if (repl) {
            size_t len = strlen(repl);
            if (used + len >= out_len) {
                break;
            }
            memcpy(out + used, repl, len);
            used += len;
        } else {
            out[used++] = in[i];
        }
    }
    out[used] = '\0';
}

static esp_err_t portal_redirect(httpd_req_t* req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t portal_favicon(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t portal_root_get(httpd_req_t* req) {
    wifi_ap_record_t aps[12];
    int ap_count = wifi_mgr_scan(aps, sizeof(aps) / sizeof(aps[0]));

    char* html = malloc(4096);
    if (!html) {
        httpd_resp_sendstr(req, "Out of memory");
        return ESP_FAIL;
    }
    size_t used = 0;
    const size_t cap = 4096;
#define APPEND(fmt, ...) \
    do { \
        if (used < cap) { \
            int written = snprintf(html + used, cap - used, fmt, ##__VA_ARGS__); \
            if (written > 0) { \
                used += (size_t)written; \
            } \
        } \
    } while (0)

    APPEND("<!doctype html><html><head><meta charset='utf-8'/>"
           "<meta name='viewport' content='width=device-width, initial-scale=1'/>"
           "<title>Voice Terminal Setup</title>"
           "<style>"
           "body{font-family:sans-serif;padding:20px;background:#111;color:#eee}"
           "h2{margin-top:0}"
           ".ssid{display:block;margin:8px 0;padding:8px;border:1px solid #333;border-radius:6px}"
           ".meta{font-size:12px;color:#bbb}"
           "input[type=text],input[type=password]{width:100%%;padding:10px;margin:6px 0;border-radius:6px;border:1px solid #444;background:#222;color:#eee}"
           "button{padding:10px 16px;border:0;border-radius:6px;background:#2ecc71;color:#111;font-weight:600}"
           ".error{margin:10px 0;padding:10px;border-radius:6px;background:#3b1b1b;color:#ffdada}"
           "</style></head><body>");
    APPEND("<h2>Voice Terminal Wi-Fi</h2>");

    if (s_last_error[0]) {
        char err_esc[160];
        html_escape(s_last_error, err_esc, sizeof(err_esc));
        APPEND("<div class='error'>%s</div>", err_esc);
    }

    APPEND("<form method='POST' action='/save'>");
    APPEND("<div class='meta'>Choose a network or enter SSID manually.</div>");

    if (ap_count > 0) {
        for (int i = 0; i < ap_count; ++i) {
            char ssid_esc[96];
            html_escape((const char*)aps[i].ssid, ssid_esc, sizeof(ssid_esc));
            const char* security = (aps[i].authmode == WIFI_AUTH_OPEN) ? "open" : "locked";
            APPEND("<label class='ssid'><input type='radio' name='ssid_choice' value='%s'> %s "
                   "<span class='meta'>(%ddBm, %s)</span></label>",
                   ssid_esc, ssid_esc, aps[i].rssi, security);
        }
    } else {
        APPEND("<div class='meta'>No networks found. Try again or enter SSID manually.</div>");
    }

    APPEND("<label>Manual SSID</label><input name='ssid_manual' type='text'/>");
    APPEND("<label>Password</label><input name='password' type='password'/>");
    APPEND("<button type='submit'>Save & Connect</button>");
    APPEND("</form></body></html>");

#undef APPEND

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
    free(html);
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

    char ssid_choice[33] = {0};
    char ssid_manual[33] = {0};
    char pass[65] = {0};
    parse_form_field(body, "ssid_choice", ssid_choice, sizeof(ssid_choice));
    parse_form_field(body, "ssid_manual", ssid_manual, sizeof(ssid_manual));
    parse_form_field(body, "password", pass, sizeof(pass));

    const char* ssid = ssid_choice[0] ? ssid_choice : ssid_manual;
    if (!ssid || ssid[0] == '\0') {
        snprintf(s_last_error, sizeof(s_last_error), "SSID is required");
        ui_set_status("SETUP WIFI");
        ui_set_subtitle("Missing SSID\nConnect and try again");
        ui_flush();
        return portal_redirect(req);
    }

    if (!wifi_mgr_save_credentials(ssid, pass)) {
        snprintf(s_last_error, sizeof(s_last_error), "Failed to save credentials");
        ui_set_status("SETUP WIFI");
        ui_set_subtitle("Save failed\nCheck storage");
        ui_flush();
        return portal_redirect(req);
    }

    if (wifi_mgr_connect_with_credentials(ssid, pass, 15000)) {
        s_last_error[0] = '\0';
        s_got_creds = true;
        httpd_resp_sendstr(req, "Saved. Connecting...");
        return ESP_OK;
    }

    snprintf(s_last_error, sizeof(s_last_error), "Failed to connect to %s", ssid);
    char ap_ssid[32] = {0};
    char msg[192] = {0};
    wifi_mgr_make_ap_ssid(ap_ssid, sizeof(ap_ssid));
    snprintf(msg, sizeof(msg),
             "Wi-Fi failed\nCheck password\nConnect to %s",
             ap_ssid);
    ui_set_status("SETUP WIFI");
    ui_set_subtitle(msg);
    ui_flush();
    portal_redirect(req);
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

static void captive_portal_task(void* arg) {
    (void)arg;
    captive_portal_start();
    s_portal_task = NULL;
    vTaskDelete(NULL);
}

void captive_portal_start(void) {
    s_got_creds = false;
    s_portal_running = true;
    s_last_error[0] = '\0';
    wifi_mgr_set_auto_reconnect(false);

    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);

    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }

    wifi_config_t ap_config = {0};
    char ap_ssid[32] = {0};
    wifi_mgr_make_ap_ssid(ap_ssid, sizeof(ap_ssid));
    strncpy((char*)ap_config.ap.ssid, ap_ssid, sizeof(ap_config.ap.ssid) - 1);
    strncpy((char*)ap_config.ap.password, APP_DEFAULT_AP_PASS, sizeof(ap_config.ap.password) - 1);
    ap_config.ap.ssid_len = strlen(ap_ssid);
    ap_config.ap.max_connection = 4;
    ap_config.ap.authmode = WIFI_AUTH_OPEN;
    if (APP_DEFAULT_AP_PASS[0]) {
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    }

    ESP_LOGI(TAG, "AP SSID: %s, portal: http://192.168.4.1", ap_ssid);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_uri_handlers = 16;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_httpd, &config) == ESP_OK) {
        httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = portal_root_get};
        httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = portal_save_post};
        httpd_uri_t favicon = {.uri = "/favicon.ico", .method = HTTP_GET, .handler = portal_favicon};
        httpd_uri_t index = {.uri = "/index.html", .method = HTTP_GET, .handler = portal_redirect};

        httpd_uri_t gen_204 = {.uri = "/generate_204", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t gen_204_alt = {.uri = "/gen_204", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t hotspot = {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t apple_success = {.uri = "/library/test/success.html", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t ncsi = {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t connecttest = {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t success = {.uri = "/success.html", .method = HTTP_GET, .handler = portal_redirect};
        httpd_uri_t catch_all = {.uri = "/*", .method = HTTP_GET, .handler = portal_redirect};

        httpd_register_uri_handler(s_httpd, &root);
        httpd_register_uri_handler(s_httpd, &save);
        httpd_register_uri_handler(s_httpd, &favicon);
        httpd_register_uri_handler(s_httpd, &index);
        httpd_register_uri_handler(s_httpd, &gen_204);
        httpd_register_uri_handler(s_httpd, &gen_204_alt);
        httpd_register_uri_handler(s_httpd, &hotspot);
        httpd_register_uri_handler(s_httpd, &apple_success);
        httpd_register_uri_handler(s_httpd, &ncsi);
        httpd_register_uri_handler(s_httpd, &connecttest);
        httpd_register_uri_handler(s_httpd, &success);
        httpd_register_uri_handler(s_httpd, &catch_all);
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
    wifi_mgr_set_auto_reconnect(true);
}

void captive_portal_start_async(void) {
    if (s_portal_running || s_portal_task) {
        return;
    }
    xTaskCreate(captive_portal_task, "portal", 6144, NULL, 4, &s_portal_task);
}

bool captive_portal_is_running(void) {
    return s_portal_running;
}

bool captive_portal_has_credentials(void) {
    return s_got_creds;
}

void captive_portal_clear_credentials(void) {
    s_got_creds = false;
}
