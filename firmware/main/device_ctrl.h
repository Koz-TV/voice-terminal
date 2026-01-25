/**
 * Device Control Protocol
 *
 * Allows remote control and observation of the device via USB Serial.
 * Commands are newline-terminated, responses are prefixed with type.
 *
 * Commands:
 *   PING           → PONG
 *   STATE?         → STATE {"mode":"...", "subtitle":"...", ...}
 *   SCREENSHOT?    → SHOT <w> <h> <len>\n<binary rgb565>
 *   BTN DOWN <n>   → OK
 *   BTN UP <n>     → OK
 *   BTN PRESS <n> [ms] → OK  (press with optional duration, default 100ms)
 *
 * Async events (sent when they occur):
 *   LOG {"ts":123, "tag":"...", "level":"I", "msg":"..."}
 *   EVENT {"type":"...", ...}
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize device control handler
 * Sets up USB serial command processing task
 */
void device_ctrl_init(void);

/**
 * Check if a virtual button is pressed
 * @param button_name Button name (e.g., "GO", "FN", "OPT")
 * @return true if virtually pressed
 */
bool device_ctrl_is_button_pressed(const char* button_name);

/**
 * Send a structured log event
 * @param tag Log tag
 * @param level Log level (I/W/E/D)
 * @param fmt Format string
 */
void device_ctrl_log(const char* tag, char level, const char* fmt, ...);

/**
 * Send a state change event
 */
void device_ctrl_notify_state_change(void);

#ifdef __cplusplus
}
#endif
