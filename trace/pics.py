# SPDX-License-Identifier: MIT
"""usage: pics.py TRACE.bin [first [last]]  - what changes from picture to picture (first slice of each)"""
import struct, sys
b = open(sys.argv[1], 'rb').read(); n = struct.unpack_from('<I', b)[0]; r = {}; k = 0; prev = None
lo = int(sys.argv[2]) if len(sys.argv) > 2 else 1; hi = int(sys.argv[3]) if len(sys.argv) > 3 else 8; info = []
for i in range(1, n + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
    if not w >> 31:
        if a == 0x3050 and v > 1: info.append(f'nal{v:x}')
        continue
    if a == 0x1104 and v in (13, 14, 15, 32): 
        if lo <= k <= hi: print(f'   answer {v} display {r.get(0xf608, 0):x} at {r.get(0xf60c, 0):x} decoded {r.get(0xf644, 0):x} at {r.get(0xf648, 0):x} type {r.get(0xf654, 0):x} used {r.get(0xf664, 0):x}')
    if a == 0x1030 and v == 1:
        if not r.get(0x1024) and not r.get(0x1028):
            k += 1; g = lambda x: r.get(x, 0)
            if lo <= k <= hi:
                print(f"{k}: {'IPB'[g(0x1014)]} {info[-1] if info else ''} 9058 {g(0x9058)} Y {g(0x6038):x} C {g(0x603c):x} mv {g(0x2028):x} col {g(0x202c):x} L0 {['%x' % g(0x2200 + 4 * i) for i in range((g(0x2128) + 1) & 0xff)]} L1 {['%x' % g(0x2280 + 4 * i) for i in range((g(0x212c) + 1) & 0xff)]} stores {['%x' % g(0xa100 + 4 * i) for i in range(6)]}")
                if prev: print('   ', ' '.join(f'{a:x}:{prev.get(a, 0):x}>{x:x}' for a, x in sorted(r.items()) if prev.get(a, 0) != x and 0x1000 <= a < 0xc000 and not 0x3000 <= a < 0x4000 and not 0xa100 <= a < 0xa300 and not 0x2200 <= a < 0x2300 and a not in (0x6038, 0x603c, 0x2028, 0x202c, 0x9058, 0x1100, 0x1104, 0x1030)))
            prev = dict(r)
        info = []
    r[a] = v
