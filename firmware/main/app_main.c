#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"

#include "wifi_mgr.h"
#include "captive_portal.h"
#include "app_config.h"
#include "ui.h"
#include "net_client.h"
#include "audio_board.h"
#include "audio_recorder.h"
#include "adf_talk.h"
#include "adf_player.h"
#include "adf_recorder.h"
#include "sd_card.h"
#include "file_browser.h"
#include "device_ctrl.h"

typedef enum {
    APP_MODE_TALK = 0,
    APP_MODE_MENU,
    APP_MODE_SETTINGS,
    APP_MODE_WIFI_SCAN,
    APP_MODE_WIFI_PASS,
    APP_MODE_LCD_TEST,
    APP_MODE_RECORDER,
    APP_MODE_PLAYER,
} app_mode_t;

static const char* TAG = "app";
static bool s_start_btn_state;
static bool s_start_btn_raw;
static uint32_t s_start_btn_change_ms;
static bool s_recording;
static uint32_t s_recording_start_ms;
static audio_recording_t s_recording_buf;
static char s_chat_history[APP_CHAT_HISTORY_BYTES] = "";
static size_t s_chat_len;

static size_t record_min_bytes(void) {
    return (size_t)((APP_PCM_SAMPLE_RATE * 2 * APP_RECORD_MIN_MS) / 1000);
}

static int32_t audio_peak_pcm16(const uint8_t* data, size_t len) {
    int32_t peak = 0;
    if (!data || len < 2) {
        return peak;
    }
    for (size_t i = 0; i + 1 < len; i += 2) {
        int16_t sample = (int16_t)(data[i] | (data[i + 1] << 8));
        int32_t abs_sample = sample < 0 ? -sample : sample;
        if (abs_sample > peak) {
            peak = abs_sample;
        }
    }
    return peak;
}

static void chat_reset(void) {
    s_chat_len = 0;
    s_chat_history[0] = '\0';
}

static void chat_trim(size_t extra) {
    if (APP_CHAT_HISTORY_BYTES < 2) {
        return;
    }
    size_t max_len = APP_CHAT_HISTORY_BYTES - 1;
    if (extra > max_len) {
        extra = max_len;
    }
    if (s_chat_len + extra <= max_len) {
        return;
    }
    size_t drop = s_chat_len + extra - max_len;
    if (drop >= s_chat_len) {
        s_chat_len = 0;
        s_chat_history[0] = '\0';
        return;
    }
    memmove(s_chat_history, s_chat_history + drop, s_chat_len - drop);
    s_chat_len -= drop;
    s_chat_history[s_chat_len] = '\0';
}

static void sanitize_single_line(const char* in, char* out, size_t out_len) {
    if (!out || out_len == 0) {
        return;
    }
    size_t oi = 0;
    for (size_t i = 0; in && in[i] != '\0' && oi + 1 < out_len; ++i) {
        char c = in[i];
        if (c == '\n' || c == '\r' || (unsigned char)c < 32) {
            c = ' ';
        }
        out[oi++] = c;
    }
    out[oi] = '\0';
}

static void chat_append_block(const char* text) {
    if (!text || text[0] == '\0') {
        return;
    }
    size_t add_len = strlen(text);
    if (add_len >= APP_CHAT_HISTORY_BYTES) {
        text += (add_len - (APP_CHAT_HISTORY_BYTES - 1));
        add_len = APP_CHAT_HISTORY_BYTES - 1;
    }
    size_t extra = add_len + (s_chat_len > 0 ? 1 : 0);
    chat_trim(extra);
    if (s_chat_len > 0 && s_chat_len + 1 < APP_CHAT_HISTORY_BYTES) {
        s_chat_history[s_chat_len++] = '\n';
        s_chat_history[s_chat_len] = '\0';
    }
    if (s_chat_len + add_len >= APP_CHAT_HISTORY_BYTES) {
        add_len = APP_CHAT_HISTORY_BYTES - 1 - s_chat_len;
    }
    memcpy(s_chat_history + s_chat_len, text, add_len);
    s_chat_len += add_len;
    s_chat_history[s_chat_len] = '\0';
}

static void chat_append_line(const char* prefix, const char* text) {
    char line[384] = {0};
    char cleaned[320] = {0};
    sanitize_single_line(text ? text : "", cleaned, sizeof(cleaned));
    snprintf(line, sizeof(line), "%s%s", prefix ? prefix : "", cleaned);
    chat_append_block(line);
}

static void chat_append_from_subtitle(const char* subtitle) {
    if (!subtitle || subtitle[0] == '\0') {
        return;
    }
    const char* nl = strchr(subtitle, '\n');
    if (nl) {
        char line1[256] = {0};
        char line2[320] = {0};
        size_t len1 = (size_t)(nl - subtitle);
        if (len1 >= sizeof(line1)) {
            len1 = sizeof(line1) - 1;
        }
        memcpy(line1, subtitle, len1);
        line1[len1] = '\0';
        strncpy(line2, nl + 1, sizeof(line2) - 1);
        line2[sizeof(line2) - 1] = '\0';
        if (line1[0]) {
            chat_append_block(line1);
        }
        if (line2[0]) {
            if (strncmp(line2, "YOU:", 4) == 0 || strncmp(line2, "BOT:", 4) == 0) {
                chat_append_block(line2);
            } else {
                chat_append_line("BOT: ", line2);
            }
        }
    } else {
        chat_append_line("BOT: ", subtitle);
    }
}

