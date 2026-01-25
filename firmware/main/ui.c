#include "ui.h"
#include "app_config.h"
#include "i2c_bus.h"

#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>

#define UI_WIDTH APP_LCD_VIEW_WIDTH
#define UI_HEIGHT APP_LCD_VIEW_HEIGHT

#define UI_MARGIN 6
#define UI_STATUS_BAR_HEIGHT 20
#define UI_FOOTER_HEIGHT 14
#define UI_INDICATOR_W 36
#define UI_INDICATOR_H 14
#define UI_FRAME_PERIOD_MS 50
#define UI_SUBTITLE_MAX_LINES 160
#define UI_SUBTITLE_LINE_MAX 40
#define UI_LINE_BUF_SIZE (UI_SUBTITLE_MAX_LINES * (UI_SUBTITLE_LINE_MAX + 1))

#define COLOR_BG 0x0000
#define COLOR_TEXT 0xFFFF
#define COLOR_STATUS_BG 0x07E0
#define COLOR_STATUS_TEXT 0x0000
#define COLOR_RED 0xF800
#define COLOR_GREEN 0x07E0
#define COLOR_BLUE 0x001F
#define COLOR_YELLOW 0xFFE0
#define COLOR_CYAN 0x07FF
#define COLOR_MAGENTA 0xF81F
#define COLOR_GRAY 0x8410

#define KEY_BACKSPACE 0x2a
#define KEY_TAB 0x2b
#define KEY_ENTER 0x28
#define KEY_LEFT_CTRL 0x80
#define KEY_LEFT_SHIFT 0x81
#define KEY_LEFT_ALT 0x82
#define KEY_LEFT_META 0x83
#define KEY_CAPSLOCK 0x84

typedef struct {
    const char value_first;
    const char value_second;
} key_value_t;

static const key_value_t key_value_map[4][14] = {
    {{'`', '~'}, {'1', '!'}, {'2', '@'}, {'3', '#'}, {'4', '$'}, {'5', '%'}, {'6', '^'},
     {'7', '&'}, {'8', '*'}, {'9', '('}, {'0', ')'}, {'-', '_'}, {'=', '+'}, {KEY_BACKSPACE, KEY_BACKSPACE}},
    {{KEY_TAB, KEY_TAB}, {'q', 'Q'}, {'w', 'W'}, {'e', 'E'}, {'r', 'R'}, {'t', 'T'}, {'y', 'Y'},
     {'u', 'U'}, {'i', 'I'}, {'o', 'O'}, {'p', 'P'}, {'[', '{'}, {']', '}'}, {'\\', '|'}},
    {{KEY_LEFT_SHIFT, KEY_LEFT_SHIFT}, {KEY_CAPSLOCK, KEY_CAPSLOCK}, {'a', 'A'}, {'s', 'S'}, {'d', 'D'},
     {'f', 'F'}, {'g', 'G'}, {'h', 'H'}, {'j', 'J'}, {'k', 'K'}, {'l', 'L'}, {';', ':'},
     {'\'', '\"'}, {KEY_ENTER, KEY_ENTER}},
    {{KEY_LEFT_CTRL, KEY_LEFT_CTRL}, {KEY_LEFT_META, KEY_LEFT_META}, {KEY_LEFT_ALT, KEY_LEFT_ALT}, {'z', 'Z'},
     {'x', 'X'}, {'c', 'C'}, {'v', 'V'}, {'b', 'B'}, {'n', 'N'}, {'m', 'M'}, {',', '<'},
     {'.', '>'}, {'/', '?'}, {' ', ' '}},
};

static const uint8_t font5x7[96][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12},
    {0x23, 0x13, 0x08, 0x64, 0x62}, {0x36, 0x49, 0x55, 0x22, 0x50},
    {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x14, 0x08, 0x3E, 0x08, 0x14},
    {0x08, 0x08, 0x3E, 0x08, 0x08}, {0x00, 0x50, 0x30, 0x00, 0x00},
    {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E},
    {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30},
    {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x08, 0x14, 0x22, 0x41, 0x00},
    {0x14, 0x14, 0x14, 0x14, 0x14}, {0x00, 0x41, 0x22, 0x14, 0x08},
    {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x04, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
    {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
    {0x00, 0x7F, 0x41, 0x41, 0x00}, {0x02, 0x04, 0x08, 0x10, 0x20},
    {0x00, 0x41, 0x41, 0x7F, 0x00}, {0x04, 0x02, 0x01, 0x02, 0x04},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0x00, 0x01, 0x02, 0x04, 0x00},
    {0x20, 0x54, 0x54, 0x54, 0x78}, {0x7F, 0x48, 0x44, 0x44, 0x38},
    {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02},
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, {0x7F, 0x08, 0x04, 0x04, 0x78},
    {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00},
    {0x7C, 0x04, 0x18, 0x04, 0x78}, {0x7C, 0x08, 0x04, 0x04, 0x78},
    {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08},
    {0x08, 0x14, 0x14, 0x18, 0x7C}, {0x7C, 0x08, 0x04, 0x04, 0x08},
    {0x48, 0x54, 0x54, 0x54, 0x20}, {0x04, 0x3F, 0x44, 0x40, 0x20},
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44},
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, {0x44, 0x64, 0x54, 0x4C, 0x44},
    {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x7F, 0x00, 0x00},
    {0x00, 0x41, 0x36, 0x08, 0x00}, {0x08, 0x08, 0x2A, 0x1C, 0x08},
    {0x08, 0x1C, 0x2A, 0x08, 0x08},
};

