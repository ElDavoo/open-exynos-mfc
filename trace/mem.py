# SPDX-License-Identifier: MIT
"""usage: mem.py NAME...  - addresses in the work memory (offsets from 0x1700000) that the original uses"""
import struct, sys
for n in sys.argv[1:]:
    b = open(f'out/tr/{n}.bin', 'rb').read(); k = struct.unpack_from('<I', b)[0]; st = {}; R = []
    for i in range(1, k + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31 or a >= 0xf000: continue
        if a == 0x1030 and v == 1: R.append(dict(st))
        st[a] = v
    A = [a for a in sorted({a for r in R for a in r}) if any(0x1700000 <= r.get(a, 0) < 0x2000000 for r in R)]; seen = []
    for r in R:
        t = tuple((f'{a:x}', f'{r.get(a, 0) - 0x1700000:x}' if r.get(a, 0) else '-') for a in A)
        if t not in seen: seen.append(t)
    log = open(f'out/origlog/{n}.log').read().split('\n'); s = [l for l in log if 'scratch' in l]
    print(n, s[0].split(', luma')[0] if s else '', f'mb {R[0].get(0x100c)}x{R[0].get(0x1010)}', ' '.join('='.join(x) for x in seen[0]), '' if len(seen) < 2 else f'  ... {len(seen)} different, second ' + ' '.join('='.join(x) for x in seen[1]))
