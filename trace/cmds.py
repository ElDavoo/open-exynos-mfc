# SPDX-License-Identifier: MIT
"""usage: cmds.py RECORDING [COMMAND [MAX]]  - accesses of one command of the driver (0: the start), in order; <reads>; without COMMAND an overview
names: AT=1 shows the program counter in front of each run of accesses from one function"""
import os, struct, sys
b = open(sys.argv[1], 'rb').read(); m, bad = struct.unpack_from('<2I', b); C = [[]]; skip = {0xf088, 0x1ccc, 0x0024, 0xf0ac, 0xf0a8}
for i in range(1, m + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff; W = w >> 31
    if a == 0x1100 and not W: C.append([])
    if a not in skip: C[-1].append((W, a, v, c, pc))
if len(sys.argv) < 3:
    for k, c in enumerate(C): print(k, 'command', c[0][2] if k else '-', len(c), 'accesses, starts', sum(W and a == 0x1030 and v == 1 for W, a, v, _, _ in c), 'answer', [v for W, a, v, _, _ in c if W and a == 0x1104])
    sys.exit(print('stopped', hex(bad)) if bad else 0)
o = []; last = None
for W, a, v, c, pc in C[int(sys.argv[2])]:
    if os.environ.get('AT') and (last is None or abs(pc - last) > 0x200): o.append(f'\n{pc:05x}:')
    last = pc; o.append(f'{a:04x}={v:x}' + (f'x{c}' if c > 1 else '') if W else f'<{a:04x}={v:x}' + (f'x{c}' if c > 1 else '') + '>')
s = ' '.join(o); print(s[:int(sys.argv[3])] if len(sys.argv) > 3 else s)
