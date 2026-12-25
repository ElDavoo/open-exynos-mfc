# SPDX-License-Identifier: MIT
"""usage: map.py CODEC NAME PICTURE FIRMWARE  - which macroblocks differ from FFmpeg: . equal, + small, # large"""
import subprocess, sys, os
import numpy as np
codec, n, k, fw = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]; T = '/data/local/tmp/mfc'; adb = ['timeout', '60', 'adb']; run = lambda *a: subprocess.run(a, capture_output=True)
w, h = (int(x) for x in open(f'conf/ref/{n}.md5').readline().split()[0].split('x')); s = w * h + 2 * ((w + 1) // 2) * ((h + 1) // 2)
src = [f'conf/m4/{n}.{e}' for e in ('m4v', 'h263') if os.path.exists(f'conf/m4/{n}.{e}')][0]; fmt = 'h263' if src.endswith('263') else 'm4v'
a = np.frombuffer(run('ffmpeg', '-v', 'error', '-f', fmt, '-i', src, '-frames:v', str(k + 1), '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-').stdout, np.uint8)[k * s:]
run(*adb, 'push', fw, T + '/fw.bin'); run(*adb, 'shell', f'cd {T}; timeout 40 ./mfctool -n {k + 1} fw.bin {codec} au/{n}.au q.nv12'); run(*adb, 'pull', T + '/q.nv12', '/tmp/q.nv12')
b = np.fromfile('/tmp/q.nv12', np.uint8)[k * s:]
y = lambda v: v[:w * h].reshape(h, w).astype(int); A, B = y(a), y(b); d = np.abs(A - B)
for j in range(0, h, 16): print(''.join('.' if x <= 4 else '+' if x < 20 else '#' for x in (d[j:j + 16, i:i + 16].max() for i in range(0, w, 16))))
q = [(j, i) for j in range(0, h, 16) for i in range(0, w, 16) if d[j:j + 16, i:i + 16].max() > 4]; print(len(q), 'blocks')
np.save('/tmp/map_a.npy', A); np.save('/tmp/map_b.npy', B)
