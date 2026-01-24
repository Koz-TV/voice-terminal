# Hardware

Voice Terminal is hardware-agnostic. We start with a reference target:

## Reference target (v0.1)
- M5Stack Cardputer Adv (ESP32-S3)

## Notes
- Talk mode requires stable I2S audio output (codec init, sample rate 16kHz)
- Wi‑Fi onboarding uses AP + captive portal
- Future: microSD for Recorder/Player

## Cardputer Adv pin map (from M5Unified/M5GFX examples)
- I2C (internal): SDA `GPIO8`, SCL `GPIO9` (ES8311 + keyboard)
- ES8311 I2C address: `0x18`
- I2S (speaker): BCK `GPIO41`, WS/LRCK `GPIO43`, DOUT `GPIO42` (I2S port 1)
- I2S (mic ADC): BCK `GPIO41`, WS `GPIO43`, DIN `GPIO46` (I2S port 0, ES8311 ADC)
- Keyboard (TCA8418): I2C `0x34`, INT `GPIO11`
- START button (push-to-talk): `GPIO0` (verify on hardware)
- LCD (ST7789): MOSI `GPIO35`, SCLK `GPIO36`, DC `GPIO34`, CS `GPIO37`, RST `GPIO33`, BL `GPIO38`
- LCD panel: 135x240, offset X=52, Y=40, rotation=1 (landscape)
