#!/bin/bash
# Cross-builds TPlayer for Windows x64 and packages a portable folder + zip:
#   llvm-mingw (clang, libc++, UCRT) against MSYS2 CLANG64 binary packages (wxWidgets, libass, ...) and an FFmpeg
#   with only what TPlayer uses, built here (scripts/build-ffmpeg-windows.sh).
#   Output: TPlayer-windows-x64/ and TPlayer-<version>-windows-x64.zip of it, with THIRD-PARTY.txt (the bundled
#   libraries and programs, their licenses and sources) in it and next to the zip.
#
#   scripts/build-windows.sh            on macOS or Linux: downloads the toolchain and packages into
#                                       build-windows/cross on first use, output in build-windows/
#   docker build -f docker/windows-cross.Dockerfile -t tplayer-windows-cross .
#   docker run --rm -v $PWD:/src:ro -v $OUT:/out tplayer-windows-cross /src/scripts/build-windows.sh
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(sed -n 's/^project(TPlayer VERSION \([0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
if [[ -d /opt/llvm-mingw && -d /opt/msys2 && -d /out ]]; then   # docker image
    CROSS=/opt OUT=/out
else
    OUT="$SRC/build-windows"
    CROSS="$OUT/cross"
    mkdir -p "$CROSS"
    LLVM_MINGW=20261202
    if [[ ! -x "$CROSS/llvm-mingw/bin/x86_64-w64-mingw32-clang++" ]]; then
        case "$(uname -s)-$(uname -m)" in
            Darwin-*) host=macos-universal ;;
            Linux-x86_64) host=ubuntu-22.04-x86_64 ;;
            Linux-aarch64) host=ubuntu-22.04-aarch64 ;;
        esac
        echo "Downloading llvm-mingw $LLVM_MINGW ($host)..."
        curl -sSfL "https://github.com/mstorsjo/llvm-mingw/releases/download/$LLVM_MINGW/llvm-mingw-$LLVM_MINGW-ucrt-$host.tar.xz" \
            | tar -xJ -C "$CROSS"
        mv "$CROSS"/llvm-mingw-$LLVM_MINGW-ucrt-$host "$CROSS/llvm-mingw"
    fi
    # TPlayer's libraries, and those FFmpeg is built against (build-ffmpeg-windows.sh).
    roots="wxwidgets3.3-msw libass zlib dav1d libx264 x265 svt-av1"
    if [[ ! -f "$CROSS/msys2/manifest.json" || "$(cat "$CROSS/msys2/roots.txt" 2>/dev/null)" != "$roots" ]]; then
        echo "Downloading MSYS2 packages..."
        rm -rf "$CROSS/msys2" && mkdir -p "$CROSS/msys2"
        python3 "$SRC/scripts/msys2-fetch.py" https://repo.msys2.org/mingw/clang64 "$CROSS/msys2" \
            $(for r in $roots; do echo "mingw-w64-clang-x86_64-$r"; done) > "$CROSS/msys2/packages.txt.tmp"
        mv "$CROSS/msys2/packages.txt.tmp" "$CROSS/msys2/packages.txt"
        echo "$roots" > "$CROSS/msys2/roots.txt"
    fi
fi
if [[ ! -f "$CROSS/msys2/manifest.json" ]]; then
    echo "error: $CROSS/msys2/manifest.json missing (rebuild the docker image)" >&2; exit 1
fi
export PATH="$CROSS/llvm-mingw/bin:$PATH"
# FFmpeg (built once, then while nothing changed skipped), laid over the MSYS2 tree as if it were its package.
"$SRC/scripts/build-ffmpeg-windows.sh" "$CROSS"
cp -R "$CROSS/ffmpeg/root/clang64/." "$CROSS/msys2/clang64/"
B="$OUT/build-win"
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$SRC/cmake/mingw-clang64.cmake" \
    -DMSYS2_ROOT="$CROSS/msys2" > "$OUT/cmake-win.log" 2>&1 || { tail -40 "$OUT/cmake-win.log"; exit 1; }
cmake --build "$B" 2>&1 | grep -E 'error|FAILED' || true
test -f "$B/TPlayer.exe"
PKG="$OUT/TPlayer-windows-x64"
BIN="$CROSS/msys2/clang64/bin"
rm -rf "$PKG" && mkdir -p "$PKG"
cp "$B/TPlayer.exe" "$B/tplayer-verify.exe" "$PKG/"
cp "$BIN/ffmpeg.exe" "$PKG/"                 # Encode Videos
# Every DLL the executables import, recursively, from the MSYS2 tree.
queue=("$PKG"/*.exe)
seen=" "
while ((${#queue[@]})); do
    f=${queue[0]}; queue=("${queue[@]:1}")
    for dll in $(llvm-objdump -p "$f" 2>/dev/null | awk '/DLL Name:/ {print $3}'); do
        key=$(echo "$dll" | tr '[:upper:]' '[:lower:]')
        [[ "$seen" == *" $key "* ]] && continue
        seen="$seen$key "
        src=$(find "$BIN" -maxdepth 1 -iname "$dll" | head -1)
        [[ -z "$src" ]] && continue   # Windows system DLL
        cp "$src" "$PKG/"
        queue+=("$PKG/$(basename "$src")")
    done
done
# Imports that are neither in the package nor Windows system DLLs would make TPlayer.exe fail to start.
missing=$(for f in $(find "$PKG" -iname '*.exe' -o -iname '*.dll'); do llvm-objdump -p "$f" | awk '/DLL Name:/ {print $3}'; done \
    | sort -fu | while read -r d; do
        ls "$PKG" | grep -qix "$d" && continue
        [[ -n "$(find "$BIN" -maxdepth 1 -iname "$d")" ]] && echo "$d"
    done)
if [[ -n "$missing" ]]; then echo "error: DLLs not packaged: $missing"; exit 1; fi
cp "$SRC/LICENSE" "$PKG/LICENSE.txt"
(cd "$PKG" && ls | grep -iE '\.(dll|exe)$' | grep -viE '^(TPlayer|tplayer-verify)\.exe$') \
    | python3 "$SRC/scripts/third-party.py" msys2 "$PKG/THIRD-PARTY.txt" "$VERSION" "$CROSS/msys2" \
        "$CROSS/ffmpeg/manifest.json"
cp "$PKG/THIRD-PARTY.txt" "$OUT/TPlayer-$VERSION-windows-x64-THIRD-PARTY.txt"
cat > "$PKG/README.txt" <<TXT
TPlayer for Windows (x64). Run TPlayer.exe. Encode Videos uses the bundled ffmpeg.exe.
Command line: TPlayer.exe [video...]   TPlayer.exe --encode FILES/FOLDERS...
Software rendering (no OpenGL): set TPLAYER_SOFTWARE=1.
TXT
ZIP="TPlayer-$VERSION-windows-x64.zip"
(cd "$OUT" && rm -f TPlayer-*windows-x64.zip && zip -qr "$ZIP" TPlayer-windows-x64)
echo "packaged: $(ls "$PKG" | wc -l | tr -d ' ') files, $(du -sh "$PKG" | cut -f1), $ZIP $(du -sh "$OUT/$ZIP" | cut -f1)"
file "$PKG/TPlayer.exe" 2>/dev/null || true
