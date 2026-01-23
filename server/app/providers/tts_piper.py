import os
import shlex
import subprocess
from dataclasses import dataclass
from typing import Iterable


@dataclass(frozen=True)
class PiperConfig:
    argv: list[str]
    sample_rate: int
    chunk_bytes: int


def prepare_piper_config(
    cmd: str,
    voice: str,
    data_dir: str,
    sample_rate: int,
    chunk_ms: int,
) -> PiperConfig:
    if not voice:
        raise RuntimeError("PIPER_VOICE is required when TTS_PROVIDER=piper")

    argv = shlex.split(cmd)
    if not argv:
        raise RuntimeError("PIPER_CMD is empty")

    resolved_voice = _resolve_voice_path(voice, data_dir)
    argv += ["-m", resolved_voice]
    _validate_output_args(argv)
    if "--output-raw" not in argv and "--output_raw" not in argv and "-f" not in argv and "--output-file" not in argv:
        argv.append("--output-raw")
    if data_dir:
        argv += ["--data-dir", data_dir]

    chunk_ms = max(20, min(100, int(chunk_ms)))
    chunk_bytes = int(sample_rate * 2 * (chunk_ms / 1000.0))
    if chunk_bytes <= 0:
        chunk_bytes = 1600

    return PiperConfig(argv=argv, sample_rate=sample_rate, chunk_bytes=chunk_bytes)


def _validate_output_args(argv: list[str]) -> None:
    for flag in ("-f", "--output-file", "--output_file"):
        if flag in argv:
            try:
                value = argv[argv.index(flag) + 1]
            except IndexError as exc:
                raise RuntimeError(f"{flag} requires a value") from exc
            if value != "-":
                raise RuntimeError("PIPER_CMD must write audio to stdout (use -f -)")
    for flag in ("-d", "--output-dir", "--output_dir"):
        if flag in argv:
            raise RuntimeError("PIPER_CMD must write audio to stdout (remove --output-dir)")


def tts_piper_pcm_stream(text: str, config: PiperConfig) -> Iterable[bytes]:
    proc = subprocess.Popen(
        config.argv,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    assert proc.stdin is not None
    assert proc.stdout is not None
    assert proc.stderr is not None
    proc.stdin.write(text.encode("utf-8"))
    proc.stdin.close()

    stdout = proc.stdout
    first = stdout.read(12)
    if _is_wav_header(first):
        yield from _iter_wav_stream(stdout, first, config.chunk_bytes, config.sample_rate)
    else:
        yield from _iter_raw_stream(stdout, first, config.chunk_bytes)

    stderr = proc.stderr.read()
    rc = proc.wait()
    if rc != 0:
        raise RuntimeError(f"piper failed (rc={rc}): {stderr.decode('utf-8', 'ignore')}")


def _resolve_voice_path(voice: str, data_dir: str) -> str:
    if os.path.isabs(voice) or voice.endswith(".onnx") or "/" in voice:
        if os.path.exists(voice):
            return voice
        raise RuntimeError(f"PIPER_VOICE not found: {voice}")

    candidates = []
    if data_dir:
        candidates.append(os.path.join(data_dir, f"{voice}.onnx"))
    candidates.append(os.path.join(os.getcwd(), f"{voice}.onnx"))

    for candidate in candidates:
        if os.path.exists(candidate):
            return candidate

    raise RuntimeError(
        f"PIPER_VOICE not found: {voice}.onnx (download a voice and set PIPER_DATA_DIR)"
    )


def _is_wav_header(buf: bytes) -> bool:
    return len(buf) >= 12 and buf[0:4] == b"RIFF" and buf[8:12] == b"WAVE"


def _iter_raw_stream(stdout, first: bytes, chunk_bytes: int) -> Iterable[bytes]:
    buffer = bytearray(first)
    while buffer:
        chunk = bytes(buffer[:chunk_bytes])
        del buffer[:chunk_bytes]
        if chunk:
            yield chunk
    while True:
        chunk = stdout.read(chunk_bytes)
        if not chunk:
            break
        yield chunk


def _iter_wav_stream(stdout, first: bytes, chunk_bytes: int, expected_rate: int) -> Iterable[bytes]:
    buffer = bytearray(first)
    fmt_rate = None
    fmt_channels = None
    fmt_bits = None

    def read_exact(count: int) -> bytes:
        while len(buffer) < count:
            chunk = stdout.read(count - len(buffer))
            if not chunk:
                break
            buffer.extend(chunk)
        if len(buffer) < count:
            raise RuntimeError("piper WAV output truncated")
        out = bytes(buffer[:count])
        del buffer[:count]
        return out

    read_exact(12)
    data_size = None
    while True:
        header = read_exact(8)
        chunk_id = header[:4]
        chunk_size = int.from_bytes(header[4:8], "little")
        if chunk_id == b"fmt ":
            fmt = read_exact(chunk_size)
            if len(fmt) < 16:
                raise RuntimeError("piper WAV fmt chunk too short")
            audio_format = int.from_bytes(fmt[0:2], "little")
            fmt_channels = int.from_bytes(fmt[2:4], "little")
            fmt_rate = int.from_bytes(fmt[4:8], "little")
            fmt_bits = int.from_bytes(fmt[14:16], "little")
            if audio_format != 1:
                raise RuntimeError("piper WAV output is not PCM")
        elif chunk_id == b"data":
            data_size = chunk_size
            break
        else:
            if chunk_size:
                read_exact(chunk_size)
        if chunk_size % 2 == 1:
            read_exact(1)

    if fmt_rate != expected_rate or fmt_channels != 1 or fmt_bits != 16:
        raise RuntimeError(
            f"piper WAV format mismatch: {fmt_rate}Hz {fmt_channels}ch {fmt_bits}bit"
        )

    remaining = data_size if data_size is not None else 0
    while remaining > 0:
        if buffer:
            take = min(len(buffer), min(chunk_bytes, remaining))
            chunk = bytes(buffer[:take])
            del buffer[:take]
            remaining -= take
            if chunk:
                yield chunk
            continue
        chunk = stdout.read(min(chunk_bytes, remaining))
        if not chunk:
            break
        remaining -= len(chunk)
        yield chunk
