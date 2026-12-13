#!/bin/bash
# Windows / Linux icons from the macOS icon: resources/icons/tplayer{,-512}.png and resources/tplayer.ico.
# macOS only (sips). Run after scripts/make-icon.swift.
set -euo pipefail
cd "$(dirname "$0")/.."
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
sips -s format png resources/macos/AppIcon.icns --out "$T/icon_1024.png" >/dev/null
for n in 16 24 32 48 64 128 256 512; do sips -z $n $n "$T/icon_1024.png" --out "$T/icon_$n.png" >/dev/null; done
cp "$T/icon_256.png" resources/icons/tplayer.png
cp "$T/icon_512.png" resources/icons/tplayer-512.png
python3 - "$T" <<'PY'
import struct, sys
T = sys.argv[1]
sizes = [16, 24, 32, 48, 64, 128, 256]
data = [open(f"{T}/icon_{n}.png", "rb").read() for n in sizes]
entries, off = b"", 6 + 16 * len(sizes)
for n, d in zip(sizes, data):  # PNG-compressed ICO entries (Windows Vista+)
    entries += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), off)
    off += len(d)
open("resources/tplayer.ico", "wb").write(struct.pack("<HHH", 0, 1, len(sizes)) + entries + b"".join(data))
PY
echo "wrote resources/icons/*.png and resources/tplayer.ico"