// Cyrillic font 5x7 (Russian alphabet)
// Windows-1251 encoding: А-Я (0xC0-0xDF), а-я (0xE0-0xFF), Ё=0xA8, ё=0xB8
// Array indices: [0-31]=А-Я, [32-63]=а-я, [64]=Ё, [65]=ё
static const uint8_t font5x7_cyrillic[66][5] = {
    // А-Я (uppercase, 0xC0-0xDF)
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, // [0] А (A)
    {0x7F, 0x49, 0x49, 0x49, 0x36}, // [1] Б
    {0x7F, 0x49, 0x49, 0x49, 0x36}, // [2] В (B)
    {0x7F, 0x01, 0x01, 0x01, 0x01}, // [3] Г
    {0x60, 0x3E, 0x21, 0x3F, 0x60}, // [4] Д
    {0x7F, 0x49, 0x49, 0x49, 0x41}, // [5] Е (E)
    {0x22, 0x41, 0x49, 0x49, 0x36}, // [6] Ж
    {0x46, 0x29, 0x19, 0x09, 0x7F}, // [7] З (3)
    {0x7F, 0x20, 0x10, 0x08, 0x7F}, // [8] И
    {0x7F, 0x20, 0x10, 0x0A, 0x7F}, // [9] Й
    {0x7F, 0x08, 0x14, 0x22, 0x41}, // [10] К (K)
    {0x60, 0x30, 0x0F, 0x01, 0x7F}, // [11] Л
    {0x7F, 0x02, 0x04, 0x02, 0x7F}, // [12] М (M)
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, // [13] Н (H)
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, // [14] О (O)
    {0x7F, 0x01, 0x01, 0x01, 0x7F}, // [15] П
    {0x7F, 0x09, 0x09, 0x09, 0x06}, // [16] Р (P)
    {0x3E, 0x41, 0x41, 0x41, 0x22}, // [17] С (C)
    {0x01, 0x01, 0x7F, 0x01, 0x01}, // [18] Т (T)
    {0x63, 0x14, 0x08, 0x14, 0x63}, // [19] У (Y)
    {0x1C, 0x22, 0x7F, 0x22, 0x1C}, // [20] Ф
    {0x63, 0x14, 0x08, 0x14, 0x63}, // [21] Х (X)
    {0x7F, 0x40, 0x40, 0x40, 0xFF}, // [22] Ц
    {0x07, 0x08, 0x08, 0x08, 0x7F}, // [23] Ч
    {0x7F, 0x40, 0x7F, 0x40, 0x7F}, // [24] Ш
    {0x7F, 0x40, 0x7F, 0x40, 0xFF}, // [25] Щ
    {0x01, 0x7F, 0x48, 0x48, 0x30}, // [26] Ъ
    {0x7F, 0x48, 0x48, 0x30, 0x7F}, // [27] Ы
    {0x7F, 0x48, 0x48, 0x48, 0x30}, // [28] Ь
    {0x46, 0x29, 0x19, 0x09, 0x7F}, // [29] Э
    {0x7C, 0x02, 0x7F, 0x02, 0x7C}, // [30] Ю
    {0x46, 0x29, 0x19, 0x29, 0x46}, // [31] Я
    
    // а-я (lowercase, 0xE0-0xFF)
    {0x20, 0x54, 0x54, 0x54, 0x78}, // [32] а (a)
    {0x3C, 0x4A, 0x4A, 0x4A, 0x31}, // [33] б
    {0x7C, 0x54, 0x54, 0x54, 0x28}, // [34] в
    {0x7C, 0x04, 0x04, 0x04, 0x04}, // [35] г
    {0x60, 0x38, 0x24, 0x3C, 0x60}, // [36] д
    {0x38, 0x54, 0x54, 0x54, 0x18}, // [37] е (e)
    {0x44, 0x28, 0x38, 0x28, 0x44}, // [38] ж
    {0x44, 0x28, 0x18, 0x08, 0x7C}, // [39] з
    {0x7C, 0x20, 0x10, 0x08, 0x7C}, // [40] и
    {0x7C, 0x20, 0x10, 0x0A, 0x7C}, // [41] й
    {0x7C, 0x10, 0x28, 0x44, 0x00}, // [42] к
    {0x60, 0x30, 0x1C, 0x04, 0x7C}, // [43] л
    {0x7C, 0x08, 0x10, 0x08, 0x7C}, // [44] м
    {0x7C, 0x10, 0x10, 0x10, 0x7C}, // [45] н
    {0x38, 0x44, 0x44, 0x44, 0x38}, // [46] о (o)
    {0x7C, 0x04, 0x04, 0x04, 0x7C}, // [47] п
    {0x7C, 0x14, 0x14, 0x14, 0x08}, // [48] р
    {0x38, 0x44, 0x44, 0x44, 0x00}, // [49] с
    {0x04, 0x04, 0x7C, 0x04, 0x04}, // [50] т
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, // [51] у
    {0x18, 0x24, 0x7E, 0x24, 0x18}, // [52] ф
    {0x44, 0x28, 0x10, 0x28, 0x44}, // [53] х
    {0x7C, 0x40, 0x40, 0x40, 0xFC}, // [54] ц
    {0x0C, 0x10, 0x10, 0x10, 0x7C}, // [55] ч
    {0x7C, 0x40, 0x7C, 0x40, 0x7C}, // [56] ш
    {0x7C, 0x40, 0x7C, 0x40, 0xFC}, // [57] щ
    {0x04, 0x7C, 0x50, 0x50, 0x20}, // [58] ъ
    {0x7C, 0x50, 0x50, 0x20, 0x7C}, // [59] ы
    {0x7C, 0x50, 0x50, 0x50, 0x20}, // [60] ь
    {0x44, 0x28, 0x18, 0x28, 0x44}, // [61] э
    {0x78, 0x04, 0x7C, 0x04, 0x78}, // [62] ю
    {0x48, 0x54, 0x34, 0x14, 0x7C}, // [63] я
    
    // Ё and ё (special positions in Windows-1251: 0xA8, 0xB8)
    {0x77, 0x08, 0x7F, 0x08, 0x77}, // [64] Ё (0xA8)
    {0x6C, 0x10, 0x7C, 0x10, 0x6C}, // [65] ё (0xB8)
};

