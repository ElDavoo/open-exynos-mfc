#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: damage.py drop|flip|cut N IN.au OUT.au [SEED] [hevc|raw|mpeg2]   - damages a stream (H.264 if nothing else is given) for tests of lost data
drop: leaves out one of N slices, flip: changes one bit in one of N slices, cut: leaves out its end; raw: in one of N pictures. The first access unit stays as it is.
.au: access units, each with a 32 bit little endian length in front (as for lab/mfctool)"""
import random, re, sys
how, n, src, dst = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]; random.seed(int(sys.argv[5]) if len(sys.argv) > 5 else 1)
kind = sys.argv[6] if len(sys.argv) > 6 else 'h264'; vcl = (lambda b: (b >> 1 & 63) < 32) if kind == 'hevc' else (lambda b: 0 < b < 0xb0) if kind == 'mpeg2' else (lambda b: (b & 31) in (1, 5))
d = open(src, 'rb').read(); o = b''; at = k = hurt = total = 0
while at + 4 <= len(d):
    size = int.from_bytes(d[at:at + 4], 'little'); a = d[at + 4:at + 4 + size]; at += 4 + size
    if kind == 'raw':
        u = bytearray(a); total += 1
        if k and random.randrange(n) == 0: hurt += 1; u = u[:random.randrange(min(len(u) - 1, 16), len(u))] if how == 'cut' else bytes(u[:(q := random.randrange(min(len(u) - 1, 16), len(u)))]) + bytes([u[q] ^ 1 << random.randrange(8)]) + bytes(u[q + 1:])
        k += 1; o += len(u).to_bytes(4, 'little') + u; continue
    p = [m.start() for m in re.finditer(b'\0\0\1', a)] + [len(a)]; r = a[:p[0]]; left = sum(vcl(a[x + 3]) for x in p[:-1])
    for x, y in zip(p, p[1:]):
        u = bytearray(a[x:y])
        if vcl(u[3]):
            total += 1
            if k and random.randrange(n) == 0 and (how != 'drop' or left > 1):
                hurt += 1
                if how == 'drop': left -= 1; continue
                if how == 'cut': u = u[:random.randrange(min(len(u) - 1, 12), len(u))]
                else: u[random.randrange(min(len(u) - 1, 12), len(u))] ^= 1 << random.randrange(8)
        r += u
    k += 1; o += len(r).to_bytes(4, 'little') + r
open(dst, 'wb').write(o); print(f'{hurt} of {total} slices damaged')
