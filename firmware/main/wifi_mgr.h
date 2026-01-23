#pragma once
#include <stdbool.h>

void wifi_mgr_init(void);
bool wifi_mgr_has_credentials(void);
bool wifi_mgr_save_credentials(const char* ssid, const char* pass);
void wifi_mgr_connect_blocking(void);
