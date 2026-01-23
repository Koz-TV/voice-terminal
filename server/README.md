# Voice Terminal Server (Self-host)

Provides:
- `POST /v1/ask`: text -> LLM -> TTS -> **stream PCM16 mono 16kHz**
- `GET /health`

This is the self-hostable backend for the Voice Terminal firmware.

## Run
- `docker compose up --build`

## Configure
Environment variables (docker compose):
- `LLM_PROVIDER` (ollama|openai)
- `OLLAMA_BASE_URL` (default http://host.docker.internal:11434)
- `TTS_PROVIDER` (edge|piper)
- `AUDIO_SAMPLE_RATE` (default 16000)

> Note: TTS streaming is a placeholder in this skeleton; Codex should implement real streaming PCM.
