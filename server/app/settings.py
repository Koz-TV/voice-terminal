from pydantic import BaseModel
import os

class Settings(BaseModel):
    llm_provider: str = os.getenv("LLM_PROVIDER", "ollama")
    ollama_base_url: str = os.getenv("OLLAMA_BASE_URL", "http://localhost:11434")
    tts_provider: str = os.getenv("TTS_PROVIDER", "edge")
    audio_sample_rate: int = int(os.getenv("AUDIO_SAMPLE_RATE", "16000"))

settings = Settings()
