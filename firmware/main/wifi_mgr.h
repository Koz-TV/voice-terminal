#pragma once
#include <stdbool.h>
#include "esp_wifi_types.h"

void wifi_mgr_init(void);
bool wifi_mgr_has_credentials(void);
bool wifi_mgr_save_credentials(const char* ssid, const char* pass);
void wifi_mgr_set_auto_reconnect(bool enable);
bool wifi_mgr_connect_blocking(void);
bool wifi_mgr_connect_with_credentials(const char* ssid, const char* pass, int timeout_ms);
int wifi_mgr_scan(wifi_ap_record_t* out, size_t max);
void wifi_mgr_make_ap_ssid(char* out, size_t out_len);
