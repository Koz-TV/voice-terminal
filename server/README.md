# Voice Terminal Server (Self-host)

Provides:
- `POST /v1/ask`: text -> LLM -> TTS -> **stream PCM16 mono 16kHz**
- `POST /v1/ask_audio`: audio -> STT -> LLM -> TTS -> **stream PCM16 mono 16kHz**
- `GET /health`

This is the self-hostable backend for the Voice Terminal firmware.

## Run
- `docker compose up --build`

## Quick test
If you have a Piper voice installed and configured (see below):
```sh
curl -X POST http://localhost:8080/v1/ask \
  -H 'Content-Type: application/json' \
  -d '{"text":"hello"}' \
  --output out.pcm
ffplay -f s16le -ar 16000 -ac 1 out.pcm
```
For a deterministic sine test tone:
```sh
TTS_PROVIDER=test docker compose up --build
```
For audio input (PCM16LE mono 16kHz):
```sh
curl -X POST http://localhost:8080/v1/ask_audio \
  -H 'Content-Type: audio/pcm' \
  -H 'X-Sample-Rate: 16000' \
  --data-binary @input.pcm \
  --output out.pcm
```

## Configure
Environment variables (docker compose):
- `LLM_PROVIDER` (ollama|openai)
- `OLLAMA_BASE_URL` (default http://host.docker.internal:11434)
- `OLLAMA_MODEL` (default ministral-3:8b)
- `TTS_PROVIDER` (test|piper|edge)
- `AUDIO_SAMPLE_RATE` (default 16000)
- `TTS_CHUNK_MS` (default 50)
- `PIPER_VOICE` (voice id or path to `.onnx`)
- `PIPER_DATA_DIR` (directory containing voices)
- `PIPER_CMD` (default `python3 -m piper`)
- `STT_MODEL` (default `base`)
- `STT_LANGUAGE` (default auto)
- `STT_DEVICE` (default `cpu`)
- `STT_COMPUTE_TYPE` (default `int8`)

### TTS providers
Default is `TTS_PROVIDER=piper` (real speech). Use `TTS_PROVIDER=test` for a deterministic 2–3s sine wave when debugging.

### STT (audio input)
`/v1/ask_audio` uses **faster-whisper** on CPU. The first request downloads the model if missing. Configure with `STT_MODEL` (e.g. `base`, `small`) and optional `STT_LANGUAGE`.

### Piper setup (self-host speech)
1) Download a voice model (16kHz recommended):
```sh
mkdir -p voices
docker compose run --rm api python3 - <<'PY'
from piper import download
from pathlib import Path
voice = "en_US-lessac-medium"
data_dir = Path("/voices")
data_dir.mkdir(parents=True, exist_ok=True)
voices = download.get_voices(data_dir, update_voices=True)
download.ensure_voice_exists(voice, [data_dir], data_dir, voices)
print("downloaded", voice)
PY
```

2) Set env vars:
- `PIPER_VOICE` (voice id like `en_US-lessac-medium` or path to `.onnx`)
- `PIPER_DATA_DIR` (path with downloaded voices)
- `PIPER_CMD` (default `python3 -m piper`)
  - must write audio to stdout (avoid `-f <file>`; use `-f -` if needed)

3) Run:
```sh
docker compose up --build
```

> Note: Piper outputs raw PCM at the voice model’s native sample rate. Use a 16kHz voice or set `AUDIO_SAMPLE_RATE` to match.