// Emoji font 5x7 - common emojis (UTF-8 multi-byte)
static const uint8_t font5x7_emoji[][5] = {
    {0x1E, 0x21, 0x25, 0x21, 0x1E}, // 😊 U+1F60A (0xF0 0x9F 0x98 0x8A)
    {0x2E, 0x11, 0x15, 0x11, 0x2E}, // 😢 U+1F622 (0xF0 0x9F 0x98 0xA2)
    {0x08, 0x1C, 0x3F, 0x1C, 0x08}, // 👍 U+1F44D (0xF0 0x9F 0x91 0x8D)
    {0x06, 0x0F, 0x1E, 0x0F, 0x06}, // ❤ U+2764 (0xE2 0x9D 0xA4)
    {0x08, 0x10, 0x08, 0x04, 0x02}, // ✓ U+2713 (0xE2 0x9C 0x93)
    {0x11, 0x0A, 0x04, 0x0A, 0x11}, // ✗ U+2717 (0xE2 0x9C 0x97)
};

// UTF-8 decoder: decode next character from string
// Returns: unicode codepoint, advances pointer
static uint32_t utf8_decode(const char** str) {
    const uint8_t* s = (const uint8_t*)*str;
    uint32_t codepoint = 0;
    
    if (!s || !*s) return 0;
    
    if ((s[0] & 0x80) == 0) {
        // 1-byte (ASCII): 0xxxxxxx
        codepoint = s[0];
        *str += 1;
    }
    else if ((s[0] & 0xE0) == 0xC0) {
        // 2-byte: 110xxxxx 10xxxxxx
        if (s[1]) {
            codepoint = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
            *str += 2;
        }
    }
    else if ((s[0] & 0xF0) == 0xE0) {
        // 3-byte: 1110xxxx 10xxxxxx 10xxxxxx
        if (s[1] && s[2]) {
            codepoint = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
            *str += 3;
        }
    }
    else if ((s[0] & 0xF8) == 0xF0) {
        // 4-byte: 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx
        if (s[1] && s[2] && s[3]) {
            codepoint = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | 
                        ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
            *str += 4;
        }
    }
    else {
        // Invalid UTF-8, skip byte
        *str += 1;
    }
    
    return codepoint;
}

// Map unicode codepoint to font glyph
static const uint8_t* get_glyph_for_codepoint(uint32_t codepoint) {
    // ASCII (U+0020 - U+007E)
    if (codepoint >= 0x20 && codepoint <= 0x7E) {
        return font5x7[codepoint - 0x20];
    }
    
    // Cyrillic (U+0400 - U+04FF)
    if (codepoint == 0x0401) return font5x7_cyrillic[64];  // Ё
    if (codepoint == 0x0451) return font5x7_cyrillic[65];  // ё
    if (codepoint >= 0x0410 && codepoint <= 0x042F) {
        return font5x7_cyrillic[codepoint - 0x0410];  // А-Я
    }
    if (codepoint >= 0x0430 && codepoint <= 0x044F) {
        return font5x7_cyrillic[32 + (codepoint - 0x0430)];  // а-я
    }
    
    // Emoji
    switch (codepoint) {
        case 0x1F60A: return font5x7_emoji[0];  // 😊
        case 0x1F622: return font5x7_emoji[1];  // 😢
        case 0x1F44D: return font5x7_emoji[2];  // 👍
        case 0x2764:  return font5x7_emoji[3];  // ❤
        case 0x2713:  return font5x7_emoji[4];  // ✓
        case 0x2717:  return font5x7_emoji[5];  // ✗
    }
    
    return NULL;  // Unknown character
}

static esp_lcd_panel_handle_t s_panel;
static uint16_t* s_fb;
static char g_status[24] = "BOOT";
static char g_subtitle[4096] = "";
static char g_input[128] = "";
static bool g_dirty = true;
static bool g_shift = false;
static bool g_test_pattern = false;
static bool g_nav_enabled = true;
static bool g_subtitle_auto = true;
static size_t g_subtitle_scroll = 0;
static ui_state_t g_state = UI_STATE_READY;
static uint8_t g_audio_level = 0;
static uint8_t g_last_audio_level = 0;
static bool g_audio_dirty = false;
static uint32_t g_last_anim_ms = 0;
static uint8_t g_anim_frame = 0;
static SemaphoreHandle_t s_ui_mutex;
static TaskHandle_t s_ui_task;
static bool s_ui_ready;
static char* s_line_buf = NULL;

// Virtual key injection for remote control
static ui_event_t s_injected_event = {UI_EVENT_NONE, 0};
static bool s_has_injected = false;

