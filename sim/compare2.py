# SPDX-License-Identifier: MIT
"""usage: compare2.py [NAME...]  - registers of our HEVC code (out/simh) against the recordings of the original (out/tr), slice by slice.
Buffer addresses are left out."""
import struct, sys, collections
names = sys.argv[1:] or open('conf/hevc.txt').read().split(); D = collections.OrderedDict(); total = videos = 0; note = []
addr = {0x2020, 0x20b4, 0x2028, 0x202c, 0xb01c, 0x6050, 0x6130, 0x6038, 0x603c, 0x1030, 0x1034, 0x1038, 0x1070, 0x1100, 0x1104, 0x1140, 0x1144, 0x2f18, 0x10f0}
for n in names:
    try: b = open(f'out/tr/{n}.bin', 'rb').read()
    except OSError: note.append(n + ':no recording'); continue
    k = struct.unpack_from('<I', b)[0]; st = {}; R = []
    for i in range(1, k + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31 or a >= 0xf000: continue
        if a == 0x1030:
            if v == 1: R.append(dict(st))
            continue
        st[a] = v
    S = [dict((int(x, 16), int(y, 16)) for x, y in (p.split(':') for p in l.split()[1:])) for l in open(f'out/simh/{n}.txt') if l.startswith('S')]
    m = min(len(R), len(S))
    if not m: note.append(f'{n}:{len(R)}/{len(S)}'); continue
    videos += 1
    for i in range(m):
        r, s = R[i], S[i]; t = r.get(0x1014, 0)
        if t != s.get(0x1014, 0) or r.get(0x1028, 0) != s.get(0x1028, 0) or r.get(0x1024, 0) != s.get(0x1024, 0): note.append(f'{n}: slice {i} of {m} is another one'); break
        total += 1; nr = [(r.get(0x2a6c, 0) + 1) & 31, (r.get(0x2a70, 0) + 1) & 31]
        for a in set(r) | set(s):
            if a in addr or a < 0x1000 or a >= 0xc000 or a >> 12 in (3, 5, 7) or 0xa100 <= a < 0xa400: continue
            if 0x2c00 <= a < 0x2c80 and (not t or (a & 63) // 4 >= nr[(a >> 6) & 1]): continue
            if 0x2c80 <= a < 0x2d00 and (not t or (a - 0x2c80) // 4 not in {r.get(0x2c00 + 64 * l + 4 * j) for l in (0, 1) for j in range(nr[l])}): continue
            if 0x9b48 <= a < 0x9cd4 and not r.get(0x9b44): continue
            if 0x9b54 <= a < 0x9cd4 and ((a - 0x9b54) % 64) // 4 >= nr[(a - 0x9b54) // 192]: continue
            if a in (0x2a7c, 0x2a84, 0x2a88, 0x2a8c, 0x2a78) and t < (2 if a in (0x2a7c,) else 1): continue
            if 0x807c <= a < 0x80a0 or 0x8500 <= a < 0x8900:
                if not r.get(0x8078): continue
            p, q = r.get(a, 0), s.get(a, 0)
            if p != q: D.setdefault(a, []).append((n, i, p, q))
print(f'{total} slices of {videos} videos compared;', '; '.join(note)[:900])
for a in sorted(D): print(f'  {a:x}: {len(D[a])} slices in {len({x[0] for x in D[a]})} videos, first {D[a][0][0]} slice {D[a][0][1]}: original {D[a][0][2]:x}, ours {D[a][0][3]:x}')
if not D: print('  all registers identical')
