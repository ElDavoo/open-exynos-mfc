# SPDX-License-Identifier: MIT
"""usage: enctest.py [-c] LIST FIRMWARE...   - encodes on the tablet (mfcenc) and checks the streams with FFmpeg
Lines of LIST: NAME CODEC WxH INPUT [name=value...]   (INPUT of conf/enc without .nv12, options of mfcenc). ONLY=regex takes some of them,
TABLET=... is put in front of adb
For each firmware: bytes, PSNR of luma/chroma, SSIM of luma, time per picture; "same": the slices are those of the first firmware;
MISMATCH: FFmpeg's pictures are not the encoder's own reconstruction (not for MPEG-4 and H.263, where every IDCT is a little different). Results in out/enc/FIRMWARE/. Needs numpy and ffmpeg"""
import os, re, subprocess, sys, zlib
from concurrent.futures import ProcessPoolExecutor
import numpy as np
args = [a for a in sys.argv[1:] if a[0] != '-']; T = '/data/local/tmp/mfc'; adb = os.environ.get('TABLET', '').split() + ['adb']
run = lambda *a, **k: subprocess.run(a, capture_output=True, stdin=subprocess.DEVNULL, **k); only = re.compile(os.environ.get('ONLY', ''))
L = [l.split() for l in open(args[0]) if l.strip() and l[0] != '#']; L = [l for l in L if only.search(l[0])]; F = {os.path.splitext(os.path.basename(f))[0]: f for f in args[1:]}
FMT = {'20': 'h264', '23': 'm4v', '24': 'h263', '25': 'ivf', '26': 'hevc'}
def nals(b, codec):
    """without the parameter sets, which may differ"""
    if codec not in ('20', '26'): return b
    p = [m.end() for m in re.finditer(b'\0\0\1', b)]; o = []
    for i, s in enumerate(p):
        n = b[s:p[i + 1] - 3 if i + 1 < len(p) else len(b)]; t = n[0] & 31 if codec == '20' else n[0] >> 1 & 63
        if t < (6 if codec == '20' else 32): o.append(n.rstrip(b'\0'))
    return b'\0\0\1'.join(o)
def ssim(a, b):
    h, w = a.shape[0] // 8 * 8, a.shape[1] // 8 * 8; f = lambda x: x[:h, :w].astype(np.float64).reshape(h // 8, 8, w // 8, 8)
    a, b = f(a), f(b); m = lambda x: x.mean((1, 3)); ma, mb = m(a), m(b); va, vb, c = m(a * a) - ma * ma, m(b * b) - mb * mb, m(a * b) - ma * mb
    return float(((2 * ma * mb + 6.5025) * (2 * c + 58.5225) / ((ma * ma + mb * mb + 6.5025) * (va + vb + 58.5225))).mean())
def encode():
    C = f'cd {T}; rm -rf eo; mkdir eo\n'; push = 'set -e\n'
    for fw in F:
        d = f'out/enc/{fw}'; os.makedirs(d, exist_ok=True); push += f'"$@" push {F[fw]} {T}/{fw}.bin\n'; C += f'mkdir eo/{fw}\n'
        for n, c, z, i, *o in L: C += f"timeout 60 ./mfcenc {fw}.bin {c} {z} enc/{i}.nv12 eo/{fw}/{n}.es sums=1 {' '.join(o)} 2>eo/{fw}/{n}.txt; echo \"exit $?\" >> eo/{fw}/{n}.txt\n"
        for x in os.listdir(d):
            if x.split('.')[0] in [l[0] for l in L]: os.remove(f'{d}/{x}')
    open('out/enc/run.sh', 'w').write(C + 'dmesg | grep -iE "mfc|sysmmu|outside" | tail -3\n')
    push += f'"$@" push out/enc/run.sh {T}/run.sh\n"$@" shell sh {T}/run.sh > out/enc/run.txt\n"$@" pull {T}/eo/. out/enc/\n'       # one call, so the tablet is locked once
    open('out/enc/pc.sh', 'w').write(push); k = adb.index('adb'); r = run(*adb[:k], 'bash', 'out/enc/pc.sh', *adb[k:])
    s = open('out/enc/run.txt').read()
    if r.returncode or 'outside' in s: print(s, r.stderr.decode()[-300:])
