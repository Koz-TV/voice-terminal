#pragma once
#include <stdbool.h>
void captive_portal_start(void);
void captive_portal_start_async(void);
bool captive_portal_is_running(void);
bool captive_portal_has_credentials(void);
void captive_portal_clear_credentials(void);
