#!/bin/bash
export LLM_PROVIDER=ollama
export OLLAMA_BASE_URL=http://localhost:11434
export OLLAMA_MODEL=ministral-3:8b
export TTS_PROVIDER=edge
export AUDIO_SAMPLE_RATE=16000
export STT_LANGUAGE=ru
export EDGE_VOICE_RU=ru-RU-DmitryNeural

python3 -m uvicorn app.main:app --host 0.0.0.0 --port 8080
