# SPDX-License-Identifier: MIT
"""usage: quality.py FIRMWARE CODEC NAME...   - decodes on the tablet and compares with FFmpeg's pictures: PSNR, largest difference (env IDCT=xvid ...)"""
import os, subprocess, sys
import numpy as np
fw, codec = sys.argv[1:3]; T = '/data/local/tmp/mfc'; adb = ['timeout', '60', 'adb']
run = lambda *a: subprocess.run(a, capture_output=True)
run(*adb, 'push', fw, T + '/fw.bin')
for n in sys.argv[3:]:
    head = open(f'conf/ref/{n}.md5').readline().split()[0]; w, h = (int(x) for x in head.split('x')); s = w * h * 3 // 2
    src = [f'conf/m4/{n}.{e}' for e in ('m4v', 'h263') if os.path.exists(f'conf/m4/{n}.{e}')][0]
    run(*adb, 'shell', f'cd {T}; timeout 40 ./mfctool fw.bin {codec} au/{n}.au q.nv12'); run(*adb, 'pull', T + '/q.nv12', '/tmp/q.nv12')
    b = np.fromfile('/tmp/q.nv12', np.uint8); b = b[:len(b) // s * s].reshape(-1, s)
    for idct in os.environ.get('IDCT', 'auto').split(','):
        a = np.frombuffer(run('ffmpeg', '-v', 'error', '-idct', idct, '-f', 'h263' if src.endswith('263') else 'm4v', '-i', src, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-').stdout, np.uint8)
        a = a[:len(a) // s * s].reshape(-1, s); m = min(len(a), len(b)); P = []; big = 0; same = 0
        for i in range(m):
            d = np.abs(a[i].astype(np.int16) - b[i]); e = float((d.astype(np.int32) ** 2).mean()); P.append(99 if not e else 10 * np.log10(65025 / e)); big = max(big, int(d.max())); same += not e
        print(f'{n:12s} {idct:7s} pictures {len(b)}/{len(a)}  identical {same}  PSNR lowest {min(P) if P else 0:.1f} first {P[0] if P else 0:.1f} mean {np.mean(P) if P else 0:.1f}  largest difference {big}')