static bool map_nav_key(uint8_t row, uint8_t col, ui_event_t* ev) {
    if (!ev) return false;
    if (row == 2 && col == 11) {
        ev->type = UI_EVENT_UP;
        return true;
    }
    if (row == 3 && col == 11) {
        ev->type = UI_EVENT_DOWN;
        return true;
    }
    if (row == 3 && col == 10) {
        ev->type = UI_EVENT_LEFT;
        return true;
    }
    if (row == 3 && col == 12) {
        ev->type = UI_EVENT_RIGHT;
        return true;
    }
    return false;
}

static void fb_clear(uint16_t color) {
    if (!s_fb) return;
    for (int i = 0; i < UI_WIDTH * UI_HEIGHT; ++i) {
        s_fb[i] = color;
    }
}

static void fb_set_pixel(int x, int y, uint16_t color) {
    if (x < 0 || y < 0 || x >= UI_WIDTH || y >= UI_HEIGHT) {
        return;
    }
    s_fb[y * UI_WIDTH + x] = color;
}

static void fb_fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (!s_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > UI_WIDTH) { w = UI_WIDTH - x; }
    if (y + h > UI_HEIGHT) { h = UI_HEIGHT - y; }
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; ++yy) {
        uint16_t* row = &s_fb[yy * UI_WIDTH + x];
        for (int xx = 0; xx < w; ++xx) {
            row[xx] = color;
        }
    }
}

static void fb_draw_rect(int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    fb_fill_rect(x, y, w, 1, color);
    fb_fill_rect(x, y + h - 1, w, 1, color);
    fb_fill_rect(x, y, 1, h, color);
    fb_fill_rect(x + w - 1, y, 1, h, color);
}

// Draw single UTF-8 character
// Returns: width in pixels consumed
static int draw_char_utf8(int x, int y, const char** str, uint16_t color, int scale) {
    uint32_t codepoint = utf8_decode(str);
    const uint8_t* glyph = get_glyph_for_codepoint(codepoint);
    
    if (!glyph) {
        return 0;  // Unknown character
    }
    
    // Draw the glyph
    for (int col = 0; col < 5; ++col) {
        uint8_t line = glyph[col];
        for (int row = 0; row < 7; ++row) {
            if (line & (1 << row)) {
                for (int sx = 0; sx < scale; ++sx) {
                    for (int sy = 0; sy < scale; ++sy) {
                        fb_set_pixel(x + col * scale + sx, y + row * scale + sy, color);
                    }
                }
            }
        }
    }
    
    return (5 + 1) * scale;  // 5 pixels + 1 space
}

// Legacy function - kept for compatibility, uses UTF-8 internally
static void draw_char(int x, int y, char c, uint16_t color, int scale) {
    // Create temporary string for single char
    char str[2] = {c, '\0'};
    const char* p = str;
    draw_char_utf8(x, y, &p, color, scale);
}

static int text_width(const char* text, int scale) {
    int width = 0;
    const char* p = text;
    
    while (*p) {
        if (*p == '\n') {
            break;
        }
        // Decode UTF-8 character
        const char* start = p;
        utf8_decode(&p);
        
        // Each character is 6 pixels wide (5 + 1 space)
        width += 6 * scale;
    }
    
    return width;
}

static void draw_text(int x, int y, const char* text, uint16_t color, int scale, int max_w, int max_h) {
    int cursor_x = x;
    int cursor_y = y;
    int line_h = 8 * scale;
    const char* p = text;
    
    while (*p) {
        if (*p == '\n') {
            cursor_y += line_h;
            cursor_x = x;
            if (cursor_y + line_h > y + max_h) {
                return;
            }
            p++;
            continue;
        }
        
        int char_w = 6 * scale;
        if (cursor_x + char_w > x + max_w) {
            cursor_y += line_h;
            cursor_x = x;
            if (cursor_y + line_h > y + max_h) {
                return;
            }
        }
        
        // Draw UTF-8 character
        draw_char_utf8(cursor_x, cursor_y, &p, color, scale);
        cursor_x += char_w;
    }
}

static uint32_t ui_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void subtitle_layout(int* body_y, int* body_h, int* line_h, size_t* max_chars, size_t* max_lines) {
    int local_line_h = 8;
    int local_body_y = UI_STATUS_BAR_HEIGHT + UI_MARGIN;
    int local_body_h = UI_HEIGHT - UI_STATUS_BAR_HEIGHT - UI_FOOTER_HEIGHT - (2 * UI_MARGIN);
    size_t local_max_chars = (UI_WIDTH - (2 * UI_MARGIN)) / 6;
    if (local_max_chars > UI_SUBTITLE_LINE_MAX) {
        local_max_chars = UI_SUBTITLE_LINE_MAX;
    }
    if (local_max_chars < 8) {
        local_max_chars = 8;
    }
    size_t local_max_lines = 0;
    if (local_body_h > 0) {
        local_max_lines = (size_t)(local_body_h / local_line_h);
    }
    if (local_max_lines > UI_SUBTITLE_MAX_LINES) {
        local_max_lines = UI_SUBTITLE_MAX_LINES;
    }
    if (body_y) {
        *body_y = local_body_y;
    }
    if (body_h) {
        *body_h = local_body_h;
    }
    if (line_h) {
        *line_h = local_line_h;
    }
    if (max_chars) {
        *max_chars = local_max_chars;
    }
    if (max_lines) {
        *max_lines = local_max_lines;
    }
}

static uint32_t ui_anim_interval_ms(ui_state_t state) {
    switch (state) {
        case UI_STATE_THINKING:
            return 120;
        case UI_STATE_SPEAKING:
            return 50;
        case UI_STATE_LISTENING:
            return 50;
        case UI_STATE_READY:
        default:
            return 300;
    }
}

