# SPDX-License-Identifier: MIT
"""usage: cross.py TRACE.bin...  - registers whose values differ between or within the recordings"""
import struct, sys, collections, os
T = {}
for p in sys.argv[1:]:
    b = open(p, 'rb').read(); n = struct.unpack_from('<I', b)[0]; regs = {}; seen = {}
    for i in range(1, n + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31 or a >= 0xf000: continue
        if a == 0x1030 and v == 1:
            for r, x in regs.items(): seen.setdefault(r, []).append(x)
        regs[a] = v
    T[os.path.basename(p)[:-4]] = seen
for r in sorted(set().union(*T.values())):
    vs = {k: list(collections.OrderedDict.fromkeys(s.get(r, []))) for k, s in T.items()}
    if len(set(map(tuple, vs.values()))) == 1 and all(len(v) < 2 for v in vs.values()): continue
    print(f'{r:04x} ' + ' | '.join(f'{k}: ' + ' '.join(f'{x:x}' for x in v[:6]) + ('…' if len(v) > 6 else '') for k, v in vs.items()))
