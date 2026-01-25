#pragma once

/**
 * Board configuration for ESP-ADF integration.
 * M5Stack Cardputer Adv (ESP32-S3 + ES8311)
 */

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "app_config.h"

// ES8311 Codec Configuration
#define BOARD_ES8311_I2C_ADDR       APP_ES8311_I2C_ADDR
#define BOARD_ES8311_I2C_PORT       APP_I2C_PORT
#define BOARD_ES8311_I2C_SCL        APP_I2C_SCL
#define BOARD_ES8311_I2C_SDA        APP_I2C_SDA

// I2S TX (Speaker) Configuration
#define BOARD_I2S_TX_PORT           APP_I2S_TX_PORT
#define BOARD_I2S_TX_BCK            APP_I2S_TX_BCK
#define BOARD_I2S_TX_WS             APP_I2S_TX_WS
#define BOARD_I2S_TX_DOUT           APP_I2S_TX_DOUT

// I2S RX (Microphone) Configuration
#define BOARD_I2S_RX_PORT           APP_I2S_MIC_PORT
#define BOARD_I2S_RX_BCK            APP_I2S_MIC_BCK
#define BOARD_I2S_RX_WS             APP_I2S_MIC_WS
#define BOARD_I2S_RX_DIN            APP_I2S_MIC_DIN

// Audio Format Configuration
#define BOARD_AUDIO_SAMPLE_RATE     APP_PCM_SAMPLE_RATE     // 16000 Hz
#define BOARD_AUDIO_BITS            16
#define BOARD_AUDIO_CHANNELS        APP_PCM_CHANNELS        // 1 (mono)

// I2S DMA Configuration
#define BOARD_I2S_DMA_BUFFER_COUNT  6
#define BOARD_I2S_DMA_BUFFER_SIZE   160                     // 10ms at 16kHz mono

// Ring buffer sizes
#define BOARD_RINGBUF_SIZE          (32 * 1024)             // 32KB ring buffer