static uint8_t ui_anim_frame_count(ui_state_t state) {
    switch (state) {
        case UI_STATE_THINKING:
            return 8;
        case UI_STATE_SPEAKING:
            return 6;
        case UI_STATE_LISTENING:
            return 4;
        case UI_STATE_READY:
        default:
            return 4;
    }
}

static void wrap_text_lines(const char* text,
                            char* lines,
                            size_t max_lines,
                            size_t line_len,
                            size_t* out_line_count) {
    size_t line_count = 0;
    size_t cur_len = 0;
    char* line = lines;

    if (!text || !lines || max_lines == 0 || line_len == 0) {
        if (out_line_count) {
            *out_line_count = 0;
        }
        return;
    }

    for (size_t i = 0; text[i] != '\0' && line_count < max_lines;) {
        char c = text[i];
        if (c == '\n') {
            line[cur_len] = '\0';
            line_count++;
            line = lines + (line_count * (line_len + 1));
            cur_len = 0;
            i++;
            continue;
        }

        while (text[i] == ' ') {
            i++;
        }
        if (text[i] == '\0') {
            break;
        }

        char word[64];
        size_t wlen = 0;
        while (text[i] != '\0' && text[i] != ' ' && text[i] != '\n') {
            if (wlen + 1 < sizeof(word)) {
                word[wlen++] = text[i];
            }
            i++;
        }
        word[wlen] = '\0';
        if (wlen == 0) {
            continue;
        }

        size_t remaining = wlen;
        size_t wpos = 0;
        while (remaining > 0 && line_count < max_lines) {
            size_t chunk = remaining;
            if (chunk > line_len) {
                chunk = line_len;
            }
            if (cur_len == 0 && chunk < remaining && chunk < line_len) {
                chunk = line_len;
            }
            if (cur_len == 0 && chunk <= line_len) {
                memcpy(line, word + wpos, chunk);
                cur_len = chunk;
                wpos += chunk;
                remaining -= chunk;
            } else if (cur_len + 1 + chunk <= line_len) {
                line[cur_len++] = ' ';
                memcpy(line + cur_len, word + wpos, chunk);
                cur_len += chunk;
                wpos += chunk;
                remaining -= chunk;
            } else {
                line[cur_len] = '\0';
                line_count++;
                line = lines + (line_count * (line_len + 1));
                cur_len = 0;
            }
        }
    }

    if (cur_len > 0 && line_count < max_lines) {
        line[cur_len] = '\0';
        line_count++;
    }
    if (out_line_count) {
        *out_line_count = line_count;
    }
}

static void draw_indicator_area(ui_state_t state, uint8_t frame, uint8_t level) {
    int x = UI_WIDTH - UI_INDICATOR_W - UI_MARGIN;
    int y = (UI_STATUS_BAR_HEIGHT - UI_INDICATOR_H) / 2;
    if (y < 0) {
        y = 0;
    }
    fb_fill_rect(x, y, UI_INDICATOR_W, UI_INDICATOR_H, COLOR_STATUS_BG);

    int cx = x + UI_INDICATOR_W / 2;
    int cy = y + UI_INDICATOR_H / 2;

    if (state == UI_STATE_THINKING) {
        static const int8_t offsets[8][2] = {
            {0, -5}, {4, -4}, {6, 0}, {4, 4},
            {0, 5}, {-4, 4}, {-6, 0}, {-4, -4},
        };
        uint8_t idx = frame % 8;
        int dx = offsets[idx][0];
        int dy = offsets[idx][1];
        fb_fill_rect(cx + dx - 1, cy + dy - 1, 3, 3, COLOR_STATUS_TEXT);
    } else if (state == UI_STATE_SPEAKING || state == UI_STATE_LISTENING) {
        uint16_t bar_color = (state == UI_STATE_LISTENING) ? COLOR_CYAN : COLOR_STATUS_TEXT;
        int bars = 4;
        int bar_w = (UI_INDICATOR_W - 6) / bars;
        int max_h = UI_INDICATOR_H - 4;
        int base = (level * max_h) / 255;
        for (int i = 0; i < bars; ++i) {
            int wobble = ((frame + i) % 2) ? 2 : 0;
            int h = base - (i * 2) + wobble;
            if (h < 1) h = 1;
            if (h > max_h) h = max_h;
            int bx = x + 2 + i * bar_w;
            int by = y + UI_INDICATOR_H - 2 - h;
            fb_fill_rect(bx, by, bar_w - 2, h, bar_color);
        }
    } else {
        int size = 2 + (frame % 3);
        fb_fill_rect(cx - size, cy - size, size * 2, size * 2, COLOR_STATUS_TEXT);
    }
}

