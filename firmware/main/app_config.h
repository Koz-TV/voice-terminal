#pragma once

// Defaults; overridden by NVS after provisioning.
#define APP_DEFAULT_BACKEND_URL "http://192.168.1.10:8080"

// Talk mode audio format
#define APP_PCM_SAMPLE_RATE 16000
#define APP_PCM_CHANNELS 1

// Networking
#define APP_NET_RX_CHUNK 2048

// TODO: set actual reference target pin map for I2S/I2C + codec init.
// Keep placeholders for now; derive from official M5Stack Cardputer Adv examples.
