# SPDX-License-Identifier: MIT
"""usage: ratetest.py LIST [@]FIRMWARE...   - rate control: encodes long videos (conf/rc/NAME.nv12) on the tablet at several bit rates and compares the firmwares
Lines of LIST: NAME CODEC WxH INPUT FPS KBIT,KBIT,... [name=value of mfcenc...]; q20,q30,... instead of KBIT: fixed QP.
A FIRMWARE can have a name and options of its own: NAME=FILE:name=value:name=value. @FIRMWARE: its results are there already. ONLY=regex, TABLET as in enctest.py
rate: bits used against the target; buf: seconds of the target rate that a receiver has to buffer; big: largest picture after the first, in average pictures;
PSNR of luma: mean and the worst tenth; SSIM. Last column: bits for the same PSNR and the same SSIM against the first firmware (Bjontegaard)"""
import os, re, subprocess, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
args = [a for a in sys.argv[1:] if a[0] != '-']; T = '/data/local/tmp/mfc'; adb = os.environ.get('TABLET', '').split() + ['adb']; only = re.compile(os.environ.get('ONLY', ''))
run = lambda *a, **k: subprocess.run(a, capture_output=True, stdin=subprocess.DEVNULL, **k); L = [l.split() for l in open(args[0]) if l.strip() and l[0] != '#']; L = [l for l in L if only.search(l[0])]
F = {}; X = {}
for f in args[1:]: g, *o = f.split(':'); n, _, g = g.rpartition('=') if '=' in g else (os.path.splitext(os.path.basename(g.strip('@')))[0], '', g); F[n] = g; X[n] = o; FMT = {'20': 'h264', '23': 'm4v', '24': 'h263', '25': 'ivf', '26': 'hevc'}
def encode():
    C = f'cd {T}; rm -rf ro; mkdir ro\n'; push = 'set -e\n"$@" push --sync conf/rc/. ' + T + '/rc/\n'
    for fw in F:
        if F[fw][0] == '@': continue
        push += f'"$@" push {F[fw]} {T}/{fw}.bin\n'; C += f'mkdir ro/{fw}\n'
        for n, c, z, i, fps, rates, *o in L:
            for r in rates.split(','): C += f"timeout 100 ./mfcenc {fw}.bin {c} {z} rc/{i}.nv12 ro/{fw}/{n}-{r}.es {f'qp={r[1:]}' if r[0] == 'q' else f'fps={fps} rate={r}000'} {' '.join(o)} {' '.join(X[fw])} copt={'1' if c == '20' else '0x1000' if c == '25' else '0x10' if c == '26' else '0'} 2>ro/{fw}/{n}-{r}.txt\n"
    os.makedirs('out/rate', exist_ok=True); open('out/rate/run.sh', 'w').write(C); push += f'"$@" push out/rate/run.sh {T}/run.sh\n"$@" shell sh {T}/run.sh\n"$@" pull {T}/ro/. out/rate/\n'
    open('out/rate/pc.sh', 'w').write(push); k = adb.index('adb'); r = run(*adb[:k], 'bash', 'out/rate/pc.sh', *adb[k:])
    if r.returncode: print(r.stderr.decode()[-300:])
