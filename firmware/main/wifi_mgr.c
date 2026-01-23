#include "wifi_mgr.h"
#include "app_config.h"

#include "esp_event.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <string.h>

#define WIFI_NAMESPACE "wifi"
#define WIFI_SSID_KEY "ssid"
#define WIFI_PASS_KEY "pass"

#define WIFI_CONNECTED_BIT BIT0

static const char* TAG = "wifi_mgr";
static EventGroupHandle_t s_wifi_event_group;
static esp_netif_t* s_sta_netif;
static bool s_auto_reconnect = true;
static bool s_manual_connect;

static void wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    (void)arg;
    (void)event_data;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (s_auto_reconnect && !s_manual_connect) {
            esp_wifi_connect();
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        if (s_auto_reconnect) {
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static bool wifi_mgr_load_credentials(char* ssid, size_t ssid_len, char* pass, size_t pass_len) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(WIFI_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return false;
    }
    size_t ssid_size = ssid_len;
    size_t pass_size = pass_len;
    err = nvs_get_str(nvs, WIFI_SSID_KEY, ssid, &ssid_size);
    if (err != ESP_OK || ssid_size == 0) {
        nvs_close(nvs);
        return false;
    }
    err = nvs_get_str(nvs, WIFI_PASS_KEY, pass, &pass_size);
    if (err != ESP_OK) {
        pass[0] = '\0';
    }
    nvs_close(nvs);
    return true;
}

void wifi_mgr_init(void) {
    s_wifi_event_group = xEventGroupCreate();
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
        return;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop init failed: %s", esp_err_to_name(err));
        return;
    }
    if (!s_sta_netif) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));
}

bool wifi_mgr_has_credentials(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(WIFI_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return false;
    }
    size_t len = 0;
    err = nvs_get_str(nvs, WIFI_SSID_KEY, NULL, &len);
    nvs_close(nvs);
    return err == ESP_OK && len > 1;
}

bool wifi_mgr_save_credentials(const char* ssid, const char* pass) {
    if (!ssid || ssid[0] == '\0') {
        return false;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(WIFI_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return false;
    }
    err = nvs_set_str(nvs, WIFI_SSID_KEY, ssid);
    if (err == ESP_OK && pass) {
        err = nvs_set_str(nvs, WIFI_PASS_KEY, pass);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err == ESP_OK;
}

void wifi_mgr_set_auto_reconnect(bool enable) {
    s_auto_reconnect = enable;
}

bool wifi_mgr_connect_blocking(void) {
    char ssid[33] = {0};
    char pass[65] = {0};
    if (!wifi_mgr_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        ESP_LOGW(TAG, "No Wi-Fi credentials stored");
        return false;
    }
    return wifi_mgr_connect_with_credentials(ssid, pass, 30000);
}

bool wifi_mgr_connect_with_credentials(const char* ssid, const char* pass, int timeout_ms) {
    if (!ssid || ssid[0] == '\0') {
        return false;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_err_t mode_err = esp_wifi_get_mode(&mode);
    if (mode_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_get_mode failed: %s", esp_err_to_name(mode_err));
        mode = WIFI_MODE_STA;
    }
    wifi_mode_t target_mode = (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) ? WIFI_MODE_APSTA : WIFI_MODE_STA;

    wifi_config_t wifi_config = {0};
    strncpy((char*)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    if (pass) {
        strncpy((char*)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password) - 1);
    }
    wifi_config.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(target_mode));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    s_manual_connect = true;
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        s_manual_connect = false;
        return false;
    }

    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    ESP_ERROR_CHECK(esp_wifi_connect());
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_event_group,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(timeout_ms));
    s_manual_connect = false;
    if (!(bits & WIFI_CONNECTED_BIT)) {
        ESP_LOGW(TAG, "Wi-Fi connect timeout");
        return false;
    }
    return true;
}

int wifi_mgr_scan(wifi_ap_record_t* out, size_t max) {
    if (!out || max == 0) {
        return -1;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_err_t mode_err = esp_wifi_get_mode(&mode);
    if (mode_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_get_mode failed: %s", esp_err_to_name(mode_err));
        mode = WIFI_MODE_STA;
    }
    wifi_mode_t target_mode = (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) ? WIFI_MODE_APSTA : WIFI_MODE_STA;

    wifi_scan_config_t scan_cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = true,
    };
    if (mode != target_mode) {
        ESP_ERROR_CHECK(esp_wifi_set_mode(target_mode));
    }
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return -1;
    }
    err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan start failed: %s", esp_err_to_name(err));
        return -1;
    }
    uint16_t ap_count = 0;
    ESP_ERROR_CHECK(esp_wifi_scan_get_ap_num(&ap_count));
    if (ap_count > max) {
        ap_count = max;
    }
    ESP_ERROR_CHECK(esp_wifi_scan_get_ap_records(&ap_count, out));
    return (int)ap_count;
}

void wifi_mgr_make_ap_ssid(char* out, size_t out_len) {
    if (!out || out_len == 0) {
        return;
    }
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(out, out_len, "%s-%02X%02X", APP_DEFAULT_AP_SSID, mac[4], mac[5]);
}
