# Linux build / test environment (Debian trixie: wxWidgets 3.2 GTK 3, FFmpeg 7.1, libass 0.17).
#   docker build -f docker/linux-dev.Dockerfile -t tplayer-linux-dev .
FROM debian:trixie
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates \
      libwxgtk3.2-dev libwxgtk-gl3.2-dev libgtk-3-dev libgl-dev \
      libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev libavfilter-dev \
      libass-dev zlib1g-dev libasound2-dev libpulse-dev \
      xvfb xauth libgl1-mesa-dri fonts-noto-cjk fonts-dejavu-core locales \
      ffmpeg file \
    && sed -i 's/# ko_KR.UTF-8/ko_KR.UTF-8/' /etc/locale.gen && locale-gen \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
