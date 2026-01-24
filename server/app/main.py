from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import StreamingResponse
from pydantic import BaseModel
import io
import wave
import urllib.parse
import logging

logger = logging.getLogger(__name__)

from .settings import settings
from .providers.llm_ollama import llm_generate
from .providers.stt_whisper import stt_transcribe_pcm
from .providers.tts_edge import tts_to_pcm_stream
from .providers.tts_piper import prepare_piper_config, tts_piper_pcm_stream
from .providers.tts_test import tts_test_pcm_stream
from .utils import sanitize_for_lcd

app = FastAPI()

class AskReq(BaseModel):
    text: str
    device_id: str | None = None
    voice: str | None = None

def _sanitize_subtitle(text: str) -> str:
    """Sanitize subtitle for LCD display with UTF-8 support"""
    return sanitize_for_lcd(text, max_length=2000, transliterate=False)

def _select_voice_for_language(lang: str) -> tuple[str, str]:
    """
    Select appropriate voice based on detected language.
    Returns: (voice_name, provider_type)
    """
    if lang and lang.startswith("ru"):
        # Russian voice
        if settings.tts_provider == "piper" and settings.piper_voice_ru:
            return settings.piper_voice_ru, "piper"
        elif settings.tts_provider == "edge" and settings.edge_voice_ru:
            return settings.edge_voice_ru, "edge"
    
    # Default voice (English or configured default)
    if settings.tts_provider == "piper":
        return settings.piper_voice, "piper"
    elif settings.tts_provider == "edge":
        return settings.edge_voice, "edge"
    
    return "", settings.tts_provider

def _tts_stream(answer: str, subtitle: str, detected_language: str = "en") -> StreamingResponse:
    """
    Generate TTS audio stream with subtitle prefix in body.
    Format: [4 bytes text length][UTF-8 text][PCM audio stream...]
    """
    voice, provider = _select_voice_for_language(detected_language)
    
    if settings.tts_provider == "test":
        pcm_iter = tts_test_pcm_stream(
            text=answer,
            sample_rate=settings.audio_sample_rate,
            duration_s=settings.tts_test_duration_s,
            freq_hz=settings.tts_test_freq_hz,
            amp=settings.tts_test_amp,
            chunk_ms=settings.tts_test_chunk_ms,
        )
    elif settings.tts_provider == "piper":
        try:
            piper_cfg = prepare_piper_config(
                cmd=settings.piper_cmd,
                voice=voice,
                data_dir=settings.piper_data_dir,
                sample_rate=settings.audio_sample_rate,
                chunk_ms=settings.tts_chunk_ms,
            )
        except Exception as exc:
            raise HTTPException(status_code=500, detail=str(exc)) from exc
        pcm_iter = tts_piper_pcm_stream(text=answer, config=piper_cfg)
    elif settings.tts_provider == "edge":
        pcm_iter = tts_to_pcm_stream(
            text=answer,
            sample_rate=settings.audio_sample_rate,
        )
    else:
        raise RuntimeError(f"Unknown TTS_PROVIDER: {settings.tts_provider}")

    # Sanitize subtitle and prepare as binary prefix
    safe_subtitle = _sanitize_subtitle(subtitle)
    subtitle_bytes = safe_subtitle.encode('utf-8')
    subtitle_len = len(subtitle_bytes)
    
    # Prefix: 4-byte length (little-endian) + UTF-8 text
    prefix = subtitle_len.to_bytes(4, 'little') + subtitle_bytes
    
    def stream_with_subtitle():
        yield prefix
        yield from pcm_iter
    
    return StreamingResponse(
        stream_with_subtitle(),
        media_type="application/octet-stream",
    )

@app.get("/health")
def health():
    return {"status": "ok"}

@app.post("/v1/ask")
async def ask(req: AskReq):
    # 1) LLM text
    try:
        answer = await llm_generate(req.text)
    except Exception as exc:
        raise HTTPException(status_code=502, detail=f"Ollama unavailable: {exc}") from exc
    return _tts_stream(answer, answer)

@app.post("/v1/ask_audio")
async def ask_audio(request: Request):
    body = await request.body()
    if not body:
        raise HTTPException(status_code=400, detail="Empty audio")

    content_type = request.headers.get("content-type", "").lower()
    sample_rate = settings.audio_sample_rate
    pcm_bytes = body

    if "audio/wav" in content_type:
        try:
            with wave.open(io.BytesIO(body), "rb") as wf:
                if wf.getsampwidth() != 2 or wf.getnchannels() != 1:
                    raise HTTPException(status_code=400, detail="WAV must be 16-bit mono")
                sample_rate = wf.getframerate()
                pcm_bytes = wf.readframes(wf.getnframes())
        except HTTPException:
            raise
        except Exception as exc:
            raise HTTPException(status_code=400, detail=f"Invalid WAV: {exc}") from exc
    else:
        header_sr = request.headers.get("x-sample-rate")
        if header_sr:
            try:
                sample_rate = int(header_sr)
            except ValueError as exc:
                raise HTTPException(status_code=400, detail="Invalid X-Sample-Rate") from exc

    if sample_rate != settings.audio_sample_rate:
        raise HTTPException(status_code=400, detail=f"Unsupported sample rate: {sample_rate}")

    try:
        text, detected_lang = stt_transcribe_pcm(
            pcm_bytes=pcm_bytes,
            sample_rate=sample_rate,
            model_name=settings.stt_model,
            device=settings.stt_device,
            compute_type=settings.stt_compute_type,
            language=settings.stt_language or None,
        )
    except Exception as exc:
        raise HTTPException(status_code=500, detail=f"STT failed: {exc}") from exc

    if not text.strip():
        raise HTTPException(status_code=400, detail="No speech detected")

    try:
        answer = await llm_generate(text)
    except Exception as exc:
        raise HTTPException(status_code=502, detail=f"Ollama unavailable: {exc}") from exc

    subtitle = f"YOU: {text}\nAnswer: {answer}"
    return _tts_stream(answer, subtitle, detected_lang)
