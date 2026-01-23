import httpx
from ..settings import settings

async def llm_generate(prompt: str) -> str:
    # Minimal Ollama generate call (non-streaming)
    async with httpx.AsyncClient(timeout=60) as client:
        r = await client.post(
            f"{settings.ollama_base_url}/api/generate",
            json={"model": settings.ollama_model, "prompt": prompt, "stream": False},
        )
        r.raise_for_status()
        data = r.json()
        return (data.get("response") or "").strip() or "..."
