from fastapi import FastAPI, HTTPException
from fastapi.responses import StreamingResponse
from pydantic import BaseModel

from .settings import settings
from .providers.llm_ollama import llm_generate
from .providers.tts_edge import tts_to_pcm_stream
from .providers.tts_piper import prepare_piper_config, tts_piper_pcm_stream
from .providers.tts_test import tts_test_pcm_stream

app = FastAPI()

class AskReq(BaseModel):
    text: str
    device_id: str | None = None
    voice: str | None = None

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

    # 2) TTS -> PCM stream generator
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
                voice=settings.piper_voice,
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

    subtitle = answer[:180]
    subtitle = subtitle.encode("latin-1", "replace").decode("latin-1")
    subtitle = "".join(ch if (ch >= " " and ch != "\x7f") else " " for ch in subtitle)

    return StreamingResponse(
        pcm_iter,
        media_type="application/octet-stream",
        headers={"X-Text": subtitle},
    )
