#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    UI_EVENT_NONE = 0,
    UI_EVENT_CHAR,
    UI_EVENT_ENTER,
    UI_EVENT_BACKSPACE,
    UI_EVENT_TAB,
    UI_EVENT_UP,
    UI_EVENT_DOWN,
    UI_EVENT_LEFT,
    UI_EVENT_RIGHT,
} ui_event_type_t;

typedef struct {
    ui_event_type_t type;
    char ch;
} ui_event_t;

void ui_init(void);
void ui_set_status(const char* status);
void ui_set_subtitle(const char* subtitle);

void ui_set_input(const char* input);
void ui_flush(void);
void ui_set_test_pattern(bool enable);
void ui_set_nav_enabled(bool enabled);
bool ui_poll_event(ui_event_t* ev);
