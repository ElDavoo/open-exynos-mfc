# SPDX-License-Identifier: MIT
"""usage: perpic.py CODEC NAME FIRMWARE...  - PSNR of each picture against FFmpeg's, with the picture types"""
import subprocess, sys, os
import numpy as np
codec, n = sys.argv[1:3]; T = '/data/local/tmp/mfc'; adb = ['timeout', '60', 'adb']; run = lambda *a: subprocess.run(a, capture_output=True)
w, h = (int(x) for x in open(f'conf/ref/{n}.md5').readline().split()[0].split('x')); s = w * h * 3 // 2
src = [f'conf/m4/{n}.{e}' for e in ('m4v', 'h263') if os.path.exists(f'conf/m4/{n}.{e}')][0]; fmt = 'h263' if src.endswith('263') else 'm4v'
t = run('ffprobe', '-v', 'error', '-f', fmt, '-show_entries', 'frame=pict_type', '-of', 'csv=p=0', src).stdout.decode().split(); print('type      ', ' '.join(f'{x.strip(","):>4s}' for x in t))
a = np.frombuffer(run('ffmpeg', '-v', 'error', '-f', fmt, '-i', src, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-').stdout, np.uint8).reshape(-1, s)
for fw in sys.argv[3:]:
    run(*adb, 'push', fw, T + '/fw.bin'); run(*adb, 'shell', f'cd {T}; timeout 40 ./mfctool fw.bin {codec} au/{n}.au q.nv12'); run(*adb, 'pull', T + '/q.nv12', f'/tmp/q_{os.path.basename(fw)[:3]}.nv12')
    b = np.fromfile(f'/tmp/q_{os.path.basename(fw)[:3]}.nv12', np.uint8); b = b[:len(b) // s * s].reshape(-1, s); P = []
    for i in range(min(len(a), len(b))): e = float(((a[i].astype(np.int32) - b[i]) ** 2).mean()); P.append(99 if not e else 10 * np.log10(65025 / e))
    print(f'{os.path.basename(fw)[:9]:10s}', ' '.join(f'{x:4.0f}' for x in P))
