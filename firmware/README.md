# Voice Terminal Firmware (ESP-IDF)

## Requirements
- ESP-IDF v5.x
- USB-C cable
- ESP32-S3 target device (Cardputer Adv reference)

## Build & flash
From `firmware/`:
- `idf.py set-target esp32s3`
- `idf.py build`
- `idf.py -p /dev/cu.usbmodemXXXX flash monitor`

## MVP audio format
Talk mode expects **PCM16 mono 16kHz** stream from the backend.

## Targets (planned)
Later split per device:
- `targets/cardputer-adv/`
- `targets/esp32s3-generic/`
