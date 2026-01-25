/**
 * Device Control Protocol Implementation
 *
 * Handles remote control commands via USB Serial (stdin/stdout).
 * Uses non-blocking reads to check for incoming commands.
 */

#include "device_ctrl.h"
#include "ui.h"
#include "app_config.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static const char* TAG = "devctrl";

#define CMD_BUF_SIZE 128
#define CTRL_TASK_STACK 4096
#define CTRL_TASK_PRIO 2

// Virtual button state
typedef struct {
    const char* name;
    bool pressed;
    int64_t release_at_us;  // 0 = manual release, >0 = auto-release time
} virtual_button_t;

static virtual_button_t s_buttons[] = {
    {"GO", false, 0},      // Enter/action button
    {"FN", false, 0},      // Function key
    {"OPT", false, 0},     // Option key
    {"UP", false, 0},
    {"DOWN", false, 0},
    {"LEFT", false, 0},
    {"RIGHT", false, 0},
    {"BACK", false, 0},    // Backspace
    {"TAB", false, 0},
};
#define NUM_BUTTONS (sizeof(s_buttons) / sizeof(s_buttons[0]))

static TaskHandle_t s_ctrl_task = NULL;
static char s_cmd_buf[CMD_BUF_SIZE];
static size_t s_cmd_len = 0;
static bool s_initialized = false;