static bool apply_mic_offset_if_needed(uint8_t* data, size_t len) {
    if (!data || len < 2) {
        return false;
    }
    size_t samples = len / 2;
    int64_t sum_raw = 0;
    size_t extremes = 0;
    for (size_t i = 0; i < samples; ++i) {
        int16_t sample = (int16_t)(data[i * 2] | (data[i * 2 + 1] << 8));
        sum_raw += sample;
        if (sample == INT16_MIN || sample == INT16_MAX) {
            extremes++;
        }
    }
    int32_t mean_raw = (int32_t)(sum_raw / (int64_t)samples);
    if (extremes > (samples / 3) || mean_raw > 20000 || mean_raw < -20000) {
        for (size_t i = 0; i < samples; ++i) {
            uint16_t raw = (uint16_t)(data[i * 2] | (data[i * 2 + 1] << 8));
            int16_t sample = (int16_t)(raw ^ 0x8000);
            data[i * 2] = (uint8_t)(sample & 0xFF);
            data[i * 2 + 1] = (uint8_t)((sample >> 8) & 0xFF);
        }
        ESP_LOGI(TAG, "Mic offset-binary fix applied (mean=%ld, extremes=%u/%u)",
                 (long)mean_raw, (unsigned)extremes, (unsigned)samples);
        return true;
    }
    return false;
}

static void apply_mic_gain(uint8_t* data, size_t len, int gain) {
    if (!data || len < 2 || gain <= 1) {
        return;
    }
    for (size_t i = 0; i + 1 < len; i += 2) {
        int16_t sample = (int16_t)(data[i] | (data[i + 1] << 8));
        int32_t scaled = (int32_t)sample * gain;
        if (scaled > INT16_MAX) {
            scaled = INT16_MAX;
        } else if (scaled < INT16_MIN) {
            scaled = INT16_MIN;
        }
        data[i] = (uint8_t)(scaled & 0xFF);
        data[i + 1] = (uint8_t)((scaled >> 8) & 0xFF);
    }
}

static int32_t apply_mic_agc(uint8_t* data, size_t len, int32_t target, int32_t max_gain, int32_t min_peak) {
    if (!data || len < 2 || target <= 0 || max_gain <= 1) {
        return 0;
    }
    int32_t peak = audio_peak_pcm16(data, len);
    if (peak <= 0) {
        return 0;
    }
    int32_t gain_q15 = (target << 15) / peak;
    int32_t max_q15 = max_gain << 15;
    if (peak < min_peak) {
        gain_q15 = max_q15;
    } else if (gain_q15 < (1 << 15)) {
        gain_q15 = 1 << 15;
    } else if (gain_q15 > max_q15) {
        gain_q15 = max_q15;
    }

    for (size_t i = 0; i + 1 < len; i += 2) {
        int16_t sample = (int16_t)(data[i] | (data[i + 1] << 8));
        int32_t scaled = (sample * gain_q15) >> 15;
        if (scaled > INT16_MAX) {
            scaled = INT16_MAX;
        } else if (scaled < INT16_MIN) {
            scaled = INT16_MIN;
        }
        data[i] = (uint8_t)(scaled & 0xFF);
        data[i + 1] = (uint8_t)((scaled >> 8) & 0xFF);
    }
    return gain_q15;
}

static void audio_init_task(void* arg) {
    (void)arg;
    ESP_LOGI(TAG, "Audio init start");

    // Initialize audio board first (shared I2S + codec)
    esp_err_t ret = audio_board_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Audio board init failed: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    // Initialize talk mode
    adf_talk_init();

    ESP_LOGI(TAG, "Audio init done");
    vTaskDelete(NULL);
}

static void start_button_init(void) {
    if (APP_BTN_START == GPIO_NUM_NC) {
        return;
    }
    gpio_config_t conf = {
        .pin_bit_mask = 1ULL << APP_BTN_START,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = (APP_BTN_START_ACTIVE_LEVEL == 0),
        .pull_down_en = (APP_BTN_START_ACTIVE_LEVEL != 0),
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&conf);
    s_start_btn_state = false;
    s_start_btn_raw = false;
    s_start_btn_change_ms = 0;
}

static bool start_button_pressed(void) {
    if (APP_BTN_START == GPIO_NUM_NC) {
        return false;
    }
    bool raw = gpio_get_level(APP_BTN_START) == APP_BTN_START_ACTIVE_LEVEL;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (raw != s_start_btn_raw) {
        s_start_btn_raw = raw;
        s_start_btn_change_ms = now_ms;
    }
    if (now_ms - s_start_btn_change_ms > 30) {
        s_start_btn_state = s_start_btn_raw;
    }
    return s_start_btn_state;
}

