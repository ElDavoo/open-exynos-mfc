# SPDX-License-Identifier: MIT
"""usage: split2.py STREAM.{hevc,ivf,m4v,h263} OUT  - puts a 32 bit length in front of every picture"""
import re, struct, sys
d = open(sys.argv[1], 'rb').read(); ext = sys.argv[1].rsplit('.', 1)[1]; aus = []
if ext == 'hevc':
    nals = [(m.start() - (m.start() > 0 and d[m.start() - 1] == 0), m.start() + 3) for m in re.finditer(b'\0\0\1', d)]; cur = b''; vcl = False
    for i, (b, p) in enumerate(nals):
        e = nals[i + 1][0] if i + 1 < len(nals) else len(d); t = d[p] >> 1 & 63; first = t < 32 and d[p + 2] & 0x80
        if vcl and (first or 32 <= t <= 39 or 41 <= t <= 44 or 48 <= t <= 55): aus.append(cur); cur = b''; vcl = False
        cur += d[b:e]; vcl |= t < 32
    aus.append(cur)
elif ext == 'ivf':
    o = struct.unpack_from('<H', d, 6)[0]
    while o + 12 <= len(d): n = struct.unpack_from('<I', d, o)[0]; aus.append(d[o + 12:o + 12 + n]); o += 12 + n
elif ext == 'm4v':                                              # a picture ends where the next one or its headers begin
    v = [m.start() for m in re.finditer(b'\0\0\1\xb6', d)]; prev = 0
    for i, s in enumerate(v):
        n = v[i + 1] if i + 1 < len(v) else len(d); h = [m.start() for m in re.finditer(b'\0\0\1[\xb0\xb3\xb5\x00-\x2f]', d[s:n])]; e = s + h[0] if h else n; aus.append(d[prev:e]); prev = e
else:                                                           # H.263: picture start code, 22 bits
    s = [m.start() for m in re.finditer(b'\0\0[\x80-\x83]', d)]; aus = [d[a:b] for a, b in zip(s, s[1:] + [len(d)])]
open(sys.argv[2], 'wb').write(b''.join(struct.pack('<I', len(a)) + a for a in aus)); print(len(aus), 'pictures')
