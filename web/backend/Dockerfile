# LazyCoder Web backend (C++/Qt6). Builds with the Postgres SQL driver so
# chats land in PostgreSQL database `lazycoderweb` (see docker-compose.yml).
FROM debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config \
      qt6-base-dev libqt6sql6-psql zlib1g-dev \
  && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
 && cmake --build /build -j

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      libqt6core6 libqt6gui6 libqt6network6 libqt6sql6 \
      libqt6sql6-psql libqt6sql6-sqlite libgl1 libpq5 zlib1g fonts-inter \
  && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/lazycoder-web-backend /usr/local/bin/lazycoder-web-backend
EXPOSE 8788
ENV QT_QPA_PLATFORM=offscreen \
    LAZYCODER_WEB_PORT=8788
ENTRYPOINT ["/usr/local/bin/lazycoder-web-backend"]
