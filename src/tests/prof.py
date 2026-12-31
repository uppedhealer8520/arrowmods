#!/usr/bin/env python3
"""Report an AM_PROF file: tests/prof.py samples.txt [game binary] [harness.so]"""
import bisect, collections, os, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))
bins = {"la": sys.argv[2] if len(sys.argv) > 2 else os.path.expanduser("~/la-harness/la"),
        "harness.so": sys.argv[3] if len(sys.argv) > 3 else os.path.join(here, "../build/linux/harness.so")}
syms = {}
for name, path in bins.items():
    out = subprocess.run(["nm", "-C", path], capture_output=True, text=True).stdout
    t = sorted((int(a, 16), n) for a, k, n in (l.split(" ", 2) for l in out.splitlines() if l[0] != " ") if k in "tT")
    syms[name] = ([a for a, _ in t], [n for _, n in t])
def name(fr):
    mod, off = fr.rsplit("+", 1)
    if mod not in syms: return mod
    i = bisect.bisect_right(syms[mod][0], int(off, 16)) - 1
    return ("game:" if mod == "la" else "") + syms[mod][1][i][:95]
own, tot, n = collections.Counter(), collections.Counter(), 0
for line in open(sys.argv[1]):
    st = [name(f) for f in line.split()]
    if not st: continue
    n += 1; own[st[0]] += 1; tot.update(set(st))
print(f"{n} samples\n  self"); [print(f"{100*c/n:6.1f}%  {k}") for k, c in own.most_common(25)]
print("  with callees"); [print(f"{100*c/n:6.1f}%  {k}") for k, c in tot.most_common(34)]
