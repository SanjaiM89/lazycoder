# LazyCoder sandbox image: runs untrusted Python tasks for one user.
# Built once:  docker build -t lazycoder-sandbox:latest web/sandbox
# Containers are created per task by the backend with --rm, so nothing stays
# running between tasks.
FROM python:3.12-slim

RUN pip install --no-cache-dir \
      reportlab==4.2.5 \
      openpyxl==3.1.5 \
      python-docx==1.1.2 \
      python-pptx==1.0.2 \
      pillow==11.0.0 \
      matplotlib==3.9.3 \
      pandas==2.2.3

RUN useradd --create-home --uid 1000 sandbox
USER 1000:1000
ENV HOME=/tmp \
    PYTHONDONTWRITEBYTECODE=1 \
    MPLCONFIGDIR=/tmp/matplotlib
WORKDIR /workspace
CMD ["python3"]