static void ui_draw_test_pattern(void) {
    fb_clear(COLOR_BG);

    uint16_t bars[] = {COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_YELLOW, COLOR_CYAN, COLOR_MAGENTA, COLOR_TEXT};
    int bar_count = (int)(sizeof(bars) / sizeof(bars[0]));
    int bar_w = UI_WIDTH / bar_count;
    int bar_h = UI_HEIGHT / 2;
    for (int i = 0; i < bar_count; ++i) {
        int x = i * bar_w;
        int w = (i == bar_count - 1) ? (UI_WIDTH - x) : bar_w;
        fb_fill_rect(x, 0, w, bar_h, bars[i]);
    }

    uint16_t grays[] = {COLOR_BG, 0x4208, COLOR_GRAY, 0xC618, COLOR_TEXT};
    int gray_count = (int)(sizeof(grays) / sizeof(grays[0]));
    int gray_w = UI_WIDTH / gray_count;
    for (int i = 0; i < gray_count; ++i) {
        int x = i * gray_w;
        int w = (i == gray_count - 1) ? (UI_WIDTH - x) : gray_w;
        fb_fill_rect(x, bar_h, w, UI_HEIGHT - bar_h, grays[i]);
    }

    fb_draw_rect(0, 0, UI_WIDTH, UI_HEIGHT, COLOR_TEXT);
    fb_fill_rect(UI_WIDTH / 2, 0, 1, UI_HEIGHT, COLOR_TEXT);
    fb_fill_rect(0, UI_HEIGHT / 2, UI_WIDTH, 1, COLOR_TEXT);

    draw_text(UI_MARGIN, 2, "LCD TEST", COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), 12);
    draw_text(UI_MARGIN, UI_HEIGHT - 10, "BACKSPACE to exit", COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), 12);
    draw_text(2, 2 + 12, "TL", COLOR_TEXT, 1, 24, 12);
    draw_text(UI_WIDTH - 20, 2 + 12, "TR", COLOR_TEXT, 1, 24, 12);
    draw_text(2, UI_HEIGHT - 22, "BL", COLOR_TEXT, 1, 24, 12);
    draw_text(UI_WIDTH - 20, UI_HEIGHT - 22, "BR", COLOR_TEXT, 1, 24, 12);
}

static void ui_task(void* arg) {
    (void)arg;
    ESP_LOGI("ui", "ui_task loop start");
    while (1) {
        if (s_ui_ready) {
            ui_flush();
        }
        vTaskDelay(pdMS_TO_TICKS(UI_FRAME_PERIOD_MS));
    }
}

static void ui_render(void) {
    if (!s_panel || !s_fb) return;
    if (g_test_pattern) {
        ui_draw_test_pattern();
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
        g_dirty = false;
        return;
    }

    fb_clear(COLOR_BG);

    fb_fill_rect(0, 0, UI_WIDTH, UI_STATUS_BAR_HEIGHT, COLOR_STATUS_BG);
    int status_w = text_width(g_status, 2);
    int status_area_w = UI_WIDTH - (2 * UI_MARGIN) - UI_INDICATOR_W - UI_MARGIN;
    if (status_area_w < 40) {
        status_area_w = UI_WIDTH - (2 * UI_MARGIN);
    }
    int status_x = UI_MARGIN + (status_area_w - status_w) / 2;
    if (status_x < UI_MARGIN) status_x = UI_MARGIN;
    draw_text(status_x, 2, g_status, COLOR_STATUS_TEXT, 2, status_area_w, UI_STATUS_BAR_HEIGHT);
    draw_indicator_area(g_state, g_anim_frame, g_audio_level);

    int body_y = 0;
    int body_h = 0;
    int line_h = 0;
    size_t max_chars = 0;
    size_t max_lines = 0;
    subtitle_layout(&body_y, &body_h, &line_h, &max_chars, &max_lines);
    if (body_h > 0 && g_subtitle[0] && s_line_buf) {
        memset(s_line_buf, 0, UI_LINE_BUF_SIZE);
        size_t line_count = 0;
        wrap_text_lines(g_subtitle, s_line_buf, UI_SUBTITLE_MAX_LINES, max_chars, &line_count);
        size_t start = 0;
        if (line_count > max_lines && max_lines > 0) {
            size_t max_start = line_count - max_lines;
            if (g_subtitle_auto) {
                start = max_start;
            } else {
                start = g_subtitle_scroll;
                if (start > max_start) {
                    start = max_start;
                }
            }
            g_subtitle_scroll = start;
            if (start == max_start) {
                g_subtitle_auto = true;
            }
        }
        for (size_t i = 0; i + start < line_count && i < max_lines; ++i) {
            char* line = s_line_buf + ((start + i) * (max_chars + 1));
            draw_text(UI_MARGIN, body_y + (int)i * line_h, line, COLOR_TEXT, 1,
                      UI_WIDTH - (2 * UI_MARGIN), line_h);
        }
    }

    int footer_y = UI_HEIGHT - UI_FOOTER_HEIGHT;
    fb_fill_rect(0, footer_y - 2, UI_WIDTH, UI_FOOTER_HEIGHT + 2, COLOR_BG);
    if (g_input[0]) {
        draw_text(UI_MARGIN, footer_y, g_input, COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), UI_FOOTER_HEIGHT);
    }

    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
    g_dirty = false;
}

static esp_err_t tca8418_write(uint8_t reg, uint8_t val) {
    return i2c_bus_write_reg(APP_KB_I2C_ADDR, reg, val);
}

static esp_err_t tca8418_read(uint8_t reg, uint8_t* out, size_t len) {
    return i2c_bus_read_reg(APP_KB_I2C_ADDR, reg, out, len);
}

static void tca8418_init(void) {
    tca8418_write(0x23, 0x00);
    tca8418_write(0x24, 0x00);
    tca8418_write(0x25, 0x00);
    tca8418_write(0x20, 0xFF);
    tca8418_write(0x21, 0xFF);
    tca8418_write(0x22, 0xFF);
    tca8418_write(0x26, 0x00);
    tca8418_write(0x27, 0x00);
    tca8418_write(0x28, 0x00);
    tca8418_write(0x1A, 0xFF);
    tca8418_write(0x1B, 0xFF);
    tca8418_write(0x1C, 0xFF);
    tca8418_write(0x1D, 0x7F);
    tca8418_write(0x1E, 0xFF);
    tca8418_write(0x1F, 0x00);
    tca8418_write(0x02, 0x03);
}

