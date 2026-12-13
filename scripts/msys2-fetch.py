#!/usr/bin/env python3
"""Downloads MSYS2 packages with all their dependencies and extracts them (Windows cross builds), and writes
DEST/manifest.json: each package's version, base (source package), license, URL and files (third-party.py).
   msys2-fetch.py REPO_URL DEST pkg1 pkg2 ...   e.g. https://repo.msys2.org/mingw/clang64 build-windows/msys2 ..."""
import io, json, os, re, subprocess, sys, tarfile, urllib.request

repo, dest, roots = sys.argv[1].rstrip('/'), sys.argv[2], sys.argv[3:]
env = os.path.basename(repo)  # clang64
db = urllib.request.urlopen(f"{repo}/{env}.db").read()
raw = subprocess.run(["zstd", "-dc"], input=db, capture_output=True, check=True).stdout
pkgs, provides = {}, {}
with tarfile.open(fileobj=io.BytesIO(raw)) as t:
    for m in t.getmembers():
        if not m.name.endswith("/desc"):
            continue
        fields, key = {}, None
        for line in t.extractfile(m).read().decode().splitlines():
            if line.startswith("%") and line.endswith("%"):
                key = line.strip("%"); fields[key] = []
            elif line and key:
                fields[key].append(line)
        name = fields["NAME"][0]
        pkgs[name] = fields
        for p in fields.get("PROVIDES", []):
            provides.setdefault(re.split(r"[<>=]", p)[0], name)

def resolve(dep):
    n = re.split(r"[<>=]", dep)[0]
    return n if n in pkgs else provides.get(n)

need, todo = set(), list(roots)
while todo:
    n = resolve(todo.pop())
    if not n or n in need:
        continue
    need.add(n)
    todo += pkgs[n].get("DEPENDS", [])
print(f"{len(need)} packages")
os.makedirs(dest, exist_ok=True)
manifest = {}
for n in sorted(need):
    fn = pkgs[n]["FILENAME"][0]
    data = urllib.request.urlopen(f"{repo}/{fn}").read()
    tar = subprocess.run(["zstd", "-dc"], input=data, capture_output=True, check=True).stdout if fn.endswith(".zst") else data
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        members = [m for m in t.getmembers() if not m.name.startswith(".")]
        # filter= (Python 3.12, and 3.8-3.11 security releases) silences the 3.14 default; older Pythons lack it.
        t.extractall(dest, members=members, **({"filter": "fully_trusted"} if hasattr(tarfile, "fully_trusted_filter") else {}))
    p = pkgs[n]
    manifest[n] = {"version": p["VERSION"][0], "base": p.get("BASE", [n])[0], "license": " ".join(p.get("LICENSE", [])),
                   "url": p.get("URL", [""])[0], "files": [m.name for m in members if m.isfile()]}
    print("  ", fn)
with open(os.path.join(dest, "manifest.json"), "w") as f:
    json.dump(manifest, f, indent=1)
