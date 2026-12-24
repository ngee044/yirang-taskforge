# yirang-taskforge Python 인터페이스 — FastAPI + uvicorn
FROM python:3.12-slim AS runtime

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1

WORKDIR /app

COPY pyproject.toml ./
COPY src ./src

RUN pip install --no-cache-dir . \
    && useradd --create-home --shell /usr/sbin/nologin taskforge

USER taskforge

EXPOSE 8081

# 본문 전송이 멈춘 연결은 스스로 끝나지 않으므로 종료를 기다리는 시간을 제한합니다.
CMD ["uvicorn", "app.main:app", "--host", "0.0.0.0", "--port", "8081", "--app-dir", "src", "--timeout-graceful-shutdown", "5"]
