from fastapi import FastAPI
from fastapi.responses import StreamingResponse
from pydantic import BaseModel

from .settings import settings
from .providers.llm_ollama import llm_generate
from .providers.tts_edge import tts_to_pcm_stream

app = FastAPI()

class AskReq(BaseModel):
    text: str
    device_id: str | None = None

@app.get("/health")
def health():
    return {"status": "ok"}

@app.post("/v1/ask")
async def ask(req: AskReq):
    # 1) LLM text
    answer = await llm_generate(req.text)

    # 2) TTS -> PCM stream generator
    pcm_iter = tts_to_pcm_stream(
        text=answer,
        sample_rate=settings.audio_sample_rate,
    )

    return StreamingResponse(
        pcm_iter,
        media_type="application/octet-stream",
        headers={"X-Text": answer[:180]},
    )
