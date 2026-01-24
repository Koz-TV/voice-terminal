FROM python:3.11-slim

WORKDIR /app
COPY requirements.txt .
RUN apt-get update \
  && apt-get install -y --no-install-recommends espeak-ng libgomp1 \
  && rm -rf /var/lib/apt/lists/* \
  && pip install --no-cache-dir -r requirements.txt

COPY app ./app
EXPOSE 8080
CMD ["uvicorn", "app.main:app", "--host", "0.0.0.0", "--port", "8080"]
