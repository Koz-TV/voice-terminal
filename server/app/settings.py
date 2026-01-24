from pydantic import BaseModel
import os

class Settings(BaseModel):
    llm_provider: str = os.getenv("LLM_PROVIDER", "ollama")
    ollama_base_url: str = os.getenv("OLLAMA_BASE_URL", "http://localhost:11434")
    ollama_model: str = os.getenv("OLLAMA_MODEL", "ministral-3:8b")
    tts_provider: str = os.getenv("TTS_PROVIDER", "piper")
    audio_sample_rate: int = int(os.getenv("AUDIO_SAMPLE_RATE", "16000"))
    tts_chunk_ms: int = int(os.getenv("TTS_CHUNK_MS", "50"))
    tts_test_duration_s: float = float(os.getenv("TTS_TEST_DURATION_S", "2.5"))
    tts_test_freq_hz: float = float(os.getenv("TTS_TEST_FREQ_HZ", "440.0"))
    tts_test_amp: float = float(os.getenv("TTS_TEST_AMP", "0.25"))
    tts_test_chunk_ms: int = int(os.getenv("TTS_TEST_CHUNK_MS", "50"))
    piper_cmd: str = os.getenv("PIPER_CMD", "python3 -m piper")
    piper_voice: str = os.getenv("PIPER_VOICE", os.getenv("PIPER_MODEL", ""))
    piper_voice_ru: str = os.getenv("PIPER_VOICE_RU", "")  # Russian voice
    piper_data_dir: str = os.getenv("PIPER_DATA_DIR", "")
    stt_model: str = os.getenv("STT_MODEL", "base")
    stt_language: str = os.getenv("STT_LANGUAGE", "")  # Empty = auto-detect, "ru" = Russian, "en" = English
    stt_device: str = os.getenv("STT_DEVICE", "cpu")
    stt_compute_type: str = os.getenv("STT_COMPUTE_TYPE", "int8")
    edge_voice: str = os.getenv("EDGE_VOICE", "en-US-ChristopherNeural")
    edge_voice_ru: str = os.getenv("EDGE_VOICE_RU", "ru-RU-DmitryNeural")  # Russian voice for edge-tts

settings = Settings()