static uint8_t tca8418_available(void) {
    uint8_t val = 0;
    tca8418_read(0x03, &val, 1);
    return val & 0x0F;
}

static uint8_t tca8418_get_event(void) {
    uint8_t val = 0;
    tca8418_read(0x04, &val, 1);
    return val;
}

static void raw_event_to_key(uint8_t event, uint8_t* out_row, uint8_t* out_col, bool* pressed) {
    *pressed = ((event & 0x80) == 0);
    uint8_t code = (event & 0x7F);
    if (code == 0) {
        *out_row = 0xFF;
        *out_col = 0xFF;
        return;
    }
    code -= 1;
    uint8_t raw_row = code / 10;
    uint8_t raw_col = code % 10;
    uint8_t col = raw_row * 2;
    if (raw_col > 3) {
        col++;
    }
    uint8_t row = (raw_col + 4) % 4;
    *out_row = row;
    *out_col = col;
}

static char key_to_char(uint8_t row, uint8_t col, bool shift) {
    if (row >= 4 || col >= 14) {
        return 0;
    }
    key_value_t kv = key_value_map[row][col];
    return shift ? kv.value_second : kv.value_first;
}

static void display_init(void) {
    ESP_LOGI("ui", "display init start");
    gpio_set_direction(APP_LCD_BL, GPIO_MODE_OUTPUT);
    gpio_set_level(APP_LCD_BL, 1);

    spi_bus_config_t buscfg = {
        .sclk_io_num = APP_LCD_SCLK,
        .mosi_io_num = APP_LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = UI_WIDTH * UI_HEIGHT * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(APP_LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = APP_LCD_DC,
        .cs_gpio_num = APP_LCD_CS,
        .pclk_hz = 40000000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)APP_LCD_HOST, &io_config, &io_handle));

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = APP_LCD_RST,
        .color_space = ESP_LCD_COLOR_SPACE_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    esp_lcd_panel_invert_color(s_panel, true);
    int gap_x = APP_LCD_OFFSET_X;
    int gap_y = APP_LCD_OFFSET_Y;
#if APP_LCD_SWAP_XY
    int tmp = gap_x;
    gap_x = gap_y;
    gap_y = tmp;
#endif
    esp_lcd_panel_set_gap(s_panel, gap_x, gap_y);
    esp_lcd_panel_swap_xy(s_panel, APP_LCD_SWAP_XY);
    esp_lcd_panel_mirror(s_panel, APP_LCD_MIRROR_X, APP_LCD_MIRROR_Y);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_fb = heap_caps_malloc(UI_WIDTH * UI_HEIGHT * sizeof(uint16_t), MALLOC_CAP_DMA);
    if (s_fb) {
        fb_clear(COLOR_BG);
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
    }
    ESP_LOGI("ui", "display init done");
}

