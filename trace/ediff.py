# SPDX-License-Identifier: MIT
"""usage: ediff.py A[:n] B[:m]...  - registers that differ at the n-th start of the core (from 1; default 1) between recordings in out/te
A:n A:m compares two pictures of one recording. -b: also the parameters of the driver (0xf...)"""
import struct, sys
args = [a for a in sys.argv[1:] if a[0] != '-']; both = '-b' in sys.argv
def states(name):
    b = open(name if '/' in name else f'out/te/{name}.bin', 'rb').read(); m = struct.unpack_from('<I', b)[0]; st = {}; S = []; host = {}
    for i in range(1, m + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31:
            if a >= 0xf000: host[a] = v
            continue
        if a >= 0xf000: continue
        if a == 0x1030 and v == 1: S.append({**st, **host} if both else dict(st))
        if a not in (0x1030, 0x28, 0x1c, 0x14, 0x18, 0x30): st[a] = v
    return S
R = []
for a in args: n, _, k = a.partition(':'); S = states(n); R.append((a, S[int(k or 1) - 1]))
for r in sorted(set().union(*(s for _, s in R))):
    v = [s.get(r) for _, s in R]
    if len(set(v)) > 1 and not 0x3400 <= r < 0x3600: print(f'{r:04x} ' + ' '.join('-' if x is None else f'{x:x}' for x in v))
