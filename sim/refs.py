# SPDX-License-Identifier: MIT
"""usage: refs.py NAME [FROM [TO]]  - reference pictures of each slice as POC differences, the original's and ours"""
import struct, sys
n = sys.argv[1]; a0 = int(sys.argv[2]) if len(sys.argv) > 2 else 0; a1 = int(sys.argv[3]) if len(sys.argv) > 3 else 999
b = open(f'out/tr/{n}.bin', 'rb').read(); k = struct.unpack_from('<I', b)[0]; st = {}; R = []
for i in range(1, k + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
    if not w >> 31 or a >= 0xf000: continue
    if a == 0x1030:
        if v == 1: R.append(dict(st))
        continue
    st[a] = v
S = []; H = []
for l in open(f'out/simh/{n}.txt'):
    if l[0] == 'S': S.append(dict((int(x, 16), int(y, 16)) for x, y in (p.split(':') for p in l.split()[1:])))
    if l[0] == 'H': H.append(dict(p.split('=') for p in l.split()[1:]))
sg = lambda v: v - (1 << 32) if v >> 31 else v
def f(r, s, base):
    t = r.get(0x1014, 0)
    if not t: return 'I'
    o = []
    for l in range(t):
        m = (r.get(0x2a6c + 4 * l, 0) + 1) & 31
        o.append(' '.join(f"{sg(r.get(0x2c80 + 4 * r.get(0x2c00 + 64 * l + 4 * j, 0), 0))}" for j in range(m)))
    return 'PB'[t - 1] + ' ' + ' | '.join(o) + f" 88:{r.get(0x2a88,0):x} 8c:{r.get(0x2a8c,0):x} tmvp:{r.get(0x2a80,0)}"
for i in range(max(a0, 0), min(len(R), len(S), a1)):
    x, y = f(R[i], None, 0), f(S[i], None, 0); print(i, 'poc', H[i].get('poc'), 'lt', H[i].get('n_lterm'), 'orig', x, '' if x == y else '   <> ours ' + y)
