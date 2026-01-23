import shlex
import subprocess
from typing import Iterable


def tts_piper_pcm_stream(
    text: str,
    cmd: str,
    model: str,
    data_dir: str,
) -> Iterable[bytes]:
    if not model:
        raise RuntimeError("PIPER_MODEL is required when TTS_PROVIDER=piper")

    argv = shlex.split(cmd)
    if not argv:
        raise RuntimeError("PIPER_CMD is empty")

    argv += ["-m", model, "--output-raw"]
    if data_dir:
        argv += ["--data-dir", data_dir]

    proc = subprocess.Popen(
        argv,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    assert proc.stdin is not None
    assert proc.stdout is not None
    assert proc.stderr is not None
    proc.stdin.write(text.encode("utf-8"))
    proc.stdin.close()

    while True:
        chunk = proc.stdout.read(4096)
        if not chunk:
            break
        yield chunk

    stderr = proc.stderr.read()
    rc = proc.wait()
    if rc != 0:
        raise RuntimeError(f"piper failed (rc={rc}): {stderr.decode('utf-8', 'ignore')}")
