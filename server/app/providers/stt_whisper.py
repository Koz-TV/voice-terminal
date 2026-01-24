from __future__ import annotations

from functools import lru_cache
from typing import Optional

import numpy as np
from faster_whisper import WhisperModel


@lru_cache(maxsize=1)
def _load_model(model_name: str, device: str, compute_type: str) -> WhisperModel:
    return WhisperModel(model_name, device=device, compute_type=compute_type)


def stt_transcribe_pcm(
    pcm_bytes: bytes,
    sample_rate: int,
    model_name: str,
    device: str,
    compute_type: str,
    language: Optional[str] = None,
) -> tuple[str, str]:
    """
    Transcribe PCM audio to text.
    Returns: (transcribed_text, detected_language)
    """
    if sample_rate != 16000:
        raise ValueError(f"Unsupported sample rate: {sample_rate}")
    if not pcm_bytes:
        raise ValueError("Empty audio")
    min_samples = int(sample_rate * 0.2)
    if len(pcm_bytes) < min_samples * 2:
        return "", "unknown"
    audio = np.frombuffer(pcm_bytes, dtype=np.int16).astype(np.float32) / 32768.0
    if audio.size == 0:
        return "", "unknown"
    peak = float(np.max(np.abs(audio)))
    if peak < 0.005:
        return "", "unknown"
    model = _load_model(model_name, device, compute_type)
    try:
        segments, info = model.transcribe(
            audio,
            language=language or None,
            beam_size=1,
            vad_filter=True,
        )
    except ValueError as exc:
        if "empty sequence" in str(exc).lower():
            return "", "unknown"
        raise
    text = " ".join(seg.text.strip() for seg in segments).strip()
    detected_lang = info.language if hasattr(info, 'language') else "unknown"
    return text, detected_lang
