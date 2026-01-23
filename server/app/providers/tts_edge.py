def tts_to_pcm_stream(text: str, sample_rate: int):
    # Placeholder generator: yields silence.
    # Codex: replace with real TTS producing PCM16 mono at `sample_rate`.
    chunk = (b"\x00\x00" * 1600)  # 100ms silence at 16kHz
    for _ in range(30):
        yield chunk
