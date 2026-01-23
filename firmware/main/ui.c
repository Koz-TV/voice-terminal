#include "ui.h"
#include <string.h>

// TODO: Implement with device display + keyboard.
// MVP placeholder: no real UI. Codex should implement proper UI.

static char g_status[32] = "BOOT";

void ui_init(void) {
    // init display/keyboard
}

void ui_set_status(const char* status) {
    if (!status) return;
    strncpy(g_status, status, sizeof(g_status)-1);
    g_status[sizeof(g_status)-1] = 0;
}

bool ui_poll_text_submit(char* out, size_t out_len) {
    // TODO: read keyboard buffer; return true on Enter
    (void)out; (void)out_len;
    return false;
}
