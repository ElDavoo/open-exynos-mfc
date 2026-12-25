# SPDX-License-Identifier: MIT
"""usage: ecmp.py RECORDING SIMULATION   - registers and header bits at each start of the encoder core, original against ours
ALL=1: also those that the original does not write, or that nobody uses; MAX=lines"""
import struct, sys, collections, os
SKIP = {0x14, 0x18, 0x1c, 0x24, 0x28, 0x30, 0x38, 0x44, 0x1030, 0x1034, 0x1038, 0x1070, 0x1100, 0x1104, 0x1144, 0x3040, 0x3044, 0x3048, 0x3054, 0x3140, 0x3144, 0x10f0} | (set() if os.environ.get('ALL') else {*range(0xa188, 0xa1c4, 4), 0x52a0, 0x9044, 0xa104, 0x5a88})     # places that nobody uses
def load(n):
    b = open(n, 'rb').read(); m = struct.unpack_from('<I', b)[0]; st = {}; S = []; bits = []; answers = []
    for i in range(1, m + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if a == 0x1100 and not w >> 31: st = {}; bits = []
        if not w >> 31: continue
        if a == 0x1104: answers.append((v, st.get(0xfa80), st.get(0xfa84)))
        if 0x3400 <= a < 0x3600 or a in (0x29f4, 0x29a8): bits += [(a, v)] * c
        elif a == 0x1030 and v == 1: S.append(({k: x for k, x in st.items() if k not in SKIP and k < 0xf000}, bits)); bits = []
        else: st[a] = v
    return S, answers
def golomb(n): s = f'{n + 1:b}'; return '0' * (len(s) - 1) + s
def text(bits):
    o = ''
    for a, v in bits:
        n = (a - 0x3400) // 4
        if a == 0x29f4: o += f' {"" if v >> 12 == 128 else "p%d:" % (v >> 12)}{v >> 8 & 15}:{v & 255}'       # VP8: probability, bits, value
        elif a == 0x29a8: o += f' [{v}]'                                                                       # a probability for the core
        elif a == 0x3480: o += f'{v:032b}'
        elif a == 0x3508: o += golomb(v)
        elif a == 0x350c: v -= (v >> 31) << 32; o += golomb(2 * v - 1 if v > 0 else -2 * v)
        elif n: o += f'{v & (1 << n) - 1:0{n}b}'
    return o
A, aa = load(sys.argv[1]); B, ab = load(sys.argv[2]); D = collections.OrderedDict()
print(f'{os.path.basename(sys.argv[1])}: {len(A)} starts recorded, {len(B)} simulated')
for i, ((x, p), (y, q)) in enumerate(zip(A, B)):
    for k in sorted(set(x) | set(y)):
        if x.get(k, 0) != y.get(k, 0) and (k in x or os.environ.get('ALL')): D.setdefault(k, []).append((i + 1, x.get(k), y.get(k)))
    if text(p) != text(q): D.setdefault('header', []).append((i + 1, text(p), text(q)))
h = lambda v: '-' if v is None else v if isinstance(v, str) else f'{v:x}'
for k, l in list(D.items())[:int(os.environ.get('MAX', 6))]: print(f'  {h(k)}: {len(l)} times, at start {l[0][0]}: {h(l[0][1])} ours {h(l[0][2])}', ' '.join(f'| {n}: {h(a)} {h(b)}' for n, a, b in l[1:3]) if k != 'header' else '')
if not D: print('  all registers and headers identical')