// Map button name to index
static int button_index(const char* name) {
    for (int i = 0; i < NUM_BUTTONS; i++) {
        if (strcasecmp(s_buttons[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

// State to JSON string
static const char* state_name(ui_state_t s) {
    switch (s) {
        case UI_STATE_READY: return "ready";
        case UI_STATE_LISTENING: return "listening";
        case UI_STATE_THINKING: return "thinking";
        case UI_STATE_SPEAKING: return "speaking";
        default: return "unknown";
    }
}

// Send response over USB serial
static void send_response(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    if (len > 0) {
        usb_serial_jtag_write_bytes((const uint8_t*)buf, len, pdMS_TO_TICKS(100));
    }
}

// Send binary data
static void send_binary(const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 512) chunk = 512;
        int written = usb_serial_jtag_write_bytes(data + sent, chunk, pdMS_TO_TICKS(100));
        if (written > 0) {
            sent += written;
        } else {
            break;
        }
    }
}

// JSON escape string (minimal, for simple strings)
static void json_escape(char* dst, size_t dst_size, const char* src) {
    size_t di = 0;
    for (size_t si = 0; src[si] && di + 2 < dst_size; si++) {
        char c = src[si];
        if (c == '"' || c == '\\') {
            dst[di++] = '\\';
            dst[di++] = c;
        } else if (c == '\n') {
            dst[di++] = '\\';
            dst[di++] = 'n';
        } else if (c == '\r') {
            dst[di++] = '\\';
            dst[di++] = 'r';
        } else if (c == '\t') {
            dst[di++] = '\\';
            dst[di++] = 't';
        } else if ((unsigned char)c >= 32) {
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
}

// Handle STATE? command
static void cmd_state(void) {
    char status_esc[64];
    char subtitle_esc[256];
    char input_esc[256];

    json_escape(status_esc, sizeof(status_esc), ui_get_status());

    const char* sub = ui_get_subtitle();
    // Truncate subtitle for JSON (avoid huge responses)
    char sub_trunc[200];
    strncpy(sub_trunc, sub, sizeof(sub_trunc) - 1);
    sub_trunc[sizeof(sub_trunc) - 1] = '\0';
    json_escape(subtitle_esc, sizeof(subtitle_esc), sub_trunc);

    json_escape(input_esc, sizeof(input_esc), ui_get_input());

    send_response("STATE {\"mode\":\"%s\",\"status\":\"%s\",\"subtitle\":\"%s\",\"input\":\"%s\"}\n",
                  state_name(ui_get_state()),
                  status_esc,
                  subtitle_esc,
                  input_esc);
}

// Handle SCREENSHOT? command
static void cmd_screenshot(void) {
    uint16_t* fb = NULL;
    int w = 0, h = 0;
    ui_get_framebuffer(&fb, &w, &h);

    if (!fb || w == 0 || h == 0) {
        send_response("ERR no framebuffer\n");
        return;
    }

    size_t len = w * h * sizeof(uint16_t);
    send_response("SHOT %d %d %zu\n", w, h, len);
    send_binary((const uint8_t*)fb, len);
}

// Handle BTN DOWN <name>
static void cmd_btn_down(const char* name) {
    int idx = button_index(name);
    if (idx < 0) {
        send_response("ERR unknown button: %s\n", name);
        return;
    }
    s_buttons[idx].pressed = true;
    s_buttons[idx].release_at_us = 0;

    // Inject key event
    ui_event_type_t type = UI_EVENT_NONE;
    char ch = 0;

    if (strcmp(s_buttons[idx].name, "GO") == 0) type = UI_EVENT_ENTER;
    else if (strcmp(s_buttons[idx].name, "BACK") == 0) type = UI_EVENT_BACKSPACE;
    else if (strcmp(s_buttons[idx].name, "TAB") == 0) type = UI_EVENT_TAB;
    else if (strcmp(s_buttons[idx].name, "UP") == 0) type = UI_EVENT_UP;
    else if (strcmp(s_buttons[idx].name, "DOWN") == 0) type = UI_EVENT_DOWN;
    else if (strcmp(s_buttons[idx].name, "LEFT") == 0) type = UI_EVENT_LEFT;
    else if (strcmp(s_buttons[idx].name, "RIGHT") == 0) type = UI_EVENT_RIGHT;

    if (type != UI_EVENT_NONE) {
        ui_inject_key(type, ch);
    }

    send_response("OK\n");
}

// Handle BTN UP <name>
static void cmd_btn_up(const char* name) {
    int idx = button_index(name);
    if (idx < 0) {
        send_response("ERR unknown button: %s\n", name);
        return;
    }
    s_buttons[idx].pressed = false;
    s_buttons[idx].release_at_us = 0;
    send_response("OK\n");
}

// Handle BTN PRESS <name> [ms]
static void cmd_btn_press(const char* args) {
    char name[16];
    int ms = 100;

    if (sscanf(args, "%15s %d", name, &ms) < 1) {
        send_response("ERR usage: BTN PRESS <name> [ms]\n");
        return;
    }

    int idx = button_index(name);
    if (idx < 0) {
        send_response("ERR unknown button: %s\n", name);
        return;
    }

    s_buttons[idx].pressed = true;
    s_buttons[idx].release_at_us = esp_timer_get_time() + (ms * 1000LL);

    // Inject key event immediately
    ui_event_type_t type = UI_EVENT_NONE;
    if (strcmp(s_buttons[idx].name, "GO") == 0) type = UI_EVENT_ENTER;
    else if (strcmp(s_buttons[idx].name, "BACK") == 0) type = UI_EVENT_BACKSPACE;
    else if (strcmp(s_buttons[idx].name, "TAB") == 0) type = UI_EVENT_TAB;
    else if (strcmp(s_buttons[idx].name, "UP") == 0) type = UI_EVENT_UP;
    else if (strcmp(s_buttons[idx].name, "DOWN") == 0) type = UI_EVENT_DOWN;
    else if (strcmp(s_buttons[idx].name, "LEFT") == 0) type = UI_EVENT_LEFT;
    else if (strcmp(s_buttons[idx].name, "RIGHT") == 0) type = UI_EVENT_RIGHT;

    if (type != UI_EVENT_NONE) {
        ui_inject_key(type, 0);
    }

    send_response("OK\n");
}

// Handle TYPE <char>
static void cmd_type(const char* args) {
    if (!args || args[0] == '\0') {
        send_response("ERR usage: TYPE <char>\n");
        return;
    }
    ui_inject_key(UI_EVENT_CHAR, args[0]);
    send_response("OK\n");
}

// Process a complete command line
static void process_command(char* line) {
    // Trim trailing whitespace
    size_t len = strlen(line);
    while (len > 0 && (line[len-1] == '\r' || line[len-1] == '\n' || line[len-1] == ' ')) {
        line[--len] = '\0';
    }

    if (len == 0) return;

    ESP_LOGD(TAG, "cmd: %s", line);

    if (strcmp(line, "PING") == 0) {
        send_response("PONG\n");
    }
    else if (strcmp(line, "STATE?") == 0) {
        cmd_state();
    }
    else if (strcmp(line, "SCREENSHOT?") == 0) {
        cmd_screenshot();
    }
    else if (strncmp(line, "BTN DOWN ", 9) == 0) {
        cmd_btn_down(line + 9);
    }
    else if (strncmp(line, "BTN UP ", 7) == 0) {
        cmd_btn_up(line + 7);
    }
    else if (strncmp(line, "BTN PRESS ", 10) == 0) {
        cmd_btn_press(line + 10);
    }
    else if (strncmp(line, "TYPE ", 5) == 0) {
        cmd_type(line + 5);
    }
    else {
        send_response("ERR unknown command\n");
    }
}

// Check for auto-release of pressed buttons
static void check_button_releases(void) {
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < NUM_BUTTONS; i++) {
        if (s_buttons[i].pressed && s_buttons[i].release_at_us > 0) {
            if (now >= s_buttons[i].release_at_us) {
                s_buttons[i].pressed = false;
                s_buttons[i].release_at_us = 0;
            }
        }
    }
}

// Control task - reads commands from USB serial
static void ctrl_task(void* arg) {
    (void)arg;

    // Configure USB Serial JTAG driver
    usb_serial_jtag_driver_config_t cfg = {
        .rx_buffer_size = 256,
        .tx_buffer_size = 512,
    };

    esp_err_t ret = usb_serial_jtag_driver_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to install USB serial driver: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Device control ready");
    s_initialized = true;

    while (1) {
        // Check for auto-release
        check_button_releases();

        // Try to read from USB serial
        uint8_t byte;
        int len = usb_serial_jtag_read_bytes(&byte, 1, pdMS_TO_TICKS(50));

        if (len > 0) {
            if (byte == '\n' || byte == '\r') {
                if (s_cmd_len > 0) {
                    s_cmd_buf[s_cmd_len] = '\0';
                    process_command(s_cmd_buf);
                    s_cmd_len = 0;
                }
            } else if (s_cmd_len < CMD_BUF_SIZE - 1) {
                s_cmd_buf[s_cmd_len++] = (char)byte;
            }
        }
    }
}

void device_ctrl_init(void) {
    if (s_ctrl_task) return;

    xTaskCreate(ctrl_task, "devctrl", CTRL_TASK_STACK, NULL, CTRL_TASK_PRIO, &s_ctrl_task);
}

bool device_ctrl_is_button_pressed(const char* button_name) {
    int idx = button_index(button_name);
    if (idx < 0) return false;
    return s_buttons[idx].pressed;
}

void device_ctrl_log(const char* tag, char level, const char* fmt, ...) {
    if (!s_initialized) return;

    char msg[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char msg_esc[300];
    json_escape(msg_esc, sizeof(msg_esc), msg);

    int64_t ts = esp_timer_get_time() / 1000;
    send_response("LOG {\"ts\":%lld,\"tag\":\"%s\",\"level\":\"%c\",\"msg\":\"%s\"}\n",
                  ts, tag, level, msg_esc);
}

void device_ctrl_notify_state_change(void) {
    if (!s_initialized) return;

    send_response("EVENT {\"type\":\"state_change\",\"mode\":\"%s\"}\n",
                  state_name(ui_get_state()));
}
