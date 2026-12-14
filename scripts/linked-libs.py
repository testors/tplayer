#!/usr/bin/env python3
"""Prints the MSYS2 static libraries an executable has code from, as paths in the MSYS2 tree (clang64/lib/libass.a),
one a line, for third-party.py. Reads the link.exe-style map lld writes with -Wl,-Xlink=/map:FILE, which names the
origin of each symbol "library:object" (import libraries: "library:NAME.dll", left out).

  linked-libs.py MAP MSYS2-ROOT [SKIP-DIR]   libraries also in SKIP-DIR (built with the executable) are left out
"""
import os, re, sys

mapfile, root = sys.argv[1], sys.argv[2]
skip = set(os.listdir(sys.argv[3])) if len(sys.argv) > 3 else set()
libdir = os.path.join(root, "clang64", "lib")
names = set()
for line in open(mapfile, errors="replace"):
    m = re.search(r"\s([^\s:]+):(\S+)\s*$", line)
    if m and not m.group(2).lower().endswith(".dll"):
        names.add(m.group(1) + ".a")
for name in sorted(names):
    if name not in skip and os.path.isfile(os.path.join(libdir, name)):
        print("clang64/lib/" + name)
