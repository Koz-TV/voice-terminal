import math
from array import array
from typing import Iterable


def tts_test_pcm_stream(
    text: str,
    sample_rate: int,
    duration_s: float,
    freq_hz: float,
    amp: float,
    chunk_ms: int,
) -> Iterable[bytes]:
    del text
    total_samples = max(1, int(duration_s * sample_rate))
    chunk_samples = max(1, int(sample_rate * (chunk_ms / 1000.0)))
    amplitude = int(max(0.0, min(1.0, amp)) * 32767)
    phase = 0.0
    phase_step = (2.0 * math.pi * freq_hz) / sample_rate

    for start in range(0, total_samples, chunk_samples):
        count = min(chunk_samples, total_samples - start)
        buf = array("h")
        for _ in range(count):
            sample = int(amplitude * math.sin(phase))
            phase += phase_step
            if phase >= 2.0 * math.pi:
                phase -= 2.0 * math.pi
            buf.append(sample)
        yield buf.tobytes()
