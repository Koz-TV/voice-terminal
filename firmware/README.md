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

## Flash layout
Default partition table is in `firmware/partitions.csv` (8MB flash, 4MB app, spiffs).

## MVP audio format
Talk mode expects **PCM16 mono 16kHz** stream from the backend.
On boot, the device plays a short 200ms beep to confirm the speaker works.
Push-to-talk records **PCM16 mono 16kHz** from the mic.

## Wi-Fi provisioning (captive portal)
On first boot the device starts an AP named `VoiceTerminal-XXXX`.
Connect and open `http://192.168.4.1` to enter SSID/password.

## On-device Wi-Fi picker
Press `Tab` to open the menu, then `Settings -> Wi-Fi (Scan & connect)`.
Use the arrow-printed keys to navigate (`;` up, `,` left, `.` down, `/` right), press `Enter` to select.

## LCD test pattern
Press `Tab`, then `Settings -> LCD Test`. Press `Backspace` to exit.

## Reference target (Cardputer Adv)
Pins are defined in `firmware/main/app_config.h`:
- ES8311 I2C: SDA `GPIO8`, SCL `GPIO9`, addr `0x18`
- I2S: BCK `GPIO41`, WS `GPIO43`, DOUT `GPIO42`
- I2S (mic ADC): BCK `GPIO41`, WS `GPIO43`, DIN `GPIO46` (I2S port 0, ES8311 ADC)
- START button (push-to-talk): `GPIO0` (verify on hardware)
- LCD (ST7789): MOSI `GPIO35`, SCLK `GPIO36`, DC `GPIO34`, CS `GPIO37`, RST `GPIO33`, BL `GPIO38`
- Keyboard (TCA8418): I2C `0x34`, INT `GPIO11`

## Verification TODO
- Run `idf.py build` on a machine with ESP-IDF v5.x installed
- Verify on Cardputer Adv: captive portal, boot beep, sine playback, X-Text subtitle

## Known issues / TODO (v0.1)
- Captive portal auto-open polish (iOS/Android probes)
- HTTPD 431 spam from captive checks
- Wi-Fi SSID scan list UX (manual entry only for now)
- UI alignment / screen clearing
- Flash size set to 2MB (should be 8MB)

## Targets (planned)
Later split per device:
- `targets/cardputer-adv/`
- `targets/esp32s3-generic/`
