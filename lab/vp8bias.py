#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: vp8bias.py IN.ivf OUT.ivf [PICTURES] [SEED]   - a test video for VP8's sign bias, which no encoder and no official test video uses for the golden picture.
The first picture of IN, then inter pictures written here: random motion vectors from the last, golden and alternative picture, all four combinations of the two sign bits, no
coefficients. After RFC 6386 (9.7 sign bias, 5 and 18 motion vectors)."""
import random, struct, sys
UPDATE = [255] * 1056			# 13.4: only the ones that are not 255
for x in """33:176 34:246 44:223 45:241 46:252 55:249 56:253 57:253 67:244 68:252 77:234 78:254 79:254 88:253 100:246 101:254 110:239 111:253 112:254 121:254 123:254 133:248 134:254
143:251 145:254 166:253 167:254 176:251 177:254 178:254 187:254 189:254 199:254 200:253 202:254 209:250 211:254 213:254 220:254 264:217 275:225 276:252 277:241 278:253
281:254 286:234 287:250 288:241 289:250 290:253 292:253 293:254 298:254 308:223 309:254 310:254 319:238 320:253 321:254 322:254 331:248 332:254 341:249 342:254 364:253
374:247 375:254 397:253 398:254 407:252 430:254 431:254 440:253 463:254 464:253 473:250 484:254 528:186 529:251 530:250 539:234 540:251 541:244 542:254 550:251 551:251
552:243 553:253 554:254 556:254 562:253 563:254 572:236 573:253 574:254 583:251 584:253 585:253 586:254 587:254 595:254 596:254 605:254 606:254 607:254 628:254 638:254
639:254 649:254 671:254 792:248 803:250 804:254 805:252 806:254 814:248 815:254 816:249 817:253 826:253 827:253 836:246 837:253 838:253 847:252 848:254 849:251 850:254
851:254 859:254 860:252 869:248 870:254 871:253 880:253 882:254 883:254 892:251 893:254 902:245 903:251 904:254 913:253 914:253 915:254 925:251 926:253 935:252 936:253
937:254 947:254 958:252 968:249 970:254 981:254 992:253 1001:250 1034:254""".split(): i, p = x.split(':'); UPDATE[int(i)] = int(p)
MV_UPDATE = [[237, 246, 253, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 250, 250, 252, 254, 254], [231, 243, 245, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 251, 251, 254, 254, 254]]
MV = [[162, 128, 225, 146, 172, 147, 214, 39, 156, 128, 129, 132, 75, 145, 178, 206, 239, 254, 254], [164, 128, 204, 170, 119, 235, 140, 230, 228, 128, 130, 130, 74, 148, 180, 203, 236, 254, 254]]
MODES = [[7, 1, 1, 143], [14, 18, 14, 107], [135, 64, 57, 68], [60, 56, 128, 65], [159, 134, 128, 34], [234, 188, 128, 28]]
class Writer:
    def __init__(s): s.low, s.range, s.shifts = 0, 255, 0
    def bit(s, b, p=128):
        split = 1 + ((s.range - 1) * p >> 8)
        if b: s.low += split; s.range -= split
        else: s.range = split
        while s.range < 128: s.range <<= 1; s.low <<= 1; s.shifts += 1
    def u(s, v, n):
        for i in range(n - 1, -1, -1): s.bit(v >> i & 1)
    def bytes(s):
        n = 8 + s.shifts; pad = -n % 8
        return (s.low << pad).to_bytes((n + pad) // 8, 'big') + bytes(4)
def component(w, v, p):
    a = abs(v)
    if a < 8:
        w.bit(0, p[0]); w.bit(a >> 2, p[2])
        if a < 4: w.bit(a >> 1 & 1, p[3]); w.bit(a & 1, p[4 if a < 2 else 5])
        else: w.bit(a >> 1 & 1, p[6]); w.bit(a & 1, p[7 if a < 6 else 8])
    else:
        w.bit(1, p[0])
        for i in 0, 1, 2, 9, 8, 7, 6, 5, 4: w.bit(a >> i & 1, p[9 + i])
        if a > 15: w.bit(a >> 3 & 1, p[12])
    if a: w.bit(v < 0, p[1])
def near(above, left, corner, ref, bias):
    """5, 18.3: the vectors around and the counts that choose the probabilities"""
    mvs, n = [(0, 0)] * 4, [0] * 4; at = 0
    for (r, m), weight in (above, 2), (left, 2), (corner, 1):
        if not r: continue
        if m == (0, 0): n[0] += weight; continue
        if bias[r] != bias[ref]: m = (-m[0], -m[1])
        if not at or m != mvs[at]: at += 1; mvs[at] = m
        n[at] += weight
    if n[3] and mvs[at] == mvs[1]: n[1] += 1
    n[3] = 0				# no split vectors here
    if n[2] > n[1]: n[1], n[2] = n[2], n[1]; mvs[1], mvs[2] = mvs[2], mvs[1]
    if n[1] >= n[0]: mvs[0] = mvs[1]
    return mvs, n
def picture(w, h, bias, golden, alt):
    e = Writer(); u = e.u
    u(0, 1); u(0, 1); u(random.choice((0, 0, 12)), 6); u(0, 3); u(0, 1); u(0, 2); u(20, 7); u(0, 5)		# no segments, filter, one part, quantiser
    u(0, 2); u(golden, 2); u(alt, 2); u(bias[2], 1); u(bias[3], 1); u(1, 1); u(1, 1)
    for p in UPDATE: e.bit(0, p)
    u(1, 1); u(10, 8); u(10, 8); u(100, 8); u(128, 8); u(0, 2)		# skipping allowed; intra, last, golden
    for c in MV_UPDATE:
        for p in c: e.bit(0, p)
    out, row = (0, (0, 0)), [(0, (0, 0))] * (w + 1)
    for y in range(h):
        line = [out]
        for x in range(w):
            ref = random.choice((1, 2, 2, 3, 3)); e.bit(1, 10); e.bit(1, 10); e.bit(ref > 1, 100)
            if ref > 1: e.bit(ref == 3, 128)
            mvs, n = near(row[x + 1], line[x], row[x], ref, bias); p = [MODES[n[i]][i] for i in range(4)]; how = random.randrange(5)
            if how == 0: e.bit(0, p[0]); m = (0, 0)
            elif how == 1: e.bit(1, p[0]); e.bit(0, p[1]); m = mvs[1]
            elif how == 2: e.bit(1, p[0]); e.bit(1, p[1]); e.bit(0, p[2]); m = mvs[2]
            else:			# new; at most 14 pixels, so that nothing has to be limited at the borders
                e.bit(1, p[0]); e.bit(1, p[1]); e.bit(1, p[2]); e.bit(0, p[3])
                m = tuple(random.choice((random.randrange(-56, 57), random.randrange(-9, 10))) for _ in 'yx')
                for k in 0, 1: component(e, m[k] - mvs[0][k], MV[k])
            line.append((ref, m))
        row = line
    first = e.bytes(); return struct.pack('<I', 1 | 1 << 4 | len(first) << 5)[:3] + first + bytes(16)
def main():
    d = open(sys.argv[1], 'rb').read(); count = int(sys.argv[3]) if len(sys.argv) > 3 else 40; random.seed(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
    k = struct.unpack_from('<I', d, 32)[0]; key = d[44:44 + k]; w, h = (x & 0x3fff for x in struct.unpack_from('<HH', key, 6)); F = [key]; used = {}
    for i in range(count):
        b = (0, 0, i & 1, i >> 1 & 1); used[b[2:]] = used.get(b[2:], 0) + 1
        golden, alt = random.choice(((0, 0), (0, 0), (0, 1), (1, 0), (1, 1), (2, 0), (0, 2), (1, 2)))		# not both from each other: FFmpeg and libvpx do not agree on that
        F.append(picture((w + 15) // 16, (h + 15) // 16, b, golden, alt))
    open(sys.argv[2], 'wb').write(d[:24] + struct.pack('<I', len(F)) + d[28:32] + b''.join(struct.pack('<IQ', len(f), i) + f for i, f in enumerate(F)))
    print(f'{sys.argv[2].split("/")[-1]}: {w}x{h}, {len(F)} pictures, (golden, alternative): {used}')
if __name__ == '__main__': main()
