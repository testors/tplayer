#!/bin/bash
# FFmpeg for the Windows package, with only what TPlayer uses, as static libraries: TPlayer.exe has everything
# linked in (scripts/build-windows.sh runs this and says why).
#
#   - The libraries TPlayer.exe and tplayer-verify.exe link (LGPL): every built-in decoder, demuxer, parser and
#     bitstream filter, libdav1d (AV1), D3D11VA, the PNG encoder (frame export) and the audio filters of playback
#     speed. No network, no devices (libavdevice), no other external library.
#   - ffmpeg.exe for Encode Videos (GPL), one file too: every built-in component (of the devices only lavfi, the
#     test sources) plus x264, x265, SVT-AV1 and Media Foundation.
#
#   build-ffmpeg-windows.sh CROSS     CROSS/llvm-mingw and CROSS/msys2 as build-windows.sh makes them
#   Output in CROSS/ffmpeg: root/clang64/ (bin/ffmpeg.exe, include/, lib/ static libraries and pkg-config files,
#   laid out as MSYS2's), manifest.json for third-party.py, ffmpeg.exe.libs (the libraries linked into
#   ffmpeg.exe, for third-party.py) and stamp: the build is skipped while this script, FFmpeg, the compiler and
#   the MSYS2 libraries it uses are unchanged.
set -euo pipefail
FFMPEG_VERSION=9.1
FFMPEG_SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
DEPS="dav1d libx264 x265 svt-av1 zlib libunwind"   # MSYS2 packages (mingw-w64-clang-x86_64-*) in ffmpeg.exe

CROSS="$(cd "$1" && pwd)"
OUT="$CROSS/ffmpeg"
MSYS2="$CROSS/msys2"
export PATH="$CROSS/llvm-mingw/bin:$PATH"

stamp="$( { cat "$0" "$(dirname "$0")/linked-libs.py"; x86_64-w64-mingw32-clang --version | sed -n 1p
           python3 -c 'import json, sys; m = json.load(open(sys.argv[1]))
for d in sys.argv[2:]: print(d, m["mingw-w64-clang-x86_64-" + d]["version"])' "$MSYS2/manifest.json" $DEPS
         } | python3 -c 'import hashlib, sys; print(hashlib.sha256(sys.stdin.buffer.read()).hexdigest()[:16])')"
if [[ -f "$OUT/stamp" && "$(cat "$OUT/stamp")" == "$stamp" ]]; then
    echo "FFmpeg $FFMPEG_VERSION for Windows: up to date ($OUT)"
    exit 0
fi

JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
W="$CROSS/ffmpeg-build"
rm -rf "$OUT" "$W" && mkdir -p "$OUT" "$W"
TAR="$CROSS/ffmpeg-$FFMPEG_VERSION.tar.xz"
if [[ ! -f "$TAR" ]]; then
    echo "Downloading FFmpeg $FFMPEG_VERSION..."
    curl -sSfL "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz" -o "$TAR.part" && mv "$TAR.part" "$TAR"
fi
sum=$(python3 -c 'import hashlib, sys; print(hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest())' "$TAR")
if [[ "$sum" != "$FFMPEG_SHA256" ]]; then echo "error: $TAR: sha256 $sum, expected $FFMPEG_SHA256" >&2; exit 1; fi
tar -xJf "$TAR" -C "$W"
S="$W/ffmpeg-$FFMPEG_VERSION"

# The MSYS2 libraries through their pkg-config files (prefix=/clang64 inside the MSYS2 folder).
export PKG_CONFIG_LIBDIR="$MSYS2/clang64/lib/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$MSYS2" PKG_CONFIG_PATH=
COMMON=(
    --enable-cross-compile --target-os=mingw32 --arch=x86_64 --cross-prefix=x86_64-w64-mingw32-
    --cc=x86_64-w64-mingw32-clang --cxx=x86_64-w64-mingw32-clang++ --pkg-config=pkg-config
    --prefix=/clang64
    # Nothing found by chance on the build machine: each external library and Windows API is named.
    --disable-autodetect --enable-w32threads --enable-zlib --enable-libdav1d --enable-d3d11va
    --disable-doc --disable-debug --disable-network
    --disable-protocols --enable-protocol=file,pipe
)
build() {  # build NAME configure-options...
    local name=$1; shift
    mkdir -p "$W/$name"
    echo "Building FFmpeg $FFMPEG_VERSION ($name)..."
    (cd "$W/$name" && "$S/configure" "${COMMON[@]}" "$@" > configure.log 2>&1) \
        || { tail -30 "$W/$name/configure.log"; tail -30 "$W/$name/ffbuild/config.log" 2>/dev/null; exit 1; }
    make -C "$W/$name" -j"$JOBS" > "$W/$name/make.log" 2>&1 || { grep -E 'error|Error' "$W/$name/make.log" | head -30; exit 1; }
}

build libs --disable-shared --enable-static --disable-programs --disable-avdevice \
    --disable-encoders --enable-encoder=png --disable-muxers \
    --disable-filters --enable-filter=abuffer,abuffersink,aformat,aresample,atempo,anull
make -C "$W/libs" install DESTDIR="$OUT/root" > "$W/libs/install.log" 2>&1

build program --disable-shared --enable-static --enable-gpl --disable-ffprobe --disable-ffplay \
    --disable-outdevs --disable-indevs --enable-indev=lavfi \
    --enable-libx264 --enable-libx265 --enable-libsvtav1 --enable-mediafoundation \
    --pkg-config-flags=--static --extra-ldflags="-static -Wl,-Xlink=/map:ffmpeg.map"
mkdir -p "$OUT/root/clang64/bin"
cp "$W/program/ffmpeg.exe" "$OUT/root/clang64/bin/ffmpeg.exe"
# For THIRD-PARTY.txt: the MSYS2 libraries linked into ffmpeg.exe (its own FFmpeg libraries are the program).
python3 "$(dirname "$0")/linked-libs.py" "$W/program/ffmpeg.map" "$MSYS2" "$OUT/root/clang64/lib" > "$OUT/ffmpeg.exe.libs"

# For THIRD-PARTY.txt: these files, their license and source.
python3 - "$OUT" "$FFMPEG_VERSION" <<'PY'
import json, os, sys
out, version = sys.argv[1], sys.argv[2]
libs = sorted("clang64/lib/" + f for f in os.listdir(os.path.join(out, "root/clang64/lib")) if f.endswith(".a"))
build = "built for TPlayer from the unmodified source: scripts/build-ffmpeg-windows.sh in TPlayer's source has the options"
src = f"https://ffmpeg.org/releases/ffmpeg-{version}.tar.xz"
json.dump({
    "ffmpeg (libraries)": {"version": version, "license": "LGPL-2.1-or-later", "source": [src, build], "files": libs},
    "ffmpeg (program)": {"version": version, "license": "GPL-2.0-or-later", "source": [src, build],
                         "files": ["clang64/bin/ffmpeg.exe"]},
}, open(os.path.join(out, "manifest.json"), "w"), indent=1)
PY
echo "$stamp" > "$OUT/stamp"
rm -rf "$W"
ls -l "$OUT/root/clang64/bin" "$OUT/root/clang64/lib"