static void build_list_body(const char* const* items, size_t count, size_t selected, char* out, size_t out_len) {
    size_t used = 0;
    out[0] = '\0';
    for (size_t i = 0; i < count; ++i) {
        const char* prefix = (i == selected) ? "> " : "  ";
        int written = snprintf(out + used, out_len - used, "%s%s\n", prefix, items[i]);
        if (written <= 0 || (size_t)written >= out_len - used) {
            break;
        }
        used += (size_t)written;
    }
}

static void render_menu(const char* title, const char* const* items, size_t count, size_t selected, const char* hint) {
    char body[192] = {0};
    build_list_body(items, count, selected, body, sizeof(body));
    ui_set_status(title);
    ui_set_subtitle(body);
    ui_set_input(hint);
}

static bool is_nav_up(const ui_event_t* ev) {
    return ev->type == UI_EVENT_UP;
}

static bool is_nav_down(const ui_event_t* ev) {
    return ev->type == UI_EVENT_DOWN;
}

// File browser display with pagination
#define FILE_LIST_PAGE_SIZE 10

static void render_file_list(file_browser_t* fb) {
    if (!fb || fb->count == 0) {
        ui_set_subtitle("Empty");
        return;
    }

    // Calculate which page we're on
    size_t page = fb->selected / FILE_LIST_PAGE_SIZE;
    size_t page_start = page * FILE_LIST_PAGE_SIZE;
    size_t page_end = page_start + FILE_LIST_PAGE_SIZE;
    if (page_end > fb->count) page_end = fb->count;

    char list[768] = {0};
    size_t offset = 0;

    for (size_t i = page_start; i < page_end && offset < sizeof(list) - 64; i++) {
        const char* marker = (i == fb->selected) ? "> " : "  ";
        char size_str[16];
        if (fb->entries[i].type == FILE_TYPE_DIR) {
            snprintf(size_str, sizeof(size_str), "<DIR>");
        } else {
            file_browser_format_size(fb->entries[i].size_bytes, size_str, sizeof(size_str));
        }
        offset += snprintf(list + offset, sizeof(list) - offset, "%s%s (%s)\n",
                          marker, fb->entries[i].name, size_str);
    }

    // Show scroll indicator if multiple pages
    size_t total_pages = (fb->count + FILE_LIST_PAGE_SIZE - 1) / FILE_LIST_PAGE_SIZE;
    if (total_pages > 1) {
        // Simple bar indicator: [===|----] style
        char bar[16] = {0};
        for (size_t i = 0; i < total_pages && i < 10; i++) {
            bar[i] = (i == page) ? '#' : '-';
        }
        snprintf(list + offset, sizeof(list) - offset, "[%s]", bar);
    }

    ui_set_subtitle(list);
}

static void show_portal_info(void) {
    char ap_ssid[32] = {0};
    char body[192] = {0};
    wifi_mgr_make_ap_ssid(ap_ssid, sizeof(ap_ssid));
    snprintf(body, sizeof(body),
             "Connect to %s\nOpen 192.168.4.1\nif portal doesn't pop",
             ap_ssid);
    ui_set_state(UI_STATE_READY);
    ui_set_status("SETUP WIFI");
    ui_set_subtitle(body);
    ui_set_input("");
}

