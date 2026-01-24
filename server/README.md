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

## Russian Language Support 🇷🇺

The server automatically detects Russian speech and responds in Russian:
1. STT auto-detects Russian or set `STT_LANGUAGE=ru`
2. Russian TTS voice used when detected (`PIPER_VOICE_RU` or `EDGE_VOICE_RU`)
3. Cyrillic text transliterated for LCD: "Привет" → "Privet"

**Quick setup:**
```sh
# Auto-detect language (recommended)
STT_LANGUAGE=

# Download Russian Piper voice
docker compose run --rm api python3 - <<'PY'
from piper import download
from pathlib import Path
voice = "ru_RU-dmitri-medium"
data_dir = Path("/voices")
data_dir.mkdir(parents=True, exist_ok=True)
voices = download.get_voices(data_dir, update_voices=True)
download.ensure_voice_exists(voice, [data_dir], data_dir, voices)
PY

# Set in docker-compose.yml
PIPER_VOICE_RU=ru_RU-dmitri-medium
```

## Configure
Environment variables:
- `STT_LANGUAGE` - empty for auto-detect, "ru" for Russian, "en" for English
- `STT_MODEL` - "base" (default), "small", "medium" for better Russian
- `PIPER_VOICE` - English voice
- `PIPER_VOICE_RU` - Russian voice (optional)
- `EDGE_VOICE` - default "en-US-ChristopherNeural"
- `EDGE_VOICE_RU` - default "ru-RU-DmitryNeural"
- `OLLAMA_BASE_URL` - default http://host.docker.internal:11434
- `OLLAMA_MODEL` - default ministral-3:8b
- `TTS_PROVIDER` - test|piper|edge

See full config in previous version or source code.
