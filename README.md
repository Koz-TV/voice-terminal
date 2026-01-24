# Voice Terminal

**Voice Terminal** is an open-source, voice-first AI terminal platform for small devices (ESP32-S3 first).
It can act as a thin client for LLM + speech services, plus a portable recorder/player.

- **Talk**: type → LLM → streamed TTS audio playback
- **Recorder**: one-press WAV recording to microSD (up to 2 min)
- **Player**: play WAV/MP3 from microSD with file browser

This repo is **hardware-agnostic**. We ship a **reference target** for **M5Stack Cardputer Adv (ESP32-S3)** first, but the goal is to support multiple ESP32-S3 devices.

Project site: **voiceterminal.dev**

## Features

### Talk Mode
- Wi-Fi onboarding via captive portal (AP + web UI)
- Keyboard text → `POST /v1/ask` → streamed PCM16 mono → speaker
- UI: status bar + subtitle display (UTF-8, Cyrillic support)

### Recorder Mode
- One-press recording to microSD
- 16-bit mono WAV, 16kHz
- Timestamp-based filenames (`REC_YYYYMMDD_HHMMSS.wav`)
- Max duration: 2 minutes

### Player Mode
- File browser for SD card navigation
- WAV and MP3 playback (VBR supported via Helix decoder)
- Volume control (`-`/`+` keys)
- Progress display with accurate duration

## Quick start (Self-host server)
1. Install Docker
2. `cd server && docker compose up --build`
3. Check `http://localhost:8080/health` → `{"status":"ok"}`

Defaults: `OLLAMA_MODEL=ministral-3:8b`, `TTS_PROVIDER=piper`.

Example env:
```sh
TTS_PROVIDER=piper
PIPER_VOICE=en_US-lessac-medium
```

Test streaming:
```sh
curl -X POST http://localhost:8080/v1/ask \
  -H 'Content-Type: application/json' \
  -d '{"text":"hello"}' \
  --output out.pcm
```
Play on desktop:
```sh
ffplay -f s16le -ar 16000 -ac 1 out.pcm
```

## Quick start (Firmware)
See [`firmware/README.md`](firmware/README.md)

Build & flash:
```sh
./flash-monitor.sh  # auto-detects USB port
```

## Docs
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- [`docs/PROTOCOL.md`](docs/PROTOCOL.md)
- [`docs/UX.md`](docs/UX.md)
- [`docs/HARDWARE.md`](docs/HARDWARE.md)

## License
- Firmware: **Apache-2.0**
- Server: **AGPL-3.0** (keeps self-host open; managed service can stay proprietary)
