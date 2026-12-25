"""Registers of the HEVC block per picture as a table: which ones change, and how. usage: hevcregs.py TRACE.bin..."""
import struct, sys
S = {}
for f in sys.argv[1:]:
    b = open(f, 'rb').read(); n = struct.unpack_from('<I', b)[0]; cur = {}; k = 0
    for i in range(1, n + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if w >> 31 and a < 0xf000:
            cur[a] = v
            if a == 0x1030 and v == 1: S[f.split('/')[-1][:-4], k] = dict(cur); k += 1; cur = {}
regs = sorted({a for s in S.values() for a in s}); print(len(S), 'pictures')
skip = lambda a: 0xa100 <= a < 0xa400 or a >> 12 in (3, 7) or a in (0x1070, 0x1030)
for a in regs:
    v = [s.get(a) for s in S.values()]
    if skip(a): continue
    u = set(v)
    if len(u) == 1: print(f'{a:04x} always {v[0]:x}')
    else: print(f'{a:04x}: ' + ' '.join('-' if x is None else '%x' % x for x in v))
