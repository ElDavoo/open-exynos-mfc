# SPDX-License-Identifier: MIT
"""usage: compare.py REFERENCE.nv12 DECODED.nv12 WIDTHxHEIGHT  - compares picture by picture"""
import sys
a, b = (open(p, 'rb').read() for p in sys.argv[1:3]); w, h = map(int, sys.argv[3].split('x')); n = w * h * 3 // 2
same = sum(a[i:i + n] == b[i:i + n] for i in range(0, min(len(a), len(b)), n))
print(f'{same} of {len(a) // n} pictures identical, {len(b) // n} decoded')
for i in range(0, min(len(a), len(b)), n):
    if a[i:i + n] != b[i:i + n]:
        d = [j for j in range(n) if a[i + j] != b[i + j]] if n < 2e6 else [next(j for j in range(n) if a[i + j] != b[i + j])]
        j = d[0]; print(f'picture {i // n}: {len(d)} bytes differ, first at {"luma" if j < w * h else "chroma"} x={j % w} y={(j if j < w * h else j - w * h) // w}'); break