def check(a):
    fw, n, c, z, i, fps, r = a; d = f'out/rate/{fw}/{n}-{r}'; w, h = (int(x) for x in z.split('x')); fps = float(fps)
    try: log = [l for l in open(d + '.es.log') if re.match(r'\d+: answer 13', l)]; b = open(d + '.es', 'rb').read()
    except OSError: return None
    size = np.array([int(re.search(r'(\d+) bytes', l)[1]) for l in log]) * 8.0; src = d + '.es'
    if len(size) < 10: return None
    if c == '25':
        src = d + '.ivf'; at = 0; v = b'DKIF' + b'\0\0\x20\0VP80' + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + (25).to_bytes(4, 'little') + (1).to_bytes(4, 'little') + bytes(8)
        for k, m in enumerate(int(x) // 8 for x in size):
            if m: v += m.to_bytes(4, 'little') + k.to_bytes(8, 'little') + b[at:at + m]; at += m
        open(src, 'wb').write(v)
    # a picture that was left out shows the one before
    use = np.cumsum(size > 0) - 1; o = {}
    if (size == 0).any():
        p = run('ffmpeg', '-v', 'error', '-f', FMT[c], '-i', src, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-').stdout; s = w * h * 3 // 2; raw = d + '.nv12'
        with open(raw, 'wb') as f: [f.write(p[int(u) * s:int(u) * s + s]) for u in use]
        inp = ['-f', 'rawvideo', '-pix_fmt', 'nv12', '-s', z, '-r', '25', '-i', raw]
    else: inp = ['-f', FMT[c], '-i', src]
    run('ffmpeg', '-v', 'error', *inp, '-f', 'rawvideo', '-pix_fmt', 'nv12', '-s', z, '-r', '25', '-i', f'conf/rc/{i}.nv12', '-frames:v', str(len(size)), '-lavfi',
        f'[0:v]setpts=N/25/TB,format=yuv420p,split[a][b];[1:v]setpts=N/25/TB,format=yuv420p,split[c][d];[a][c]psnr=shortest=1:stats_file={d}.psnr[x];[b][d]ssim=shortest=1:stats_file={d}.ssim[y]', '-map', '[x]', '-f', 'null', '-', '-map', '[y]', '-f', 'null', '-')
    if os.path.exists(d + '.nv12'): os.remove(d + '.nv12')
    m = np.array([float(x) for x in re.findall(r'mse_y:([\d.]+)', open(d + '.psnr').read())]); s = np.array([float(x) for x in re.findall(r'Y:([\d.]+)', open(d + '.ssim').read())]); p = 10 * np.log10(65025 / np.maximum(m, 0.01))
    t = size.mean() if r[0] == 'q' else int(r) * 1000 / fps; lvl = up = 0.0
    for x in size: lvl = max(0.0, lvl + x - t); up = max(up, lvl)
    return dict(rate=size.sum() / len(size) / t, buf=up / t / fps, big=size[1:].max() / t, psnr=p.mean(), low=np.sort(p)[:max(1, len(p) // 10)].mean(), ssim=s.mean(), kbit=size.sum() / len(size) * fps / 1000, n=len(p), skip=int((size == 0).sum()))
def bd(a, b, key):
    """difference of the rate at the same quality in %, over the range that both have"""
    f = (lambda v: -np.log(1 - v)) if key == 'ssim' else (lambda v: v); x = [sorted((f(r[key]), np.log(r['kbit'])) for r in s) for s in (a, b)]; lo = max(v[0][0] for v in x); hi = min(v[-1][0] for v in x)
    if hi - lo < 1e-3 or len(a) < 3: return float('nan')
    g = np.linspace(lo, hi, 50); y = [np.interp(g, [p[0] for p in v], [p[1] for p in v]) for v in x]; return (np.exp((y[1] - y[0]).mean()) - 1) * 100
if __name__ == '__main__':
    if any(f[0] != '@' for f in F.values()): encode()
    J = [(fw, n, c, z, i, fps, r) for n, c, z, i, fps, rates, *o in L for r in rates.split(',') for fw in F]; tot = []
    with ProcessPoolExecutor(6) as pool: R = dict(zip(J, pool.map(check, J)))
    for n, c, z, i, fps, rates, *o in L:
        S = {fw: [R[fw, n, c, z, i, fps, r] for r in rates.split(',')] for fw in F}
        for k, r in enumerate(rates.split(',')):
            line = f'{n:8s} {r:>5s} k'
            for fw in F:
                x = S[fw][k]; line += ' | ' + ('nothing' if not x else f"rate {x['rate']:4.2f} buf {x['buf']:4.2f} big {x['big']:4.1f} {x['psnr']:5.2f}/{x['low']:5.2f} dB {x['ssim']:.4f}" + (f" left out {x['skip']}" if x['skip'] else ''))
            if not os.environ.get('SUM'): print(line, flush=True)
        for fw in list(F)[1:]:
            if all(S[fw]) and all(S[list(F)[0]]): v = bd(S[list(F)[0]], S[fw], 'psnr'), bd(S[list(F)[0]], S[fw], 'ssim'); tot.append((fw,) + v); print(f'   {fw}: bits for the same PSNR {v[0]:+.1f} %, SSIM {v[1]:+.1f} %')
    for fw in list(F)[1:]: t = np.array([x[1:] for x in tot if x[0] == fw]); print(f'{fw}: mean PSNR {np.nanmean(t[:, 0]):+.1f} %, SSIM {np.nanmean(t[:, 1]):+.1f} %')
