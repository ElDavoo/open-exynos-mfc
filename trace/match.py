"""Finds out which header value each register holds: compares recordings of the original with the headers as our parser reads them.
usage: match.py [REGISTER...]"""
import struct, sys, os, collections
names = open('conf/hevc.txt').read().split(); X = []; V = []; note = []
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
    H = [dict(p.split('=') for p in l.split()[1:]) for l in open(f'out/simh/{n}.txt') if l.startswith('H ')]
    if not R or not H: note.append(f'{n}:{len(R)}/{len(H)}'); continue
    m = min(len(R), len(H)); bad = [i for i, (r, h) in enumerate(zip(R, H)) if r.get(0x1014) != int(h['type']) or r.get(0x1028, 0) * r.get(0x100c, 1) + r.get(0x1024, 0) != int(h['addr'])]
    if bad or len(R) > len(H): note.append(f'{n}:{len(R)}/{len(H)} from {bad[0] if bad else m}'); m = bad[0] if bad else m
    for r, h in zip(R[:m], H[:m]):
        if r.get(0x2090) != int(h['w']) or r.get(0x2034) is None: note.append(f'{n}:size'); break
        X.append({q: int(z) for q, z in h.items() if ':' not in z}); V.append((n, r))
print(len(X), 'slices from', len({v[0] for v in V}), 'videos;', ' '.join(sorted(set(note)))[:600])
keys = list(X[0]); regs = sorted({a for _, r in V for a in r}); s32 = lambda v: v - 2 ** 32 if v >> 31 else v
want = [int(x, 16) for x in sys.argv[1:]]
import numpy as np
F = {'x': lambda x: x, '-x': lambda x: -x, 'x&31': lambda x: x & 31, '!x': lambda x: (x == 0) * 1, 'x-1': lambda x: x - 1, 'x!=0': lambda x: (x != 0) * 1, 'x+1': lambda x: x + 1, 'x*2': lambda x: 2 * x, 'x>1': lambda x: (x > 1) * 1}
K = {k: np.array([x[k] for x in X], np.int64) for k in keys}; G = {(k, f): g(K[k]) for k in keys for f, g in F.items()}
for a in regs:
    if want and a not in want: continue
    if not want and (0xa100 <= a < 0xa400 or a >> 12 in (0, 3, 7) or 0x2c00 <= a < 0x2d00 or 0x9b54 <= a < 0x9cd4): continue
    v = np.array([s32(r[a]) if a in r else -99999 for _, r in V], np.int64); u = sorted(set(v.tolist()))
    if len(u) == 1: print(f'{a:04x} always {u[0]:x}'); continue
    have = v != -99999; best = sorted(((int(((g == v) | ~have).sum()), len(k), f.replace('x', '[' + k + ']')) for (k, f), g in G.items()), key=lambda t: (-t[0], t[1] + len(t[2])))
    print(f'{a:04x} {len(u)} values {u[:6]}: ' + ' | '.join(f'{t[2]} {100 * t[0] / len(v):.1f}%' for t in best[:5]))
if len(sys.argv) > 1 and sys.argv[1] == 'x': pass
