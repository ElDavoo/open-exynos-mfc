# SPDX-License-Identifier: MIT
"""usage: split.py STREAM.h264 OUT  - puts a 32 bit length in front of every H.264 access unit (streams with one slice or AUDs)"""
import re, struct, sys
d = open(sys.argv[1], 'rb').read()
starts = [m.start() for m in re.finditer(b'\0\0\1', d)]
nals = [(s - 1 if s and d[s - 1] == 0 else s, s + 3) for s in starts]
aus, cur, vcl = [], b'', False
for i, (b, p) in enumerate(nals):
    e = nals[i + 1][0] if i + 1 < len(nals) else len(d)
    t = d[p] & 31
    first = t in (1, 5) and d[p + 1] & 0x80        # first_mb_in_slice == 0
    if vcl and (first or t in (6, 7, 8, 9)):
        aus.append(cur); cur = b''; vcl = False
    cur += d[b:e]; vcl |= t in (1, 5)
aus.append(cur)
open(sys.argv[2], 'wb').write(b''.join(struct.pack('<I', len(a)) + a for a in aus)); print(len(aus), 'access units')
