#!/usr/bin/env bash
# Build the release zips into dist/<version>/: arrowmods (Windows, Linux) and the mod pack.
set -eu
cd "$(dirname "$0")/.."
ver=$(sed -n 's/^#define AM_VERSION "\(.*\)"/\1/p' src/arrowmods.c)
make -s -C src
python3 - "$ver" <<'P'
import os, sys, zipfile
ver = sys.argv[1]; out = f"dist/{ver}"; os.makedirs(out, exist_ok=True)
def tree(d, to): return [(os.path.join(r, f), os.path.join(to, os.path.relpath(os.path.join(r, f), d))) for r, _, fs in os.walk(d) for f in sorted(fs)]
common = [("src/INSTALL.txt", "INSTALL.txt"), ("LICENSE", "LICENSE"), ("THIRD_PARTY.md", "THIRD_PARTY.md"), ("src/mods/README.md", "mods/README.md")] + tree("src/mods/greenarrows", "mods/greenarrows")
packs = {f"arrowmods-{ver}-windows.zip": [("src/build/windows/dwmapi.dll", "dwmapi.dll")] + common,
         f"arrowmods-{ver}-linux.zip": [("src/build/linux/arrowmods.so", "arrowmods.so")] + common,
         f"arrowmods-modpack-{ver}.zip": tree("modpack", "mods") }
for name, files in packs.items():
    with zipfile.ZipFile(f"{out}/{name}", "w", zipfile.ZIP_DEFLATED) as z:
        for a, b in files: z.write(a, "MODPACK.md" if b == "mods/README.md" and a.startswith("modpack") else b)
    print(f"{out}/{name}", os.path.getsize(f"{out}/{name}"), "bytes,", len(files), "files")
P
