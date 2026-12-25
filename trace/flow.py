# SPDX-License-Identifier: MIT
"""usage: flow.py RECORDING FROM TO [MAX]  - all register accesses before start FROM up to start TO, in order; <reads>"""
import struct, sys
b = open(sys.argv[1], 'rb').read(); m = struct.unpack_from('<I', b)[0]; first, last = int(sys.argv[2]), int(sys.argv[3]); k = 0; o = []
for i in range(1, m + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff; W = w >> 31
    if first <= k <= last and a < 0xf000 and a not in (0x28, 0x20, 0x1ccc): o.append(f"{'' if W else '<'}{a:04x}={v:x}{'' if W else '>'}" + (f'x{c}' if c > 1 else ''))
    if W and a in (0x1030, 0x1140) and v == 1: k += 1; o.append(f'\n=={k}==' if first <= k <= last else '')
s = ' '.join(o); print(s[:int(sys.argv[4]) if len(sys.argv) > 4 else 6000])
