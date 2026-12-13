#!/usr/bin/env python3
"""Downloads MSYS2 packages with all their dependencies and extracts them (Windows cross builds).
   msys2-fetch.py REPO_URL DEST pkg1 pkg2 ...   e.g. https://repo.msys2.org/mingw/clang64 build-windows/msys2 ..."""
import io, os, re, subprocess, sys, tarfile, urllib.request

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
for n in sorted(need):
    fn = pkgs[n]["FILENAME"][0]
    data = urllib.request.urlopen(f"{repo}/{fn}").read()
    tar = subprocess.run(["zstd", "-dc"], input=data, capture_output=True, check=True).stdout if fn.endswith(".zst") else data
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        t.extractall(dest, members=[m for m in t.getmembers() if not m.name.startswith(".")], filter="fully_trusted")
    print("  ", fn)
