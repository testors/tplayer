#!/bin/bash
# Builds a self-contained macOS app: build/dist/TPlayer.app with the wxWidgets, FFmpeg and libass dylibs
# and the ffmpeg tool used by "Encode Videos", and build/dist/TPlayer-<version>-macos-<arch>.zip of it, with
# THIRD-PARTY.txt (the bundled Homebrew packages, their licenses and sources) in the app and next to the zip.
#   TPLAYER_BUNDLE_ID=my.bundle.id scripts/build-mac.sh   (bundle id override)
# Homebrew libraries are built for the macOS they were installed on: the bundle runs on that macOS or later.
# Info.plist then says so; on CI (CI set), a bundle that needs a newer macOS than Info.plist's is an error.
set -euo pipefail
cd "$(dirname "$0")/.."
BUILD=build
VERSION="$(sed -n 's/^project(TPlayer VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release ${TPLAYER_BUNDLE_ID:+-DTPLAYER_BUNDLE_ID=$TPLAYER_BUNDLE_ID} >/dev/null
cmake --build "$BUILD" --target TPlayer
DIST="$BUILD/dist"
APP="$DIST/TPlayer.app"
rm -rf "$DIST"
mkdir -p "$DIST"
ditto "$BUILD/TPlayer.app" "$APP"
SOURCES="$BUILD/bundled-files.txt"   # bundled file <TAB> the Homebrew file it is a copy of
: > "$SOURCES"
if FFMPEG="$(command -v ffmpeg)"; then
    cp "$(readlink -f "$FFMPEG")" "$APP/Contents/MacOS/ffmpeg"
    printf 'ffmpeg\t%s\n' "$(readlink -f "$FFMPEG")" >> "$SOURCES"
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
                printf '%s\t%s\n' "$name" "$src" >> "$SOURCES"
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
# The oldest macOS that every binary in the bundle loads on.
PLIST="$APP/Contents/Info.plist"
TARGET="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$PLIST")"
NEED="$TARGET"
NEWER=""
while IFS= read -r f; do
    v="$(otool -l "$f" | awk '/LC_BUILD_VERSION/ { x = 1 } x && $1 == "minos" { print $2; exit }')"
    [[ -z "$v" ]] && continue
    if [[ "$(printf '%s\n%s\n' "$TARGET" "$v" | sort -V | tail -1)" != "$TARGET" ]]; then
        NEWER="$NEWER  $(basename "$f"): macOS $v"$'\n'
        NEED="$(printf '%s\n%s\n' "$NEED" "$v" | sort -V | tail -1)"
    fi
done < <(find "$APP/Contents" -type f \( -name '*.dylib' -o -perm -u+x \))
if [[ "$NEED" != "$TARGET" ]]; then
    if [[ -n "${CI:-}" ]]; then printf 'error: binaries need a newer macOS than %s:\n%s' "$TARGET" "$NEWER"; exit 1; fi
    echo "warning: the Homebrew libraries need macOS $NEED (Info.plist: $TARGET); the bundle says $NEED" >&2
    /usr/libexec/PlistBuddy -c "Set :LSMinimumSystemVersion $NEED" "$PLIST"
fi
cp LICENSE "$APP/Contents/Resources/LICENSE.txt"
ARCH="$(uname -m)"
python3 scripts/third-party.py homebrew "$APP/Contents/Resources/THIRD-PARTY.txt" "$VERSION" < "$SOURCES"
cp "$APP/Contents/Resources/THIRD-PARTY.txt" "$DIST/TPlayer-$VERSION-macos-$ARCH-THIRD-PARTY.txt"
codesign --force --deep --sign - "$APP"
codesign --verify --deep "$APP"
ZIP="$DIST/TPlayer-$VERSION-macos-$ARCH.zip"
ditto -c -k --keepParent "$APP" "$ZIP"
echo "Built $APP ($(du -sh "$APP" | cut -f1), macOS $NEED or later), $ZIP ($(du -sh "$ZIP" | cut -f1))"
