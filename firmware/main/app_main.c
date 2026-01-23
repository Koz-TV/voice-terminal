#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"

#include "wifi_mgr.h"
#include "captive_portal.h"
#include "ui.h"
#include "net_client.h"
#include "audio_player.h"

typedef enum {
    APP_MODE_TALK = 0,
    APP_MODE_MENU,
    APP_MODE_SETTINGS,
    APP_MODE_WIFI_SCAN,
    APP_MODE_WIFI_PASS,
    APP_MODE_LCD_TEST,
} app_mode_t;

static const char* TAG = "app";

static void audio_init_task(void* arg) {
    (void)arg;
    ESP_LOGI(TAG, "Audio init start");
    audio_player_init();
    ESP_LOGI(TAG, "Audio init done");
    vTaskDelete(NULL);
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
    ui_set_state(UI_STATE_READY);
    ui_set_status("READY");
    ui_set_subtitle("");
    ui_set_input("");
    ui_flush();
    ESP_LOGI(TAG, "UI init done");

    if (xTaskCreate(audio_init_task, "audio_init", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Audio init task create failed");
    } else {
        ESP_LOGI(TAG, "Audio init task started");
    }

    ESP_LOGI(TAG, "Wi-Fi init start");
    wifi_mgr_init();
    ESP_LOGI(TAG, "Wi-Fi init done");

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
        ui_set_subtitle("");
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

    const char* menu_items[] = {"Talk", "Settings"};
    const char* settings_items[] = {"Wi-Fi (Scan & connect)", "LCD Test", "Back"};

    while (1) {
        ui_set_nav_enabled(mode == APP_MODE_MENU || mode == APP_MODE_SETTINGS || mode == APP_MODE_WIFI_SCAN);
        if (!connected && captive_portal_has_credentials() && !captive_portal_is_running()) {
            captive_portal_clear_credentials();
            ui_set_state(UI_STATE_READY);
            ui_set_status("CONNECTING");
            ui_flush();
            connected = wifi_mgr_connect_blocking();
            if (connected) {
                ui_set_state(UI_STATE_READY);
                ui_set_status("READY");
                ui_set_subtitle("");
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
                if (ev.type == UI_EVENT_TAB) {
                    mode = APP_MODE_MENU;
                    menu_index = 0;
                    render_menu("MENU", menu_items, 2, menu_index, "Arrows (; , . /) + Enter, Backspace");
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
                        ui_set_subtitle("");
                        ui_set_state(UI_STATE_THINKING);
                        ui_set_status("THINKING");
                        net_client_stream_t stream = net_client_ask_stream(prompt);
                        if (!stream.ok) {
                            ui_set_state(UI_STATE_READY);
                            ui_set_status("SERVER ERR");
                            ui_set_subtitle("Check backend / Wi-Fi");
                            ui_set_input("");
                            ui_flush();
                            vTaskDelay(pdMS_TO_TICKS(1200));
                        } else {
                            char subtitle[192] = {0};
                            if (net_client_get_subtitle(&stream, subtitle, sizeof(subtitle))) {
                                ui_set_subtitle(subtitle);
                            } else {
                                ui_set_subtitle("(no subtitle)");
                            }
                            ui_set_state(UI_STATE_SPEAKING);
                            ui_set_status("SPEAKING");
                            audio_player_play_stream(&stream);
                        }
                        net_client_close(&stream);
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("READY");
                        prompt[0] = '\0';
                        ui_set_input(prompt);
                    }
                }
            } else if (mode == APP_MODE_MENU) {
                if (is_nav_up(&ev) && menu_index > 0) {
                    menu_index--;
                    render_menu("MENU", menu_items, 2, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (is_nav_down(&ev) && menu_index + 1 < 2) {
                    menu_index++;
                    render_menu("MENU", menu_items, 2, menu_index, "Arrows (; , . /) + Enter, Backspace");
                } else if (ev.type == UI_EVENT_BACKSPACE) {
                    mode = APP_MODE_TALK;
                    ui_set_state(UI_STATE_READY);
                    ui_set_status("READY");
                    ui_set_subtitle("");
                    ui_set_input(prompt);
                } else if (ev.type == UI_EVENT_ENTER) {
                    if (menu_index == 0) {
                        mode = APP_MODE_TALK;
                        ui_set_state(UI_STATE_READY);
                        ui_set_status("READY");
                        ui_set_subtitle("");
                        ui_set_input(prompt);
                    } else {
                        mode = APP_MODE_SETTINGS;
                        settings_index = 0;
                        render_menu("SETTINGS", settings_items, 3, settings_index, "Arrows (; , . /) + Enter, Backspace");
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
                    render_menu("MENU", menu_items, 2, menu_index, "Arrows (; , . /) + Enter, Backspace");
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
                        render_menu("MENU", menu_items, 2, menu_index, "Arrows (; , . /) + Enter, Backspace");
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
                                ui_set_subtitle("");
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
                        ui_set_subtitle("");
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
        ui_flush();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
