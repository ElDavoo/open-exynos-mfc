import struct, sys
def load(n):
    b = open(f'out/tr/{n}.bin', 'rb').read(); k = struct.unpack_from('<I', b)[0]; st = {}; R = []; new = {}
    for i in range(1, k + 1):
        pc, w, v, c = struct.unpack_from('<4I', b, 16 * i); a = w & 0xfffff
        if not w >> 31 or a >= 0xf000: continue
        if a == 0x1030:
            if v == 1: R.append((dict(st), new)); new = {}
            continue
        st[a] = v; new[a] = v
    H = [dict(p.split('=') for p in l.split()[1:]) for l in open(f'out/simh/{n}.txt') if l.startswith('H ')]
    return R, H
hx = lambda r, a: '-' if a not in r else '%x' % r[a]
if __name__ == '__main__':
    print('collocated: 2a88 2a8c 202c | type poc L0 L1')
    for n in ('AMVP_A_MTK_4', 'TMVP_A_MS_3', 'MVDL1ZERO_A_docomo_3', 'LTRPSPS_A_Qualcomm_1', 'POC_A_Bossen_3'):
        R, H = load(n); mv = {}
        for (r, new), h in list(zip(R, H))[:7]:
            mv[r[0x2028]] = h['poc']; L = [[h[f'L{l}_{i}'] for i in range(int(h[f'nref{l}']))] for l in (0, 1)]
            print(n[:8], hx(r, 0x2a88), hx(r, 0x2a8c), 'col poc', mv.get(r[0x202c]), '| type', h['type'], 'tmvp', h['tmvp'], 'poc', h['poc'], 'col_l0', h['col_l0'], 'ref', h['col_ref'], L, '| diffs', ' '.join(hx(r, 0x2c80 + 4 * i) for i in range(5)), '| lists', ' '.join(hx(r, 0x2c00 + 4 * i) for i in range(3)), '/', ' '.join(hx(r, 0x2c40 + 4 * i) for i in range(3)), 'slot', hx(r, 0x9058), 'a100', ' '.join(hx(r, 0xa100 + 4 * i)[-6:] for i in range(3)))
    print('tiles')
    for n in ('TILES_A_Cisco_2', 'TILES_B_Cisco_1', 'ENTP_A_LG_2', 'WPP_C_ericsson_MAIN_2'):
        R, H = load(n); print(n, len(R), len(H), {k: H[0][k] for k in ('w', 'h', 'ctb', 'cols', 'rows', 'uniform', 'entries', 'wpp')})
        for (r, new), h in list(zip(R, H))[:4]: print('   addr', h['addr'], 'entries', h['entries'], {('%x' % a): '%x' % v for a, v in new.items() if a in range(0x20a0, 0x20b4, 4) or a in range(0x6140, 0x6160, 4) or a in range(0xb0b8, 0xb0d0, 4) or a in (0x1024, 0x1028, 0x2a24, 0x1140, 0x2040, 0x204c, 0x1048)})
