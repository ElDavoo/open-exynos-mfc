# SPDX-License-Identifier: MIT
"""usage: compare.py TRACE.bin SIM.txt  - the registers at each start of the decoder, recording against our code

Picture and motion vector buffers are compared by the picture they hold, not by address."""
import struct, sys, collections
b = open(sys.argv[1], 'rb').read(); n = struct.unpack_from('<I', b)[0]
def norm(states):
    out = []; where = {}; mv = {}; pic = -1; last = None; table = {}; bot = None
    for r in states:
        y = r.get(0x6038, 0); first = r.get(0x1024, 0) == 0 and r.get(0x1028, 0) == 0
        if (first and not (last == y and r.get(0x1018) and r.get(0x101c) != bot)) or last != y: pic += 1
        bot = r.get(0x101c)
        last = y; where[y] = pic
        if r.get(0x2104): mv[r.get(0x2028)] = pic
        q = {k: v for k, v in r.items() if 0x1000 <= k < 0xc000 and k not in (0x1030, 0x1070, 0x1100, 0x1104, 0x1144) and not (0x3000 <= k < 0x4000 or 0x7000 <= k < 0x8000 or 0xa100 <= k < 0xa300 or 0x2200 <= k < 0x2300)}
        q[0x6038] = pic; q.pop(0x603c, 0); q.pop(0x9058, 0)
        q[0x2028] = 'cur' if r.get(0x2104) else None
        q[0x202c] = mv.get(r.get(0x202c, 0), 'none') if r.get(0x1014) == 2 else None
        nr = [(r.get(0x2128, 0) + 1) & 0xffffffff, (r.get(0x212c, 0) + 1) & 0xffffffff]
        for l in range(2):
            q[f'L{l}'] = [(where.get(r.get(0xa100 + 4 * (r.get(0x2200 + 128 * l + 4 * i, 0) & 31)), '?'), r.get(0x2200 + 128 * l + 4 * i, 0) >> 5) for i in range(nr[l] if nr[l] < 33 else 0)]
        t = r.get(0x1014, 0)
        table.setdefault(pic, {}).update({r.get(0x2200 + 128 * l + 4 * i, 0): q[f'L{l}'][i] for l in range(2) for i in range(len(q[f'L{l}']))})
        for k in range(0x2300, 0x2388, 4): q.pop(k, 0)
        if t == 2 and q['L1']:                  # for references of the co-located picture that our list has: which place
            
            fld = r.get(0x1018, 0); q['col'] = {}
            for k, ident in table.get(q['L1'][0][0], {}).items():
                for par in range(1 + fld):
                    if (ident[0], par) in q['L0']: q['col'][ident[0], par] = r.get(0x2300 + 4 * ((k & 31) * 2 + par if fld else k & 31), 0)
        for k in list(q):                       # left over from other slices
            if isinstance(k, int):
                if 0x2400 <= k < 0x2600 and t != 2: q.pop(k)
                elif 0x2400 <= k < 0x2500 and (k & 0x7f) // 4 >= nr[0] * (1 + r.get(0x1020, 0)): q.pop(k)
                elif 0x2500 <= k < 0x2580 and (k & 0x7f) // 4 >= nr[0]: q.pop(k)
                elif 0x9090 <= k < 0x90b0 or 0x9100 <= k < 0x9700:
                    if not r.get(0x908c): q.pop(k)
                    elif r[0x908c] == 1 and 0x9100 <= k < 0x9300 and (k & 0x7f) // 4 >= nr[0]: q.pop(k)
                    elif r[0x908c] == 2 and k < 0x9100: q.pop(k)
                    elif r[0x908c] == 2:
                        f = r.get(0x1020, 0); b0 = 0x9600 if f and k >= 0x9600 else 0x9200 if f and k >= 0x9200 else 0x9100; m = 1 + (b0 > 0x9100)
                        j, i = divmod(k - b0, 0x20)
                        if j >= nr[1] * m or i >= nr[0] * m: q.pop(k)
                        elif i // 4 == (nr[0] * m - 1) // 4: q[k] &= (1 << 8 * ((nr[0] * m - 1) % 4 + 1)) - 1
        out.append(q)
    return out
A = []; regs = {}; disp = []; ans = {}
for i in range(1, n + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
    if not w >> 31: continue
    if a == 0x1030 and v == 1: A.append(dict(regs))
    if a >= 0xf000: ans[a] = v
    if a == 0x1104: disp.append((v, ans.get(0xf608), ans.get(0xf60c), ans.get(0xf648)))
    regs[a] = v
B = []
for l in open(sys.argv[2]):
    if l[0] == 'S': B.append(dict((int(x, 16), int(y, 16)) for x, y in (p.split(':') for p in l.split()[1:])))
A, B = norm(A), norm(B)
print(len(A), 'slices recorded,', len(B), 'simulated')
D = collections.OrderedDict()
for i, (x, y) in enumerate(zip(A, B)):
    for k in set(x) | set(y):
        p, q = x.get(k, 0) or 0, y.get(k, 0) or 0
        if p != q: D.setdefault(k, []).append((i, p, q))
f = lambda v: f'{v:x}' if isinstance(v, int) else str(v)
for k in sorted(D, key=str): print(f'  {f(k)}: {len(D[k])} slices, first {D[k][0][0]}: recorded', f(D[k][0][1]), 'ours', f(D[k][0][2]), '| then', ' '.join(f'{f(p)}/{f(q)}' for _, p, q in D[k][1:6]))
if not D: print('  all registers identical')
