# Hardware

Voice Terminal is hardware-agnostic. We start with a reference target:

## Reference target (v0.1)
- M5Stack Cardputer Adv (ESP32-S3)

## Notes
- Talk mode requires stable I2S audio output (codec init, sample rate 16kHz)
- Wi‑Fi onboarding uses AP + captive portal
- Future: microSD for Recorder/Player

## TODO (for implementers)
- Confirm Cardputer Adv I2S/I2C pin map and codec init from official M5Stack examples
- Implement audio ring buffer + playback task to avoid underruns