def check(fw, n, c, z, i, o):
    d = f'out/enc/{fw}/{n}'; w, h = (int(x) for x in z.split('x')); s = w * h * 3 // 2
    try: t = open(d + '.txt').read(); b = open(d + '.es', 'rb').read(); log = open(d + '.es.log').read().split('\n')
    except OSError: return None, 'NOTHING'
    if 'exit 0' not in t: return b, t.replace('\n', ' ')[:150]
    src = d + '.es'
    if c == '25' and b[:4] != b'DKIF':                          # put the frames into a file that FFmpeg knows
        src = d + '.ivf'; at = 0; v = b'DKIF' + b'\0\0\x20\0VP80' + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + (25).to_bytes(4, 'little') + (1).to_bytes(4, 'little') + bytes(8)
        for k, l in enumerate(x for x in log if re.match(r'\d+: answer', x)): m = int(re.search(r'(\d+) bytes', l)[1]); v += (m.to_bytes(4, 'little') + k.to_bytes(8, 'little') + b[at:at + m]) if m else b''; at += m
        open(src, 'wb').write(v)
    r = run('ffmpeg', '-v', 'error', '-f', FMT[c], '-i', src, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-'); p = np.frombuffer(r.stdout, np.uint8); p = p[:len(p) // s * s].reshape(-1, s)
    a = np.fromfile(f'conf/enc/{i}.nv12', np.uint8); a = a[:len(a) // s * s].reshape(-1, s); P = []; Q = []; S = []; bad = 0
    rows = [x for x in log if re.match(r'\d+: answer 13, [1-9]', x)]; sums = [m[0] if (m := re.search(r'[0-9a-f]{8}/[0-9a-f]{8}', l)) else '' for l in rows]; num = [int(l.split(':')[0]) for l in rows]
    nv21 = any(x.startswith('0xf020=1') for x in o)
    for k in range(min(len(p), len(rows))):
        x = a[num[k] % len(a)]; y = p[k]; e = (x.astype(np.int32) - y) ** 2; P.append(e[:w * h].mean()); Q.append(e[w * h:].mean()); S.append(ssim(x[:w * h].reshape(h, w), y[:w * h].reshape(h, w)))
        bad += bool(sums[k]) and c not in ('23', '24') and f'{zlib.crc32(y[:w * h]):08x}/{zlib.crc32(y[w * h:]):08x}' != sums[k]
    db = lambda v: 10 * np.log10(65025 / max(np.mean(v), 1e-3)) if v else 0
    m = re.search(r'([\d.]+) ms each', t); q = f"{len(b):8d} bytes {db(P):6.2f}/{db(Q):5.2f} dB {np.mean(S) if S else 0:.4f} {m[1] if m else '?':>5s} ms"
    if len(p) != len(rows): q += f' {len(p)} of {len(rows)} PICTURES'
    if bad: q += f' {bad} MISMATCH'
    if r.stderr: q += ' FFMPEG: ' + r.stderr.decode().split('\n')[0][-80:]
    return b, q
def test(l):
    n, c, z, i, *o = l; first = None; line = f'{n:12s}'; same = wrong = 0
    for fw in F:
        b, q = check(fw, n, c, z, i, o); eq = first is not None and b and nals(b, c) == nals(first, c); same += bool(eq)
        line += f' | {q}' + (' same' if eq else ''); first = b if first is None else first; wrong += any(x in q for x in ('MISM', 'FFMP', 'PICT', 'fail', 'NOTH', 'exit'))
    return line, same, wrong
if __name__ == '__main__':
    if '-c' not in sys.argv: encode()                          # -c: only check what is there
    same = wrong = 0
    with ProcessPoolExecutor(8) as pool:
        for line, s, w in pool.map(test, L): print(line, flush=True); same += s; wrong += w
    print(f'{len(L)} tests, {same} with the same slices, {wrong} with errors')
