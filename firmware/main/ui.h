#pragma once
#include <stdbool.h>
#include <stddef.h>

void ui_init(void);
void ui_set_status(const char* status);
void ui_set_subtitle(const char* subtitle);

// Returns true if user submitted text (e.g., Enter).
bool ui_poll_text_submit(char* out, size_t out_len);
