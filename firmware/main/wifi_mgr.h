#pragma once
#include <stdbool.h>

void wifi_mgr_init(void);
bool wifi_mgr_has_credentials(void);
void wifi_mgr_connect_blocking(void);
