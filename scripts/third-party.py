#!/usr/bin/env python3
"""Writes THIRD-PARTY.txt for a package: every bundled library or program, the package it comes from, its version,
license and where to get the source code of exactly that version (GPL: FFmpeg, x264, x265 and others are bundled).

  third-party.py homebrew OUT VERSION < lines "bundled-file<TAB>/opt/homebrew/Cellar/<formula>/<version>/..."
  third-party.py msys2    OUT VERSION MSYS2-ROOT [MANIFEST...] < lines "bundled-file<TAB>file in it", e.g.
                          "TPlayer.exe<TAB>clang64/lib/libass.a" (a path in MSYS2-ROOT/manifest.json from
                          msys2-fetch.py, or in a MANIFEST of the same form plus "source": what was built here)
  third-party.py debian   OUT VERSION APPDIR < bundled file names, or "name<TAB>path" (looked up with dpkg); also
                          copies each package's copyright file into APPDIR/usr/share/doc
"""
import json, os, re, shutil, subprocess, sys
from collections import OrderedDict

mode, out, version = sys.argv[1], sys.argv[2], sys.argv[3]
lines = [l.rstrip("\n") for l in sys.stdin if l.strip()]
packages = OrderedDict()  # name -> {"version", "license", "source": [lines], "files": set}


def add(name, file, **info):
    p = packages.setdefault(name, {"files": set(), **info})
    p["files"].add(file)


if mode == "homebrew":
    for line in lines:
        file, real = line.split("\t")
        m = re.search(r"/Cellar/([^/]+)/([^/]+)/", real)
        if not m:
            sys.exit(f"not a Homebrew file: {real}")
        add(m.group(1), file, version=m.group(2), cellar=real[: m.end()])
    info = {f["name"]: f for f in json.loads(subprocess.run(
        ["brew", "info", "--json=v2", "--formula", *packages], capture_output=True, check=True, text=True).stdout)["formulae"]}
    for name, p in packages.items():
        # The formula as it was installed (url = the source of the installed version; patches, if any, are in it).
        rb = open(os.path.join(p["cellar"], ".brew", name + ".rb")).read()
        url = re.search(r'^\s*url "([^"]+)"', rb, re.M)
        f = info.get(name, {})
        p["license"] = f.get("license") or "see the formula"
        p["source"] = [url.group(1) if url else "(see the formula)",
                       "build: Homebrew formula https://github.com/Homebrew/homebrew-core/blob/HEAD/"
                       + f.get("ruby_source_path", f"Formula/{name}.rb") + " (its git history has this version)"]
    builder = "Homebrew (macOS), as Homebrew's bottles"

elif mode == "msys2":
    manifest = json.load(open(os.path.join(sys.argv[4], "manifest.json")))
    for extra in sys.argv[5:]:  # later ones win: what was built here replaces MSYS2's
        manifest.update(json.load(open(extra)))
    owner = {f.lower(): n for n, p in manifest.items() for f in p["files"]}
    for line in lines:
        file, path = line.split("\t")
        n = owner.get(path.lower())
        if not n:
            sys.exit(f"no package has {path} (in {file})")
        m = manifest[n]
        add(n, file, version=m["version"], license=m["license"].replace("spdx:", ""), source=m.get("source") or [
            f"https://repo.msys2.org/mingw/sources/{m['base']}-{m['version'].replace(':', '~')}.src.tar.zst",
            f"build: https://github.com/msys2/MINGW-packages/tree/master/{m['base']}"])
    builder = "MSYS2 (CLANG64), as MSYS2's binary packages, except where a package says otherwise"

elif mode == "debian":
    appdir = sys.argv[4]
    def q(*args):
        return subprocess.run(args, capture_output=True, text=True).stdout

    def dpkg_owner(base):
        # By name, not path: with merged /usr a file is packaged under /usr/lib or /lib.
        for line in q("dpkg", "-S", f"*/{base}").splitlines():
            owners, _, path = line.rpartition(": ")
            if owners and not line.startswith("diversion") and os.path.basename(path) == base:
                return owners.split(",")[0].strip()  # e.g. libavcodec60:amd64
        return None

    sonames = {}  # soname -> path, for libraries only their real file names are packaged as
    for line in q("ldconfig", "-p").splitlines():
        if " => " in line:
            sonames.setdefault(line.split()[0], line.split(" => ")[1].strip())
    unknown = []
    for line in lines:
        file, _, path = line.partition("\t")
        spec = dpkg_owner(os.path.basename(path) if path else file)
        if not spec and (path or file in sonames):
            spec = dpkg_owner(os.path.basename(os.path.realpath(path or sonames[file])))
        if not spec:
            unknown.append(file)
            continue
        pkg = spec.split(":")[0]
        bin_version, src, src_version = q("dpkg-query", "-W", "-f=${Version}\t${source:Package}\t${source:Version}",
                                          spec).split("\t")
        add(pkg, file, version=bin_version, license=f"usr/share/doc/{pkg}/copyright in this package", source=[
            f"source package {src} {src_version}: apt-get source {src}={src_version}",
            f"https://launchpad.net/ubuntu/+source/{src}/{src_version}"])
    for pkg in packages:
        copyright = f"/usr/share/doc/{pkg}/copyright"
        if os.path.exists(copyright):
            os.makedirs(appdir + os.path.dirname(copyright), exist_ok=True)
            shutil.copyfile(copyright, appdir + copyright)
        else:
            packages[pkg]["license"] = "see the source package"
    if unknown:
        print("warning: not from any package: " + ", ".join(unknown), file=sys.stderr)
    osr = dict(l.split("=", 1) for l in open("/etc/os-release").read().splitlines() if "=" in l)
    builder = osr.get("PRETTY_NAME", "the distribution").strip('"') + ", as its binary packages"

else:
    sys.exit(f"unknown mode {mode}")

with open(out, "w", newline="\n") as o:
    o.write(f"TPlayer {version}: third-party software in this package\n\n")
    o.write("TPlayer is free software under the GNU General Public License version 3 (LICENSE.txt).\n")
    o.write(f"Its source code: https://github.com/testors/tplayer/tree/v{version}\n\n")
    if mode == "msys2":
        o.write(f"Its executables have the libraries below linked in, unmodified, built by {builder}.\n")
        o.write("For each: package, version, license, the source code of that version, and the executables it is in.\n")
    else:
        o.write(f"This package also contains the libraries and programs below, unmodified, built by {builder}.\n")
        o.write("For each: package, version, license, the source code of that version, and its files here.\n")
    for name, p in sorted(packages.items()):
        o.write(f"\n{name} {p['version']}  ({p['license']})\n")
        for s in p["source"]:
            o.write(f"  {s}\n")
        o.write(("  in: " if mode == "msys2" else "  files: ") + ", ".join(sorted(p["files"])) + "\n")
print(f"{out}: {len(packages)} packages")
