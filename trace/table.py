# SPDX-License-Identifier: MIT
"""usage: table.py TRACE.bin...  - registers written before each start of the decoder (0x1030), with the values seen over all slices"""
import struct, sys, collections
for p in sys.argv[1:]:
    b = open(p, 'rb').read(); n = struct.unpack_from('<I', b)[0]
    regs = {}; seen = collections.OrderedDict(); starts = 0; order = []
    for i in range(1, n + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31 or a >= 0xf000: continue
        if a == 0x1030 and v == 1:
            starts += 1
            for r, x in regs.items(): seen.setdefault(r, []).append(x)
        regs[a] = v
    print(p, starts, 'starts')
    for r in sorted(seen):
        if 0xa100 <= r < 0xa300 and r & 0x7c: continue
        vals = seen[r]; d = list(collections.OrderedDict.fromkeys(vals))
        print(f'  {r:04x}', ' '.join(f'{x:x}' for x in d[:14]), '...' if len(d) > 14 else '')
