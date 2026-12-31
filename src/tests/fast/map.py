# map.py <out.cells> <seed> [detectors]: a random map for the fast edits test: fields of normal arrows, sources and
# green arrows (types 36..41) with gaps, so that chunks send into each other in every way.
# With a third argument one arrow in six is an update detector (32), for the watch test.
# Even seeds: green arrows out of each other's reach, so nearly every edit they make can be a fast one.
import random, struct, sys
seed = int(sys.argv[2]); r = random.Random(seed); out = []
for x in range(-72, 72):
    for y in range(-56, 56):
        far = abs(x) > 40                      # out here nothing is edited, only sent to
        if r.random() < .12: continue
        if seed % 2 == 0: far = far or x % 5 or y % 5
        t = r.choices([1, 2] + list(range(36, 42)), [80, 9] + [0 if far else 1.5 if seed % 2 else 9] * 6)[0]
        if len(sys.argv) > 3 and r.random() < 1 / 6: t = 32
        out.append(struct.pack('<6i', x, y, t, r.randrange(4), r.randrange(2), 0))
open(sys.argv[1], 'wb').write(b''.join(out))
