#!/usr/bin/env python3
"""Turn saved Logic Arrows maps into flat cell files for the harness map benchmark.

    tests/map_cells.py OUTDIR map.json...      (only reads the maps)

Then: AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP=OUTDIR/name.cells with the harness, as in tests/run.sh.
Output: six little-endian int32 per arrow: x, y, type, rotation, flip, extra. Maps with cell
flags 0x20 and up (not decoded yet) are refused, not guessed at.
"""
import base64, json, os, struct, sys, zlib


def coord(u):                      # sign and magnitude
    return -(u & 0x7FFF) if u & 0x8000 else u


def parse(b):
    version, packed, chunks = struct.unpack_from("<HBH", b[:3] + b"\0\0")
    if version != 5:
        raise ValueError(f"map format {version}")
    if packed:
        b = b[:3] + zlib.decompress(b[3:])
    chunks, = struct.unpack_from("<H", b, 3)
    p, out = 5, []
    for _ in range(chunks):
        cx, cy = (coord(u) for u in struct.unpack_from("<HH", b, p))
        types = b[p + 4] + 1
        p += 5
        for _ in range(types):
            t, count = b[p], b[p + 1] + 1
            p += 2
            for _ in range(count):
                pos, fl = b[p], b[p + 1]
                p += 2
                extra = 0
                if fl & ~31 or fl & 24 == 16:
                    raise ValueError(f"cell flags {fl:#x}")
                if fl & 8:
                    extra, = struct.unpack_from("<H", b, p)
                    p += 2
                if fl & 16:        # script text; extra is its length
                    p += extra
                    extra = 0
                out.append((cx * 16 + (pos & 15), cy * 16 + (pos >> 4), t, fl & 3, fl >> 2 & 1, extra))
    if p != len(b):
        raise ValueError(f"{len(b) - p} bytes left over")
    return out


if __name__ == "__main__":
    for f in sys.argv[2:]:
        name = os.path.splitext(os.path.basename(f))[0]
        try:
            cells = parse(base64.b64decode(json.load(open(f))["data"]))
        except ValueError as e:
            print(f"{name}: skipped ({e})")
            continue
        with open(os.path.join(sys.argv[1], name + ".cells"), "wb") as o:
            for c in cells:
                o.write(struct.pack("<6i", *c))
        print(f"{name}: {len(cells)} arrows")
