# Architecture

## High-level
Voice Terminal is a **thin client** on a small device (ESP32-S3):

- Captures user input (keyboard now; mic later)
- Sends requests to a backend over Wi‑Fi (later LTE)
- Plays back **streamed audio** responses immediately for low latency

The backend provides:
- LLM inference (Ollama / OpenAI)
- TTS generation (edge‑tts / Piper)
- (later) STT (Whisper) for voice input
- Streams PCM chunks to the device

## Why PCM streaming for Talk mode
- Lowest device complexity (no decode required)
- Playback can start as soon as first bytes arrive
- Format: **PCM16LE**, mono, 16kHz

MP3/WAV decoding can be added later for Player mode.

## Modes
- **Talk**: prompt → LLM → TTS → PCM stream → speaker
- **Recorder** (later): record WAV to SD
- **Player** (later): play WAV/MP3 from SD

## Future
- WebSocket protocol for partial text + audio chunks
- Device pairing + optional managed endpoint
- LTE transport (PPP) for supported hardware
