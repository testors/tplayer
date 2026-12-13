# Windows x64 cross build: llvm-mingw (clang, libc++, UCRT) + MSYS2 CLANG64 binary packages
# (wxWidgets 3.3, FFmpeg, libass). scripts/build-windows.sh also runs without docker on macOS / Linux.
#   docker build -f docker/windows-cross.Dockerfile -t tplayer-windows-cross .
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8
ARG LLVM_MINGW=20261202
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl xz-utils zstd python3 cmake ninja-build pkg-config zip file \
    && rm -rf /var/lib/apt/lists/*
RUN ARCH=$(uname -m) && curl -sSL https://github.com/mstorsjo/llvm-mingw/releases/download/${LLVM_MINGW}/llvm-mingw-${LLVM_MINGW}-ucrt-ubuntu-22.04-${ARCH}.tar.xz \
      | tar -xJ -C /opt && mv /opt/llvm-mingw-* /opt/llvm-mingw
ENV PATH=/opt/llvm-mingw/bin:$PATH
COPY scripts/msys2-fetch.py /usr/local/bin/msys2-fetch.py
RUN mkdir -p /opt/msys2 && python3 /usr/local/bin/msys2-fetch.py https://repo.msys2.org/mingw/clang64 /opt/msys2 \
      mingw-w64-clang-x86_64-wxwidgets3.3-msw mingw-w64-clang-x86_64-ffmpeg mingw-w64-clang-x86_64-libass \
      mingw-w64-clang-x86_64-zlib mingw-w64-clang-x86_64-curl-winssl > /opt/msys2/packages.txt
WORKDIR /src
