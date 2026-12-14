#!/bin/bash
# Cross-builds TPlayer for Windows x64 and packages a portable folder + zip:
#   llvm-mingw (clang, libc++, UCRT) against MSYS2 CLANG64 binary packages (wxWidgets, libass, ...) and an FFmpeg
#   with only what TPlayer uses, built here (scripts/build-ffmpeg-windows.sh), all linked statically: the package
#   is TPlayer.exe, ffmpeg.exe (Encode Videos) and tplayer-verify.exe, no DLLs. Windows Defender holds each
#   executable file it has not seen before for seconds when it is first loaded; v2.0.1, with 43 DLLs, took tens of
#   seconds to show its window the first time (Defender's record: about 3 s for each new DLL).
#   Output: TPlayer-windows-x64/ and TPlayer-<version>-windows-x64.zip of it, with THIRD-PARTY.txt (the libraries
#   linked in, their licenses and sources) in it and next to the zip.
#
#   scripts/build-windows.sh            on macOS or Linux: downloads the toolchain and packages into
#                                       build-windows/cross on first use, output in build-windows/
#   docker build -f docker/windows-cross.Dockerfile -t tplayer-windows-cross .
#   docker run --rm -v $PWD:/src:ro -v $OUT:/out tplayer-windows-cross /src/scripts/build-windows.sh
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(sed -n 's/^project(TPlayer VERSION \([0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
LLVM_MINGW=20261202   # and in docker/windows-cross.Dockerfile
if [[ -d /opt/llvm-mingw && -d /opt/msys2 && -d /out ]]; then   # docker image
    CROSS=/opt OUT=/out
else
    OUT="$SRC/build-windows"
    CROSS="$OUT/cross"
    mkdir -p "$CROSS"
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
# Every library is linked in: an import of a DLL from the MSYS2 tree means one was not (the DLL is not packaged).
dlls=$(for f in "$PKG"/*.exe; do llvm-objdump -p "$f" | awk -v f="${f##*/}" '/DLL Name:/ {print f ": " $3}'; done \
    | while read -r exe dll; do [[ -n "$(find "$BIN" -maxdepth 1 -iname "$dll")" ]] && echo "$exe $dll"; done || true)
if [[ -n "$dlls" ]]; then echo "error: DLLs imported, not linked in: $dlls"; exit 1; fi
cp "$SRC/LICENSE" "$PKG/LICENSE.txt"
# THIRD-PARTY.txt: the MSYS2 libraries the linker maps show code from, FFmpeg, and the compiler's runtime.
llvm=$(x86_64-w64-mingw32-clang --version | sed -n 's/.*clang version \([0-9][0-9.]*\).*/\1/p')
cat > "$B/toolchain.json" <<JSON
{"llvm-mingw": {"version": "$LLVM_MINGW (LLVM $llvm)",
  "license": "Apache-2.0 WITH LLVM-exception; mingw-w64 runtime: ZPL-2.1, MIT and public domain",
  "source": ["https://github.com/mstorsjo/llvm-mingw/releases/tag/$LLVM_MINGW",
             "the compiler's runtime, in each executable: LLVM's libc++, libc++abi and compiler-rt, the mingw-w64 CRT"],
  "files": ["<runtime>"]}}
JSON
{
    for exe in TPlayer.exe tplayer-verify.exe ffmpeg.exe; do printf '%s\t<runtime>\n' "$exe"; done
    for exe in TPlayer.exe tplayer-verify.exe; do
        python3 "$SRC/scripts/linked-libs.py" "$B/$exe.map" "$CROSS/msys2" | sed "s/^/$exe\t/"
    done
    printf 'ffmpeg.exe\tclang64/bin/ffmpeg.exe\n'
    sed 's/^/ffmpeg.exe\t/' "$CROSS/ffmpeg/ffmpeg.exe.libs"
} | python3 "$SRC/scripts/third-party.py" msys2 "$PKG/THIRD-PARTY.txt" "$VERSION" "$CROSS/msys2" \
        "$CROSS/ffmpeg/manifest.json" "$B/toolchain.json"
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
