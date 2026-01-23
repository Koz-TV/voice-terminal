#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "wifi_mgr.h"
#include "captive_portal.h"
#include "ui.h"
#include "net_client.h"
#include "audio_player.h"

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) {
        // handle NVS init error
    }

    ui_init();
    audio_player_init();
    wifi_mgr_init();

    if (!wifi_mgr_has_credentials()) {
        ui_set_status("SETUP WIFI");
        captive_portal_start();
    }

    ui_set_status("CONNECTING");
    wifi_mgr_connect_blocking();
    ui_set_status("READY");
    ui_set_subtitle("");

    while (1) {
        char text[512] = {0};
        if (ui_poll_text_submit(text, sizeof(text))) {
            ui_set_status("THINKING");
            net_client_stream_t stream = net_client_ask_stream(text);
            if (stream.ok) {
                char subtitle[192] = {0};
                if (net_client_get_subtitle(&stream, subtitle, sizeof(subtitle))) {
                    ui_set_subtitle(subtitle);
                }
                ui_set_status("SPEAKING");
                audio_player_play_stream(&stream);
            }
            net_client_close(&stream);
            ui_set_subtitle("");
            ui_set_status("READY");
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
