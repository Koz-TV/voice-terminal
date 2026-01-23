# Protocol (MVP: HTTP)

## POST /v1/ask
Request JSON:
```json
{
  "device_id": "optional-string",
  "text": "user prompt",
  "voice": "optional voice id",
  "format": {
    "codec": "pcm16",
    "sample_rate": 16000,
    "channels": 1
  }
}
```

Response:
- HTTP 200
- `Content-Type: application/octet-stream`
- `Transfer-Encoding: chunked`
- Body: **raw PCM16LE bytes** (mono 16kHz)

Optional headers:
- `X-Text`: short subtitle (first ~180 chars)
- `X-Request-Id`: trace id

## GET /health
Returns:
```json
{ "status": "ok" }
```
