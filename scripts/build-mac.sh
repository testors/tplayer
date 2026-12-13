#!/bin/bash
# Builds a self-contained macOS app: build/dist/TPlayer.app with the wxWidgets, FFmpeg and libass dylibs
# and the ffmpeg tool used by "Encode Videos".
#   TPLAYER_BUNDLE_ID=my.bundle.id scripts/build-mac.sh   (bundle id override)
set -euo pipefail
cd "$(dirname "$0")/.."
BUILD=build
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release ${TPLAYER_BUNDLE_ID:+-DTPLAYER_BUNDLE_ID=$TPLAYER_BUNDLE_ID} >/dev/null
cmake --build "$BUILD" --target TPlayer
DIST="$BUILD/dist"
APP="$DIST/TPlayer.app"
rm -rf "$DIST"
mkdir -p "$DIST"
ditto "$BUILD/TPlayer.app" "$APP"
if FFMPEG="$(command -v ffmpeg)"; then
    cp "$(readlink -f "$FFMPEG")" "$APP/Contents/MacOS/ffmpeg"
    chmod u+w "$APP/Contents/MacOS/ffmpeg"
else
    echo "warning: ffmpeg tool not found; Encode Videos will look for it at run time" >&2
fi
# Every Homebrew library the executables use, recursively, into Contents/Frameworks.
FW="$APP/Contents/Frameworks"
mkdir -p "$FW"
for pass in 1 2 3 4 5 6 7 8; do
    changed=0
    while IFS= read -r f; do
        while read -r dep; do
            # One copy per real file: the same library is referred to by several names (libwx_baseu-3.3.dylib,
            # libwx_baseu-3.3.4.0.0.dylib); two copies would load twice.
            case "$dep" in
                /opt/homebrew/*|/usr/local/*) real="$(readlink -f "$dep")" ;;
                @rpath/*|@loader_path/*)
                    # Homebrew libraries referring to each other through rpaths.
                    cand="$(find /opt/homebrew/lib /opt/homebrew/opt/*/lib -maxdepth 1 -name "$(basename "$dep")" 2>/dev/null | head -1)"
                    if [[ -n "$cand" ]]; then real="$(readlink -f "$cand")"
                    elif [[ -f "$FW/$(basename "$dep")" ]]; then real="$FW/$(basename "$dep")"
                    else continue; fi ;;
                *) continue ;;
            esac
            name="$(basename "$real")"
            src="$real"
            if [[ ! -f "$FW/$name" ]]; then
                cp -L "$src" "$FW/$name"; chmod u+w "$FW/$name"
                install_name_tool -id "@executable_path/../Frameworks/$name" "$FW/$name" 2>/dev/null
            fi
            install_name_tool -change "$dep" "@executable_path/../Frameworks/$name" "$f" 2>/dev/null
            changed=1
        done < <(otool -L "$f" 2>/dev/null | tail -n +2 | awk '{print $1}')
    done < <(find "$APP/Contents" -type f \( -name '*.dylib' -o -perm -u+x \))
    [[ $changed == 0 ]] && break
done
leftover=$(find "$APP/Contents" -type f \( -name '*.dylib' -o -perm -u+x \) -exec otool -L {} \; 2>/dev/null \
    | grep -E '^\s+(/opt/homebrew/|/usr/local/|@rpath/|@loader_path/)' | sort -u || true)
if [[ -n "$leftover" ]]; then echo "error: unbundled libraries:"; echo "$leftover"; exit 1; fi
codesign --force --deep --sign - "$APP"
codesign --verify --deep "$APP"
echo "Built $APP ($(du -sh "$APP" | cut -f1))"
