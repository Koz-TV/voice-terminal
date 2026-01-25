#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

typedef enum {
    UI_STATE_READY = 0,
    UI_STATE_LISTENING,
    UI_STATE_THINKING,
    UI_STATE_SPEAKING,
} ui_state_t;

void ui_init(void);
void ui_set_status(const char* status);
void ui_set_state(ui_state_t state);
void ui_set_subtitle(const char* subtitle);
void ui_append_subtitle(const char* text);
void ui_scroll_subtitle(int delta_lines);
void ui_subtitle_scroll_to_bottom(void);

void ui_set_input(const char* input);
void ui_set_audio_level(uint8_t level);
void ui_flush(void);
void ui_set_test_pattern(bool enable);
void ui_set_nav_enabled(bool enabled);
bool ui_poll_event(ui_event_t* ev);

// Accessors for device control
const char* ui_get_status(void);
const char* ui_get_subtitle(void);
const char* ui_get_input(void);
ui_state_t ui_get_state(void);
void ui_get_framebuffer(uint16_t** fb, int* width, int* height);

// Inject virtual key event
void ui_inject_key(ui_event_type_t type, char ch);
bool ui_poll_injected(ui_event_t* ev);