static void show_wifi_list(const wifi_ap_record_t* aps, int ap_count, size_t wifi_index) {
    char body[192] = {0};
    size_t count = (size_t)ap_count;
    size_t start = 0;
    size_t max_lines = 5;
    if (count > max_lines) {
        if (wifi_index >= max_lines) {
            start = wifi_index - (max_lines - 1);
        }
        count = max_lines;
    }
    for (size_t i = 0; i < count; ++i) {
        size_t idx = start + i;
        const char* prefix = (idx == wifi_index) ? "> " : "  ";
        char line[48] = {0};
        snprintf(line, sizeof(line), "%s%s", prefix, (char*)aps[idx].ssid);
        strlcat(body, line, sizeof(body));
        strlcat(body, "\n", sizeof(body));
    }
    ui_set_status("WIFI");
    ui_set_subtitle(body);
    ui_set_input("Arrows (; , . /) + Enter, Backspace");
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) {
        // handle NVS init error
    }

    ESP_LOGI(TAG, "UI init start");
    ui_init();
    device_ctrl_init();
    chat_reset();
    ui_set_state(UI_STATE_READY);
    ui_set_status("READY");
    ui_set_subtitle(s_chat_history);
    ui_set_input("");
    ui_flush();
    ESP_LOGI(TAG, "UI init done");

    // Try to init SD card (optional, not critical)
    ESP_LOGI(TAG, "Checking for SD card...");
    if (sd_card_init() == ESP_OK) {
        size_t free_space_mb = sd_card_get_free_space() / (1024 * 1024);
        ESP_LOGI(TAG, "SD card available, %u MB free", (unsigned)free_space_mb);
        char msg[64];
        snprintf(msg, sizeof(msg), "SD: %u MB free", (unsigned)free_space_mb);
        ui_set_subtitle(msg);
        ui_flush();
        vTaskDelay(pdMS_TO_TICKS(1500));
        ui_set_subtitle(s_chat_history);
    } else {
        ESP_LOGW(TAG, "SD card not available (recording limited to 2 min)");
    }

    if (xTaskCreate(audio_init_task, "audio_init", 8192, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Audio init task create failed");
    } else {
        ESP_LOGI(TAG, "Audio init task started");
    }

    ESP_LOGI(TAG, "Wi-Fi init start");
    wifi_mgr_init();
    ESP_LOGI(TAG, "Wi-Fi init done");
    start_button_init();

    bool connected = false;

    if (!wifi_mgr_has_credentials()) {
        ESP_LOGI(TAG, "No Wi-Fi creds; starting portal");
        show_portal_info();
        ui_flush();
        captive_portal_start_async();
    }

    if (wifi_mgr_has_credentials()) {
        ESP_LOGI(TAG, "Wi-Fi creds found; connecting");
        ui_set_state(UI_STATE_READY);
        ui_set_status("CONNECTING");
        ui_flush();
        connected = wifi_mgr_connect_blocking();
        if (!connected) {
            ESP_LOGW(TAG, "Wi-Fi connect failed");
            show_portal_info();
            ui_flush();
            captive_portal_start_async();
        }
    }
    if (connected) {
        ESP_LOGI(TAG, "Wi-Fi connected");
        ui_set_state(UI_STATE_READY);
        ui_set_status("READY");
        ui_set_subtitle(s_chat_history);
        ui_flush();
    }

    app_mode_t mode = APP_MODE_TALK;
    char prompt[128] = {0};
    char pass[64] = {0};
    char selected_ssid[33] = {0};
    wifi_ap_record_t aps[10] = {0};
    int ap_count = 0;
    size_t menu_index = 0;
    size_t settings_index = 0;
    size_t wifi_index = 0;

    const char* menu_items[] = {"Talk", "Recorder", "Player", "Settings"};
    const char* settings_items[] = {"Wi-Fi (Scan & connect)", "LCD Test", "Back"};
    static file_browser_t file_browser;

    while (1) {
        bool allow_scroll = (mode == APP_MODE_TALK && !s_recording && prompt[0] == '\0');
        ui_set_nav_enabled(mode == APP_MODE_MENU || mode == APP_MODE_SETTINGS || mode == APP_MODE_WIFI_SCAN || mode == APP_MODE_PLAYER || allow_scroll);
        bool start_pressed = start_button_pressed();
        
        // Update recording timer
        if (s_recording) {
            uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
            uint32_t elapsed_sec = (now_ms - s_recording_start_ms) / 1000;
            char status[24];
            snprintf(status, sizeof(status), "LISTENING %lus", (unsigned long)elapsed_sec);
            ui_set_status(status);
            
            // Show warning if approaching 2 minutes
            uint32_t max_sec = APP_RECORD_MAX_MS / 1000;
            if (elapsed_sec >= max_sec - 5 && elapsed_sec < max_sec) {
                char warn[64];
                snprintf(warn, sizeof(warn), "Max %lus in %lus...", (unsigned long)max_sec, (unsigned long)(max_sec - elapsed_sec));
                ui_set_subtitle(warn);
            }
        }
        
        if (mode == APP_MODE_TALK && connected) {
            if (start_pressed && !s_recording) {
                adf_talk_set_active(false);
                adf_talk_deinit();
                if (audio_recorder_start(&s_recording_buf)) {
                    s_recording = true;
                    s_recording_start_ms = (uint32_t)(esp_timer_get_time() / 1000);
                    ui_set_state(UI_STATE_LISTENING);
                    ui_set_status("LISTENING 0s");
                    ui_set_input("");
                } else {
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("REC ERR");
                    ui_set_subtitle("Record buffer alloc failed");
                }
            } else if (!start_pressed && s_recording) {
                audio_recorder_stop(&s_recording_buf);
                s_recording = false;
                audio_recorder_release_i2s();
                adf_talk_init();
                adf_talk_refresh_codec();
                apply_mic_offset_if_needed(s_recording_buf.data, s_recording_buf.len);
                int32_t peak = audio_peak_pcm16(s_recording_buf.data, s_recording_buf.len);
                ESP_LOGI(TAG, "Mic capture %u bytes, peak=%ld", (unsigned)s_recording_buf.len, (long)peak);
                if (s_recording_buf.len < record_min_bytes()) {
                    audio_recorder_free(&s_recording_buf);
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("READY");
                } else {
                    ui_set_state(UI_STATE_THINKING);
                    ui_set_status("THINKING");
                    int32_t gain_q15 = apply_mic_agc(
                        s_recording_buf.data,
                        s_recording_buf.len,
                        APP_MIC_AGC_TARGET,
                        APP_MIC_AGC_MAX_GAIN,
                        APP_MIC_AGC_MIN_PEAK);
                    if (gain_q15 > 0) {
                        int32_t peak_after = audio_peak_pcm16(s_recording_buf.data, s_recording_buf.len);
                        int32_t gain_milli = (gain_q15 * 1000) >> 15;
                        ESP_LOGI(TAG, "Mic AGC gain=%ld.%03ldx -> peak=%ld",
                                 (long)(gain_milli / 1000),
                                 (long)(gain_milli % 1000),
                                 (long)peak_after);
                    } else {
                        apply_mic_gain(s_recording_buf.data, s_recording_buf.len, APP_MIC_GAIN);
                    }
                    net_client_stream_t stream = net_client_ask_audio_stream(
                        s_recording_buf.data, s_recording_buf.len, APP_PCM_SAMPLE_RATE);
                    audio_recorder_free(&s_recording_buf);
                    if (!stream.ok) {
                        chat_append_line("SYS: ", "Server error (voice)");
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("SERVER ERR");
                        ui_set_subtitle(s_chat_history);
                        ui_set_input("");
                        ui_flush();
                        vTaskDelay(pdMS_TO_TICKS(1200));
                    } else {
                        char subtitle[2048] = {0};
                        if (net_client_get_subtitle(&stream, subtitle, sizeof(subtitle))) {
                            chat_append_from_subtitle(subtitle);
                            ui_set_subtitle(s_chat_history);
                            ui_subtitle_scroll_to_bottom();
                        } else {
                            chat_append_line("SYS: ", "No subtitle");
                            ui_set_subtitle(s_chat_history);
                        }
                        ui_set_state(UI_STATE_SPEAKING);
                        ui_set_status("SPEAKING");
                        adf_talk_play_stream(&stream);
                    }
                    net_client_close(&stream);
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("READY");
                    ui_set_subtitle(s_chat_history);
                }
            }
        }

        if (s_recording) {
            ui_flush();
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!connected && captive_portal_has_credentials() && !captive_portal_is_running()) {
            captive_portal_clear_credentials();
            ui_set_state(UI_STATE_READY);
            ui_set_status("CONNECTING");
            ui_flush();
            connected = wifi_mgr_connect_blocking();
            if (connected) {
                ui_set_state(UI_STATE_READY);
                ui_set_status("READY");
                ui_set_subtitle(s_chat_history);
                ui_flush();
            } else {
                show_portal_info();
                ui_flush();
                captive_portal_start_async();
            }
        }
        ui_event_t ev;
        if (ui_poll_event(&ev)) {
            if (mode == APP_MODE_TALK) {
                if (allow_scroll &&
                    (ev.type == UI_EVENT_UP || ev.type == UI_EVENT_DOWN ||
                     ev.type == UI_EVENT_LEFT || ev.type == UI_EVENT_RIGHT)) {
                    int delta = 0;
                    if (ev.type == UI_EVENT_UP) {
                        delta = -1;
                    } else if (ev.type == UI_EVENT_DOWN) {
                        delta = 1;
                    } else if (ev.type == UI_EVENT_LEFT) {
                        delta = -4;
                    } else if (ev.type == UI_EVENT_RIGHT) {
                        delta = 4;
                    }
                    ui_scroll_subtitle(delta);
                    continue;
                }
                if (ev.type == UI_EVENT_TAB) {
                    mode = APP_MODE_MENU;
                    menu_index = 0;
                    render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_CHAR) {
                    size_t len = strlen(prompt);
                    if (len + 1 < sizeof(prompt)) {
                        prompt[len] = ev.ch;
                        prompt[len + 1] = '\0';
                        ui_set_input(prompt);
                    }
                } else if (ev.type == UI_EVENT_BACKSPACE) {
                    size_t len = strlen(prompt);
                    if (len > 0) {
                        prompt[len - 1] = '\0';
                        ui_set_input(prompt);
                    }
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (prompt[0]) {
                        if (!connected) {
                            show_portal_info();
                            ui_set_status("SETUP WIFI");
                            ui_flush();
                            break;
                        }
                        chat_append_line("YOU: ", prompt);
                        ui_set_subtitle(s_chat_history);
                        ui_subtitle_scroll_to_bottom();
                        ui_set_state(UI_STATE_THINKING);
                        ui_set_status("THINKING");
                        net_client_stream_t stream = net_client_ask_stream(prompt);
                        if (!stream.ok) {
                            chat_append_line("SYS: ", "Server error (text)");
                            ui_set_state(UI_STATE_READY);
                            ui_set_status("SERVER ERR");
                            ui_set_subtitle(s_chat_history);
                            ui_set_input("");
                            ui_flush();
                            vTaskDelay(pdMS_TO_TICKS(1200));
                        } else {
                            char subtitle[2048] = {0};
                            if (net_client_get_subtitle(&stream, subtitle, sizeof(subtitle))) {
                                chat_append_line("BOT: ", subtitle);
                                ui_set_subtitle(s_chat_history);
                                ui_subtitle_scroll_to_bottom();
                            } else {
                                chat_append_line("SYS: ", "No subtitle");
                                ui_set_subtitle(s_chat_history);
                            }
                            ui_set_state(UI_STATE_SPEAKING);
                            ui_set_status("SPEAKING");
                            adf_talk_play_stream(&stream);
                        }
                        net_client_close(&stream);
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("READY");
                        ui_set_subtitle(s_chat_history);
                        prompt[0] = '\0';
                        ui_set_input(prompt);
                    }
                }
            } else if (mode == APP_MODE_MENU) {
                if (is_nav_up(&ev) && menu_index > 0) {
                    menu_index--;
                    render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (is_nav_down(&ev) && menu_index + 1 < 4) {
                    menu_index++;
                    render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_BACKSPACE) {
                    mode = APP_MODE_TALK;
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("READY");
                    ui_set_subtitle(s_chat_history);
                    ui_subtitle_scroll_to_bottom();
                    ui_set_input(prompt);
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (menu_index == 0) {
                        // Talk
                        mode = APP_MODE_TALK;
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("READY");
                        ui_set_subtitle(s_chat_history);
                        ui_subtitle_scroll_to_bottom();
                        ui_set_input(prompt);
                    } else if (menu_index == 1) {
                        // Recorder
                        if (!sd_card_is_mounted()) {
                            ui_set_status("RECORDER");
                            ui_set_subtitle("No SD card inserted");
                            ui_set_input("Press Backspace to go back");
                        } else if (!adf_recorder_init()) {
                            ui_set_status("RECORDER");
                            ui_set_subtitle("Failed to init recorder\nCheck SD card");
                            ui_set_input("Press Backspace to go back");
                        } else {
                            mode = APP_MODE_RECORDER;
                            ui_set_status("RECORDER");
                            ui_set_subtitle("Press Enter to start recording\nMax 2 minutes");
                            ui_set_input("Enter=Record, Backspace=Exit");
                        }
                    } else if (menu_index == 2) {
                        // Player
                        if (!sd_card_is_mounted()) {
                            ui_set_status("PLAYER");
                            ui_set_subtitle("No SD card inserted");
                            ui_set_input("Press Backspace to go back");
                        } else {
                            // Deinit talk mode to free I2S TX channel
                            adf_talk_deinit();
                            adf_player_init();
                            if (file_browser_init(&file_browser, "/sdcard")) {
                                mode = APP_MODE_PLAYER;
                                if (file_browser_is_empty(&file_browser)) {
                                    ui_set_status("PLAYER");
                                    ui_set_subtitle("No audio files found");
                                    ui_set_input("Backspace=Exit");
                                } else {
                                    ui_set_status("PLAYER");
                                    render_file_list(&file_browser);
                                    ui_set_input("; .=Navigate, Enter=Open, Bksp=Exit");
                                }
                            } else {
                                ui_set_status("PLAYER");
                                ui_set_subtitle("Failed to read recordings");
                                ui_set_input("Backspace=Exit");
                            }
                        }
                    } else {
                        // Settings
                        mode = APP_MODE_SETTINGS;
                        settings_index = 0;
                        render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                    }
                }
            } else if (mode == APP_MODE_RECORDER) {
                // Recorder mode handler
                if (ev.type == UI_EVENT_BACKSPACE) {
                    if (adf_recorder_is_recording()) {
                        adf_recorder_stop();
                    }
                    mode = APP_MODE_MENU;
                    render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (adf_recorder_is_recording()) {
                        // Stop recording
                        adf_recorder_stop();
                        adf_rec_status_t status;
                        adf_recorder_get_status(&status);
                        char msg[256];
                        snprintf(msg, sizeof(msg), "Saved: %s\nDuration: %lu.%01lu s\n\nPress Enter to record again",
                                 status.filename,
                                 (unsigned long)(status.duration_ms / 1000),
                                 (unsigned long)((status.duration_ms % 1000) / 100));
                        ui_set_status("SAVED");
                        ui_set_subtitle(msg);
                        ui_set_input("Enter=New, Backspace=Exit");
                    } else {
                        // Start recording
                        if (adf_recorder_start()) {
                            ui_set_status("REC");
                            ui_set_subtitle("Recording...\n\nPress Enter to stop");
                            ui_set_input("Enter=Stop");
                        } else {
                            adf_rec_status_t status;
                            adf_recorder_get_status(&status);
                            ui_set_status("ERROR");
                            ui_set_subtitle(status.error_msg);
                            ui_set_input("Backspace=Exit");
                        }
                    }
                }
                // Update recording time display
                if (adf_recorder_is_recording()) {
                    uint32_t dur_ms = adf_recorder_get_duration_ms();
                    uint32_t remaining = (120000 - dur_ms) / 1000;
                    char msg[128];
                    snprintf(msg, sizeof(msg), "REC %lu:%02lu",
                             (unsigned long)(dur_ms / 60000),
                             (unsigned long)((dur_ms / 1000) % 60));
                    ui_set_status(msg);
                    if (remaining <= 10) {
                        char warn[128];
                        snprintf(warn, sizeof(warn), "Recording...\n\n%lu seconds remaining", (unsigned long)remaining);
                        ui_set_subtitle(warn);
                    }
                }
            } else if (mode == APP_MODE_PLAYER) {
                // Player mode handler
                if (ev.type == UI_EVENT_BACKSPACE) {
                    if (adf_player_is_playing() || adf_player_is_paused()) {
                        adf_player_stop();
                        ui_set_status("PLAYER");
                        render_file_list(&file_browser);
                        ui_set_input("; .=Navigate, Enter=Open, Bksp=Back");
                    } else if (strcmp(file_browser.current_path, "/sdcard") != 0) {
                        // Go to parent directory
                        char* last_slash = strrchr(file_browser.current_path, '/');
                        if (last_slash && last_slash != file_browser.current_path) {
                            *last_slash = '\0';
                        } else {
                            strcpy(file_browser.current_path, "/sdcard");
                        }
                        file_browser_scan(&file_browser, file_browser.current_path);
                        render_file_list(&file_browser);
                    } else {
                        mode = APP_MODE_MENU;
                        render_menu("MENU", menu_items, 4, menu_index, "; .=Navigate, Enter, Backspace");
                    }
                } else if (is_nav_up(&ev) && !adf_player_is_playing()) {
                    file_browser_select_prev(&file_browser);
                    render_file_list(&file_browser);
                } else if (is_nav_down(&ev) && !adf_player_is_playing()) {
                    file_browser_select_next(&file_browser);
                    render_file_list(&file_browser);
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (adf_player_is_playing()) {
                        // Pause
                        adf_player_pause();
                    } else if (adf_player_is_paused()) {
                        // Resume
                        adf_player_resume();
                    } else {
                        file_entry_t* entry = file_browser_get_selected(&file_browser);
                        if (entry && entry->type == FILE_TYPE_DIR) {
                            // Navigate into directory
                            char newpath[192];
                            snprintf(newpath, sizeof(newpath), "%s/%s",
                                     file_browser.current_path, entry->name);
                            file_browser_scan(&file_browser, newpath);
                            render_file_list(&file_browser);
                        } else {
                            // Start playback
                            char filepath[192];
                            if (file_browser_get_selected_path(&file_browser, filepath, sizeof(filepath))) {
                                if (adf_player_play(filepath)) {
                                    char msg[128];
                                    snprintf(msg, sizeof(msg), "Playing: %s", entry ? entry->name : "?");
                                    ui_set_subtitle(msg);
                                    ui_set_input("Enter=Pause, -/+=Vol, Bksp=Stop");
                                } else {
                                    adf_play_status_t status;
                                    adf_player_get_status(&status);
                                    char msg[128];
                                    snprintf(msg, sizeof(msg), "Error: %s", status.error_msg);
                                    ui_set_subtitle(msg);
                                }
                            }
                        }
                    }
                } else if (ev.type == UI_EVENT_CHAR && (adf_player_is_playing() || adf_player_is_paused())) {
                    // Volume control: _ = down, = = up
                    if (ev.ch == '_' || ev.ch == '-') {
                        adf_player_volume_down();
                        char msg[64];
                        snprintf(msg, sizeof(msg), "Volume: %d%%", adf_player_get_volume());
                        ui_set_input(msg);
                    } else if (ev.ch == '=' || ev.ch == '+') {
                        adf_player_volume_up();
                        char msg[64];
                        snprintf(msg, sizeof(msg), "Volume: %d%%", adf_player_get_volume());
                        ui_set_input(msg);
                    }
                }
            } else if (mode == APP_MODE_SETTINGS) {
                if (is_nav_up(&ev) && settings_index > 0) {
                    settings_index--;
                    render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (is_nav_down(&ev) && settings_index + 1 < 3) {
                    settings_index++;
                    render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_BACKSPACE) {
                    mode = APP_MODE_MENU;
                    render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (settings_index == 0) {
                        ap_count = wifi_mgr_scan(aps, sizeof(aps) / sizeof(aps[0]));
                        wifi_index = 0;
                        mode = APP_MODE_WIFI_SCAN;
                        if (ap_count <= 0) {
                            ui_set_status("WIFI");
                            ui_set_subtitle("No networks found\nEnter=Retry\nBackspace=Back");
                            ui_set_input("");
                        } else {
                            show_wifi_list(aps, ap_count, wifi_index);
                        }
                    } else if (settings_index == 1) {
                        mode = APP_MODE_LCD_TEST;
                        ui_set_test_pattern(true);
                    } else {
                        mode = APP_MODE_MENU;
                        render_menu("MENU", menu_items, 4, menu_index, "Arrows (; , . /) + Enter, Backspace");
                    }
                }
            } else if (mode == APP_MODE_WIFI_SCAN) {
                if (ap_count <= 0) {
                    if (ev.type == UI_EVENT_ENTER) {
                        ap_count = wifi_mgr_scan(aps, sizeof(aps) / sizeof(aps[0]));
                        if (ap_count > 0) {
                            show_wifi_list(aps, ap_count, wifi_index);
                        }
                    } else if (ev.type == UI_EVENT_BACKSPACE) {
                        mode = APP_MODE_SETTINGS;
                        render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                    }
                } else {
                    if (is_nav_up(&ev) && wifi_index > 0) {
                        wifi_index--;
                        show_wifi_list(aps, ap_count, wifi_index);
                    } else if (is_nav_down(&ev) && wifi_index + 1 < (size_t)ap_count) {
                        wifi_index++;
                        show_wifi_list(aps, ap_count, wifi_index);
                    } else if (ev.type == UI_EVENT_BACKSPACE) {
                        mode = APP_MODE_SETTINGS;
                        render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                    } else if (ev.type == UI_EVENT_ENTER) {
                        strncpy(selected_ssid, (char*)aps[wifi_index].ssid, sizeof(selected_ssid) - 1);
                        selected_ssid[sizeof(selected_ssid) - 1] = '\0';
                        if (aps[wifi_index].authmode == WIFI_AUTH_OPEN) {
                            ui_set_state(UI_STATE_READY);
                            ui_set_status("CONNECTING");
                            ui_set_subtitle(selected_ssid);
                            if (wifi_mgr_connect_with_credentials(selected_ssid, "", 15000)) {
                                wifi_mgr_save_credentials(selected_ssid, "");
                                ui_set_state(UI_STATE_READY);
                                ui_set_status("READY");
                                ui_set_subtitle(s_chat_history);
                                ui_subtitle_scroll_to_bottom();
                                connected = true;
                                mode = APP_MODE_TALK;
                            } else {
                                show_portal_info();
                                ui_flush();
                                captive_portal_start_async();
                                connected = false;
                                mode = APP_MODE_TALK;
                            }
                        } else {
                            pass[0] = '\0';
                            ui_set_status("WIFI PASS");
                            char body[192] = {0};
                            snprintf(body, sizeof(body), "SSID: %s\nEnter password", selected_ssid);
                            ui_set_subtitle(body);
                            ui_set_input("");
                            mode = APP_MODE_WIFI_PASS;
                        }
                    }
                }
            } else if (mode == APP_MODE_WIFI_PASS) {
                if (ev.type == UI_EVENT_CHAR) {
                    size_t len = strlen(pass);
                    if (len + 1 < sizeof(pass)) {
                        pass[len] = ev.ch;
                        pass[len + 1] = '\0';
                    }
                } else if (ev.type == UI_EVENT_BACKSPACE) {
                    size_t len = strlen(pass);
                    if (len > 0) {
                        pass[len - 1] = '\0';
                    } else {
                        mode = APP_MODE_WIFI_SCAN;
                        show_wifi_list(aps, ap_count, wifi_index);
                    }
                } else if (ev.type == UI_EVENT_ENTER) {
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("CONNECTING");
                    ui_set_subtitle(selected_ssid);
                    if (wifi_mgr_connect_with_credentials(selected_ssid, pass, 15000)) {
                        wifi_mgr_save_credentials(selected_ssid, pass);
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("READY");
                        ui_set_subtitle(s_chat_history);
                        ui_subtitle_scroll_to_bottom();
                        connected = true;
                        mode = APP_MODE_TALK;
                    } else {
                        show_portal_info();
                        ui_flush();
                        captive_portal_start_async();
                        connected = false;
                        mode = APP_MODE_TALK;
                    }
                }

                if (mode == APP_MODE_WIFI_PASS) {
                    char masked[64] = {0};
                    size_t len = strlen(pass);
                    for (size_t i = 0; i < len && i + 1 < sizeof(masked); ++i) {
                        masked[i] = '*';
                    }
                    masked[len] = '\0';
                    ui_set_input(masked);
                }
            } else if (mode == APP_MODE_LCD_TEST) {
                if (ev.type == UI_EVENT_BACKSPACE || ev.type == UI_EVENT_ENTER || ev.type == UI_EVENT_TAB) {
                    ui_set_test_pattern(false);
                    mode = APP_MODE_SETTINGS;
                    settings_index = 0;
                    render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
                }
            }
        }

        // Update player status display (throttled to ~2Hz to avoid flicker)
        if (mode == APP_MODE_PLAYER && (adf_player_is_playing() || adf_player_is_paused())) {
            static uint32_t last_status_update = 0;
            static uint32_t last_position_sec = UINT32_MAX;
            uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
            adf_play_status_t status;
            adf_player_get_status(&status);
            uint32_t position_sec = status.position_ms / 1000;
            // Only update when second changes (avoids flicker)
            if (position_sec != last_position_sec || now - last_status_update >= 1000) {
                last_status_update = now;
                last_position_sec = position_sec;
                char stat[32];
                snprintf(stat, sizeof(stat), "%s %lu:%02lu/%lu:%02lu",
                         status.state == ADF_PLAY_STATE_PAUSED ? "||" : ">",
                         (unsigned long)(status.position_ms / 60000),
                         (unsigned long)((status.position_ms / 1000) % 60),
                         (unsigned long)(status.duration_ms / 60000),
                         (unsigned long)((status.duration_ms / 1000) % 60));
                ui_set_status(stat);
            }
        }

        ui_flush();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
