#pragma once
#include "driver/gpio.h"
#include "driver/i2c_types.h"
#include "driver/spi_master.h"

// Defaults; overridden by NVS after provisioning.
#define APP_DEFAULT_BACKEND_URL "http://192.168.1.18:8080"
#define APP_DEFAULT_AP_SSID "VoiceTerminal"
#define APP_DEFAULT_AP_PASS ""

// Talk mode audio format
#define APP_PCM_SAMPLE_RATE 16000
#define APP_PCM_CHANNELS 1

// Networking
#define APP_NET_RX_CHUNK 2048
#define APP_HTTP_TIMEOUT_MS 60000

// Push-to-talk recording
#define APP_RECORD_MIN_MS 300
#define APP_RECORD_MAX_MS 120000  // 2 minutes max (RAM buffer)
#define APP_RECORD_CHUNK_BYTES 1024
#define APP_MIC_GAIN 1
#define APP_MIC_AGC_TARGET 12000
#define APP_MIC_AGC_MAX_GAIN 16
#define APP_MIC_AGC_MIN_PEAK 200
#define APP_CHAT_HISTORY_BYTES 4096

// SD Card (SPI mode) - for future use
#define APP_SD_MISO GPIO_NUM_39
#define APP_SD_MOSI GPIO_NUM_14
#define APP_SD_SCLK GPIO_NUM_40
#define APP_SD_CS GPIO_NUM_12
#define APP_SD_MOUNT_POINT "/sdcard"

// ES8311 ADC tuning (Cardputer Adv)
#define APP_ES8311_ADC_PGA 0x10
#define APP_ES8311_ADC_VOLUME 0xBF

// Buttons (Cardputer Adv BtnGO/START is typically GPIO0; verify on hardware)
#define APP_BTN_START GPIO_NUM_0
#define APP_BTN_START_ACTIVE_LEVEL 0

// Reference target: M5Stack Cardputer Adv (ESP32-S3 + ES8311)
// Pin map derived from M5Unified/M5GFX official examples.
#define APP_I2C_PORT I2C_NUM_0
#define APP_I2C_SCL GPIO_NUM_9
#define APP_I2C_SDA GPIO_NUM_8
#define APP_I2C_FREQ_HZ 400000

#define APP_ES8311_I2C_ADDR 0x18

// Speaker (ES8311) I2S
#define APP_I2S_TX_PORT I2S_NUM_1
#define APP_I2S_TX_BCK GPIO_NUM_41
#define APP_I2S_TX_WS GPIO_NUM_43
#define APP_I2S_TX_DOUT GPIO_NUM_42

// Mic (ES8311 ADC) I2S RX (Cardputer Adv)
#define APP_I2S_MIC_PORT I2S_NUM_0
#define APP_I2S_MIC_BCK GPIO_NUM_41
#define APP_I2S_MIC_WS GPIO_NUM_43
#define APP_I2S_MIC_DIN GPIO_NUM_46

#define APP_KB_I2C_ADDR 0x34
#define APP_KB_INT_PIN GPIO_NUM_11

#define APP_LCD_HOST SPI3_HOST
#define APP_LCD_MOSI GPIO_NUM_35
#define APP_LCD_SCLK GPIO_NUM_36
#define APP_LCD_DC GPIO_NUM_34
#define APP_LCD_CS GPIO_NUM_37
#define APP_LCD_RST GPIO_NUM_33
#define APP_LCD_BL GPIO_NUM_38
#define APP_LCD_PANEL_WIDTH 135
#define APP_LCD_PANEL_HEIGHT 240
#define APP_LCD_OFFSET_X 52
#define APP_LCD_OFFSET_Y 40
#define APP_LCD_ROTATION 1
#define APP_LCD_SWAP_XY 1
#define APP_LCD_MIRROR_X 1
#define APP_LCD_MIRROR_Y 0
#define APP_LCD_VIEW_WIDTH (APP_LCD_SWAP_XY ? APP_LCD_PANEL_HEIGHT : APP_LCD_PANEL_WIDTH)
#define APP_LCD_VIEW_HEIGHT (APP_LCD_SWAP_XY ? APP_LCD_PANEL_WIDTH : APP_LCD_PANEL_HEIGHT)
