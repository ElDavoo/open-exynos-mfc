# SPDX-License-Identifier: MIT
"""usage: seq.py TRACE.bin [PICTURE]  - register writes before each start of the core; without PICTURE an overview"""
import struct, sys
b = open(sys.argv[1], 'rb').read(); n = struct.unpack_from('<I', b)[0]; P = [[]]; host = lambda a: a >= 0xf000
for i in range(1, n + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff; W = w >> 31
    P[-1].append((W, a, v, c, pc))
    if W and a == 0x1030 and v == 1: P.append([])
if len(sys.argv) < 3: print(len(P) - 1, 'starts; records per start:', [len(p) for p in P]); sys.exit()
k = int(sys.argv[2]); last = None; o = []
for W, a, v, c, pc in P[k]:
    if W: o.append(f'{a:04x}={v:x}')
    elif 0x3200 <= a < 0x3600 or a in (0x302c, 0x3050): o.append(f'<{a:04x}:{v:x}' + (f'x{c}' if c > 1 else '') + '>')
    elif a >= 0xf000: o.append(f'({a:04x}:{v:x})')
print(' '.join(o))