void ui_init(void) {
    ESP_ERROR_CHECK(i2c_bus_init());
    tca8418_init();
    ESP_LOGI("ui", "keyboard init done");
    display_init();
    g_state = UI_STATE_READY;
    if (!s_line_buf) {
        s_line_buf = heap_caps_malloc(UI_LINE_BUF_SIZE, MALLOC_CAP_8BIT);
        if (!s_line_buf) {
            ESP_LOGE("ui", "Failed to allocate line buffer");
        }
    }
    if (!s_ui_mutex) {
        s_ui_mutex = xSemaphoreCreateMutex();
    }
    ESP_LOGI("ui", "first render start");
    ui_render();
    s_ui_ready = true;
    ESP_LOGI("ui", "first render done");
    if (!s_ui_task) {
        if (xTaskCreate(ui_task, "ui_task", 8192, NULL, 3, &s_ui_task) != pdPASS) {
            ESP_LOGW("ui", "ui_task create failed");
        } else {
            ESP_LOGI("ui", "ui_task started");
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

void ui_set_status(const char* status) {
    if (!status) return;
    strncpy(g_status, status, sizeof(g_status) - 1);
    g_status[sizeof(g_status) - 1] = 0;
    g_dirty = true;
}

void ui_set_state(ui_state_t state) {
    g_state = state;
    g_anim_frame = 0;
    g_last_anim_ms = 0;
    if (state != UI_STATE_SPEAKING && state != UI_STATE_LISTENING) {
        g_audio_level = 0;
        g_audio_dirty = false;
    }
    g_dirty = true;
}

void ui_set_subtitle(const char* subtitle) {
    if (!subtitle) {
        g_subtitle[0] = 0;
    } else {
        strncpy(g_subtitle, subtitle, sizeof(g_subtitle) - 1);
        g_subtitle[sizeof(g_subtitle) - 1] = 0;
    }
    g_subtitle_auto = true;
    g_dirty = true;
}

void ui_append_subtitle(const char* text) {
    if (!text || text[0] == '\0') {
        return;
    }
    size_t len = strlen(g_subtitle);
    if (len + 1 >= sizeof(g_subtitle)) {
        return;
    }
    if (len > 0 && g_subtitle[len - 1] != ' ' && g_subtitle[len - 1] != '\n') {
        g_subtitle[len++] = ' ';
        g_subtitle[len] = '\0';
    }
    strlcat(g_subtitle, text, sizeof(g_subtitle));
    g_subtitle_auto = true;
    g_dirty = true;
}

void ui_scroll_subtitle(int delta_lines) {
    if (!g_subtitle[0] || delta_lines == 0 || !s_line_buf) {
        return;
    }
    size_t max_chars = 0;
    size_t max_lines = 0;
    subtitle_layout(NULL, NULL, NULL, &max_chars, &max_lines);
    if (max_lines == 0) {
        return;
    }
    memset(s_line_buf, 0, UI_LINE_BUF_SIZE);
    size_t line_count = 0;
    wrap_text_lines(g_subtitle, s_line_buf, UI_SUBTITLE_MAX_LINES, max_chars, &line_count);
    if (line_count <= max_lines) {
        g_subtitle_scroll = 0;
        g_subtitle_auto = true;
        g_dirty = true;
        return;
    }
    size_t max_start = line_count - max_lines;
    size_t start = g_subtitle_auto ? max_start : g_subtitle_scroll;
    int64_t next = (int64_t)start + delta_lines;
    if (next < 0) {
        next = 0;
    } else if ((size_t)next > max_start) {
        next = (int64_t)max_start;
    }
    g_subtitle_scroll = (size_t)next;
    g_subtitle_auto = (g_subtitle_scroll == max_start);
    g_dirty = true;
}

void ui_subtitle_scroll_to_bottom(void) {
    g_subtitle_auto = true;
    g_dirty = true;
}

void ui_set_input(const char* input) {
    if (!input) {
        g_input[0] = '\0';
    } else {
        strncpy(g_input, input, sizeof(g_input) - 1);
        g_input[sizeof(g_input) - 1] = '\0';
    }
    g_dirty = true;
}

void ui_set_audio_level(uint8_t level) {
    g_audio_level = level;
    g_audio_dirty = true;
}

void ui_set_test_pattern(bool enable) {
    g_test_pattern = enable;
    g_dirty = true;
}

void ui_set_nav_enabled(bool enabled) {
    g_nav_enabled = enabled;
}

void ui_flush(void) {
    if (s_ui_mutex) {
        if (xSemaphoreTake(s_ui_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
            return;
        }
    }
    uint32_t now_ms = ui_now_ms();
    bool anim_tick = false;
    uint32_t interval = ui_anim_interval_ms(g_state);
    if (interval > 0) {
        if (g_last_anim_ms == 0 || (now_ms - g_last_anim_ms) >= interval) {
            g_last_anim_ms = now_ms;
            g_anim_frame = (uint8_t)((g_anim_frame + 1) % ui_anim_frame_count(g_state));
            anim_tick = true;
        }
    }
    if (g_audio_dirty && (g_state == UI_STATE_SPEAKING || g_state == UI_STATE_LISTENING)) {
        if (g_last_anim_ms == 0 || (now_ms - g_last_anim_ms) >= interval) {
            g_last_anim_ms = now_ms;
            g_audio_dirty = false;
            anim_tick = true;
        }
    }
    if ((g_state == UI_STATE_SPEAKING || g_state == UI_STATE_LISTENING) &&
        g_audio_level != g_last_audio_level) {
        g_last_audio_level = g_audio_level;
        anim_tick = true;
    }
    if (g_dirty || anim_tick) {
        ui_render();
    }
    if (s_ui_mutex) {
        xSemaphoreGive(s_ui_mutex);
    }
}

bool ui_poll_event(ui_event_t* ev) {
    if (!ev) return false;
    ev->type = UI_EVENT_NONE;
    ev->ch = 0;

    // Check for injected (virtual) events first
    if (s_has_injected) {
        *ev = s_injected_event;
        s_has_injected = false;
        s_injected_event.type = UI_EVENT_NONE;
        s_injected_event.ch = 0;
        if (ev->type != UI_EVENT_NONE) {
            ui_flush();
            return true;
        }
    }

    while (tca8418_available()) {
        uint8_t event = tca8418_get_event();
        uint8_t row = 0;
        uint8_t col = 0;
        bool pressed = false;
        raw_event_to_key(event, &row, &col, &pressed);
        if (row == 0xFF || col == 0xFF) {
            continue;
        }
        char key = key_to_char(row, col, g_shift);

        if (key == KEY_LEFT_SHIFT) {
            g_shift = pressed;
            continue;
        }
        if (!pressed) {
            continue;
        }

        if (g_nav_enabled) {
            if (map_nav_key(row, col, ev)) {
                break;
            }
        }

        if (key == KEY_ENTER) {
            ev->type = UI_EVENT_ENTER;
            break;
        }
        if (key == KEY_BACKSPACE) {
            ev->type = UI_EVENT_BACKSPACE;
            break;
        }
        if (key == KEY_TAB) {
            ev->type = UI_EVENT_TAB;
            break;
        }
        if (key >= 32 && key < 127) {
            ev->type = UI_EVENT_CHAR;
            ev->ch = key;
            break;
        }
    }

    tca8418_write(0x02, 0x03);
    ui_flush();
    return ev->type != UI_EVENT_NONE;
}

const char* ui_get_status(void) {
    return g_status;
}

const char* ui_get_subtitle(void) {
    return g_subtitle;
}

const char* ui_get_input(void) {
    return g_input;
}

ui_state_t ui_get_state(void) {
    return g_state;
}

void ui_get_framebuffer(uint16_t** fb, int* width, int* height) {
    if (fb) *fb = s_fb;
    if (width) *width = UI_WIDTH;
    if (height) *height = UI_HEIGHT;
}

void ui_inject_key(ui_event_type_t type, char ch) {
    s_injected_event.type = type;
    s_injected_event.ch = ch;
    s_has_injected = true;
}

bool ui_poll_injected(ui_event_t* ev) {
    if (!ev || !s_has_injected) return false;
    *ev = s_injected_event;
    s_has_injected = false;
    s_injected_event.type = UI_EVENT_NONE;
    s_injected_event.ch = 0;
    return true;
}
