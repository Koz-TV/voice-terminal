#!/bin/bash
set -e

echo "=== Downloading Russian Piper voice ==="
echo "This will download ru_RU-dmitri-medium voice (~50MB)"
echo ""

# Create voices directory
mkdir -p voices

# Download Russian voice
docker compose run --rm api python3 - <<'PYTHON'
from piper import download
from pathlib import Path

voice = "ru_RU-dmitri-medium"
data_dir = Path("/voices")
data_dir.mkdir(parents=True, exist_ok=True)

print(f"Downloading {voice}...")
voices = download.get_voices(data_dir, update_voices=True)
download.ensure_voice_exists(voice, [data_dir], data_dir, voices)

print(f"\n✅ Successfully downloaded {voice}")
print(f"Files in /voices:")
import os
for f in os.listdir(data_dir):
    print(f"  - {f}")
PYTHON

echo ""
echo "=== Voice download complete! ==="
echo ""
echo "To test Russian speech:"
echo "  docker compose up --build"
echo ""
echo "Then speak in Russian to the device, or test with:"
echo "  curl -X POST http://localhost:8080/v1/ask \\"
echo "    -H 'Content-Type: application/json' \\"
echo "    -d '{\"text\":\"Привет мир\"}' \\"
echo "    --output test_ru.pcm"
echo "  ffplay -f s16le -ar 16000 -ac 1 test_ru.pcm"
