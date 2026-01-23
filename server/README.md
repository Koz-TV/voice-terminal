# Voice Terminal Server (Self-host)

Provides:
- `POST /v1/ask`: text -> LLM -> TTS -> **stream PCM16 mono 16kHz**
- `GET /health`

This is the self-hostable backend for the Voice Terminal firmware.

## Run
- `docker compose up --build`

## Quick test
```sh
curl -X POST http://localhost:8080/v1/ask \
  -H 'Content-Type: application/json' \
  -d '{"text":"hello"}' \
  --output out.pcm
ffplay -f s16le -ar 16000 -ac 1 out.pcm
```

## Configure
Environment variables (docker compose):
- `LLM_PROVIDER` (ollama|openai)
- `OLLAMA_BASE_URL` (default http://host.docker.internal:11434)
- `OLLAMA_MODEL` (default ministral-3:8b)
- `TTS_PROVIDER` (test|piper|edge)
- `AUDIO_SAMPLE_RATE` (default 16000)

### TTS providers
Default is `TTS_PROVIDER=test` (deterministic 2–3s sine wave, good for firmware bring-up).

For real speech, set `TTS_PROVIDER=piper` and provide:
- `PIPER_CMD` (default `python3 -m piper`)
- `PIPER_MODEL` (voice name or path)
- `PIPER_DATA_DIR` (optional)

> Note: Piper outputs raw PCM at the voice model’s native sample rate. Set `AUDIO_SAMPLE_RATE` accordingly.
