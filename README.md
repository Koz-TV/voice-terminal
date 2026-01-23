# Voice Terminal

**Voice Terminal** is an open-source, voice-first AI terminal platform for small devices (ESP32-S3 first).  
It can act as a thin client for LLM + speech services, plus a portable recorder/player.

- **Talk** (MVP): type → LLM → streamed TTS audio playback
- **Recorder** (later): one-press WAV recording to microSD
- **Player** (later): play WAV/MP3 from microSD

This repo is **hardware-agnostic**. We ship a **reference target** for **M5Stack Cardputer Adv (ESP32‑S3)** first, but the goal is to support multiple ESP32-S3 devices.

Project site: **voiceterminal.dev**

## MVP (v0.1)
Firmware (ESP-IDF):
- Wi‑Fi onboarding via captive portal (AP + web UI)
- Keyboard text → `POST /v1/ask` → **stream PCM16 mono 16kHz** → speaker
- Minimal UI: READY / THINKING / SPEAKING + subtitle (optional)

Server (self-host, Docker):
- `/v1/ask`: accepts text, calls LLM, generates TTS, streams PCM chunks immediately
- Providers: **Ollama** (default) + optional OpenAI; TTS via Piper (default) or test sine wave
- Real speech supported via Piper (self-host)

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

Test streaming (sine wave):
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

## Docs
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- [`docs/PROTOCOL.md`](docs/PROTOCOL.md)
- [`docs/UX.md`](docs/UX.md)
- [`docs/HARDWARE.md`](docs/HARDWARE.md)

## Verification status
- Server: verified (health, chunked stream, 502 behavior)
- Firmware: build NOT verified (ESP-IDF not installed in runner), device tests NOT verified (hardware not present)

## License
Suggested (adjust to your preference):
- Firmware: **Apache-2.0**
- Server: **AGPL-3.0** (keeps self-host open; managed service can stay proprietary)

> Note: This repo includes an Apache-2.0 LICENSE file placeholder. Update copyright headers.
