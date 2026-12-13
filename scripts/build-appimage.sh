#!/bin/bash
# Builds TPlayer-<version>-linux-<arch>.AppImage with linuxdeploy and its GTK plugin: TPlayer, the ffmpeg tool used by
# "Encode Videos" and every library they use from the distribution's packages (except the base system's), with
# LICENSE, the copyright files of those packages and THIRD-PARTY.txt (also next to the AppImage).
#   scripts/build-appimage.sh [build-dir]       (default build; reuses a configured build dir)
# Needs the build packages of the README, the ffmpeg package, dpkg, curl, and for the GTK plugin libglib2.0-bin,
# librsvg2-common, shared-mime-info and desktop-file-utils. The AppImage runs on distributions with the glibc of
# the build system or newer.
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
B="$(realpath -m "${1:-$SRC/build}")"
VERSION="$(sed -n 's/^project(TPlayer VERSION \([0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
ARCH="$(uname -m)"
TOOLS="${TOOLS_DIR:-$B/appimage-tools}"
APPDIR="$B/AppDir"
NAME="TPlayer-$VERSION-linux-$ARCH"

cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$B" --target TPlayer
FFMPEG="$(command -v ffmpeg)" || { echo "error: the ffmpeg tool is not installed" >&2; exit 1; }

rm -rf "$APPDIR"
ICONS="$APPDIR/usr/share/icons/hicolor"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/applications" "$ICONS/256x256/apps" "$ICONS/512x512/apps" \
    "$APPDIR/usr/share/doc/tplayer"
cp "$B/TPlayer" "$APPDIR/usr/bin/TPlayer"
cp "$(readlink -f "$FFMPEG")" "$APPDIR/usr/bin/ffmpeg"
cp "$SRC/packaging/linux/tplayer.desktop" "$APPDIR/usr/share/applications/"
cp "$SRC/resources/icons/tplayer.png" "$ICONS/256x256/apps/tplayer.png"
cp "$SRC/resources/icons/tplayer-512.png" "$ICONS/512x512/apps/tplayer.png"
cp "$SRC/LICENSE" "$APPDIR/usr/share/doc/tplayer/LICENSE.txt"

mkdir -p "$TOOLS"
fetch() {
    [[ -x "$TOOLS/$1" ]] && return
    curl -fsSL -o "$TOOLS/$1" "$2"
    chmod +x "$TOOLS/$1"
}
fetch "linuxdeploy-$ARCH.AppImage" "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-$ARCH.AppImage"
fetch linuxdeploy-plugin-gtk.sh "https://raw.githubusercontent.com/linuxdeploy/linuxdeploy-plugin-gtk/master/linuxdeploy-plugin-gtk.sh"
export PATH="$TOOLS:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1   # CI runners and containers have no FUSE
export DEPLOY_GTK_VERSION=3         # wxGTK 3.2 uses GTK 3

"linuxdeploy-$ARCH.AppImage" --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/TPlayer" --executable "$APPDIR/usr/bin/ffmpeg" \
    --desktop-file "$APPDIR/usr/share/applications/tplayer.desktop" \
    --icon-file "$ICONS/256x256/apps/tplayer.png" --plugin gtk

# Licenses and sources of everything bundled: the packages' copyright files under usr/share/doc, THIRD-PARTY.txt.
{
    printf 'ffmpeg\t%s\n' "$(readlink -f "$FFMPEG")"
    find "$APPDIR/usr/lib" -name '*.so*' \( -type f -o -type l \) -printf '%f\n' | sort -u
} | python3 "$SRC/scripts/third-party.py" debian "$APPDIR/usr/share/doc/tplayer/THIRD-PARTY.txt" "$VERSION" "$APPDIR"
cp "$APPDIR/usr/share/doc/tplayer/THIRD-PARTY.txt" "$B/$NAME-THIRD-PARTY.txt"

cd "$B"
rm -f "$NAME.AppImage"
LDAI_OUTPUT="$NAME.AppImage" OUTPUT="$NAME.AppImage" LDAI_NO_APPSTREAM=1 NO_APPSTREAM=1 "linuxdeploy-$ARCH.AppImage" --appdir "$APPDIR" --output appimage
echo "Built $B/$NAME.AppImage ($(du -sh "$NAME.AppImage" | cut -f1))"
