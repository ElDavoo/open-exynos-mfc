# SPDX-License-Identifier: MIT
"""usage: conceal.py CODEC HOW N NAME FIRMWARE...   - damages conf/au/NAME.au with lab/damage.py, decodes it with each firmware on the tablet and
compares with the undamaged video (the first firmware decodes it): mean and lowest PSNR of the pictures. Env SEEDS (3)"""
import os, subprocess, sys
import numpy as np
codec, how, n, name = sys.argv[1:5]; T = '/data/local/tmp/mfc'; kind = 'hevc' if codec == '17' else 'raw' if codec == '14' else 'mpeg2' if codec == '13' else 'h264'
def run(*a): return subprocess.run(a, capture_output=True, text=True)
def decode(fw, au, out):
    run('adb', 'push', fw, T + '/fw.bin'); r = run('adb', 'shell', f'cd {T}; rm -f q.nv12; timeout 40 ./mfctool fw.bin {codec} {au} q.nv12'); run('adb', 'pull', T + '/q.nv12', out)
    b = np.fromfile(out, np.uint8); return b[:len(b) // S * S].reshape(-1, S), (r.stdout + r.stderr).strip().split('\n')[-1][:60]
w, h = (int(x) for x in open(f'conf/ref/{name}.md5').readline().split()[0].split('x')); S = w * h * 3 // 2
run('adb', 'push', f'conf/au/{name}.au', T + '/good.au'); good, _ = decode(sys.argv[5], 'good.au', '/tmp/q.nv12')
for seed in range(int(os.environ.get('SEEDS', 3))):
    text = run(sys.executable, '-I', 'lab/damage.py', how, n, f'conf/au/{name}.au', '/tmp/bad.au', str(seed), kind); run('adb', 'push', '/tmp/bad.au', T + '/bad.au')
    if text.returncode: sys.exit(text.stderr)
    for fw in sys.argv[5:]:
        b, last = decode(fw, 'bad.au', '/tmp/q.nv12'); m = min(len(b), len(good)); P = []
        for i in range(m):
            e = float(((good[i].astype(np.int16) - b[i]).astype(np.int32) ** 2).mean()); P.append(min(60, 10 * np.log10(65025 / e)) if e else 60)
        print(f'{name[:12]:12s} {how} 1/{n} seed {seed} {text.stdout.split(" slices")[0]:10s} {os.path.basename(fw)[:-4]:9s} pictures {len(b)}/{len(good)}  PSNR mean {np.mean(P) if P else 0:.1f} lowest {min(P) if P else 0:.1f}  untouched {sum(p == 60 for p in P)}', '' if 'frames' in last or 'pictures' in last else last)
