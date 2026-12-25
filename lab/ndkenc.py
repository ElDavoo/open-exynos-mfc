# SPDX-License-Identifier: MIT
"""usage: ndkenc.py LIST [NAME...]   - encodes through Android's MediaCodec (lab/ndkenc.c), or with TOOL=v4l2enc directly
through the Linux driver (lab/v4l2enc.c), with the firmware in use, and checks the streams with FFmpeg
Lines of LIST: NAME avc|hevc|vp8|mpeg4|h263 WxH INPUT [name=value...]   (INPUT: conf/INPUT.nv12). A line that starts with + runs at the same time as the one before.
Prints pictures, bit rate against the wanted one, PSNR, key pictures. Results in out/ndk/. TABLET=... is put in front of adb. Needs numpy and ffmpeg"""
import os, re, subprocess, sys
import numpy as np
T = '/data/local/tmp/mfc'; adb = os.environ.get('TABLET', '').split() + ['adb']; tool = os.environ.get('TOOL', 'ndkenc'); D = 'out/ndk' if tool == 'ndkenc' else 'out/v4l2'; os.makedirs(D, exist_ok=True)
run = lambda *a, **k: subprocess.run(a, capture_output=True, stdin=subprocess.DEVNULL, **k)
L = [l.split() for l in open(sys.argv[1]) if l.strip() and l[0] != '#']; G = []
for l in L:
    if l[0][0] == '+': l[0] = l[0][1:]; G[-1].append(l)
    else: G.append([l])
G = [g for g in G if len(sys.argv) < 3 or any(l[0] in sys.argv[2:] for l in g)]; L = [l for g in G for l in g]
if not os.environ.get('CHECK'):
    push = f'"$@" push out/{tool} {T}/{tool}\n"$@" shell mkdir -p {T}/rc {T}/enc\n'
    for i in {l[3] for l in L}:
        t = f'{T}/{i}.nv12'; push += f'[ "$("$@" shell stat -c %s {t} 2>/dev/null)" = {os.path.getsize(f"conf/{i}.nv12")} ] || "$@" push conf/{i}.nv12 {t}\n'
    C = f'cd {T}; rm -rf no; mkdir no; dmesg -c > /dev/null\n'
    for g in G: C += f'timeout 100 ./{tool} ' + ' -- '.join((f'c2.v4l2.{c}.encoder' if tool == 'ndkenc' else c) + f' {z} {i}.nv12 no/{n}.es {" ".join(o)}' for n, c, z, i, *o in g) + f' > no/{g[0][0]}.txt 2>&1; echo "exit $?" >> no/{g[0][0]}.txt\n'
    open(f'{D}/run.sh', 'w').write(C + 'dmesg | grep -iE "mfc|sysmmu|vb2" | tail -5\n')
    open(f'{D}/pc.sh', 'w').write(push + f'"$@" push {D}/run.sh {T}/nrun.sh\n"$@" shell sh {T}/nrun.sh\n"$@" pull {T}/no/. {D}/ >/dev/null\n'); k = adb.index('adb')
    for l in L:
        for x in ('es', 'es.log', 'txt'):
            if os.path.exists(f'{D}/{l[0]}.{x}'): os.remove(f'{D}/{l[0]}.{x}')
    r = run(*adb[:k], 'bash', f'{D}/pc.sh', *adb[k:]); s = [x for x in r.stdout.decode().split('\n') if x and 'pushed' not in x]
    if s: print('\n'.join(s[-6:]))
FMT = {'avc': 'h264', 'hevc': 'hevc', 'vp8': 'ivf', 'mpeg4': 'm4v', 'h263': 'h263'}
for g in G:
    for n, c, z, i, *o in g:
        O = dict(x.split('=') for x in o); w, h = (int(x) for x in z.split('x')); s = w * h * 3 // 2; f = f'{D}/{n}.es'; fps = int(O.get('fps', 30)); t = ''
        try: t = open(f'{D}/{g[0][0]}.txt').read(); b = open(f, 'rb').read(); log = open(f + '.log').read().split('\n')
        except OSError: print(f'{n:10s} NOTHING {t.strip()[-100:]}'); continue
        why = re.search(rf'{n}\.es: .*FAILED: (.*)', t); R = [[int(x) for x in l.split()] for l in log if re.match(r'\d+ \d+ \d+$', l)]; P = [r for r in R if not r[1] & 2]
        if c == 'vp8':
            at = 0; v = b'DKIF' + b'\0\0\x20\0VP80' + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + (25).to_bytes(4, 'little') + (1).to_bytes(4, 'little') + bytes(8)
            for k, r in enumerate(R):
                if not r[1] & 2: v += r[0].to_bytes(4, 'little') + k.to_bytes(8, 'little') + b[at:at + r[0]]
                at += r[0]
            f = f'{D}/{n}.ivf'; open(f, 'wb').write(v)
        r = run('ffmpeg', '-v', 'error', '-f', FMT[c], '-i', f, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-'); p = np.frombuffer(r.stdout, np.uint8); p = p[:len(p) // s * s].reshape(-1, s)
        a = np.memmap(f'conf/{i}.nv12', np.uint8, 'r'); a = a[:len(a) // s * s].reshape(-1, s); E = [((a[round(q[2] * fps / 1e6) % len(a)].astype(np.int32) - y) ** 2)[:w * h].mean() for q, y in zip(P, p)]
        size = sum(q[0] for q in P); rate = size * 8 * fps / max(len(P), 1); db = lambda v: 10 * np.log10(65025 / max(np.mean(v), 1e-3)) if len(v) else 0
        m = re.search(rf'{n}\.es: .*?([\d.]+) per second', t)
        print(f'{n:10s} {len(P)} pictures, {rate / 1000:.0f} of {int(O.get("rate", 1000000)) / 1000:.0f} kbit/s, {db(E):.2f} dB (worst {min((db([x]) for x in E), default=0):.1f}), largest {max((q[0] for q in P), default=0)}, key {[k for k, q in enumerate(P) if q[1] & 1][:12]}, {m[1] if m else "?"} per second'
              + (f', {len(p)} DECODED' if len(p) != len(P) else '') + (f', FAILED {why[1]}' if why else '') + (' FFMPEG ' + r.stderr.decode().split('\n')[0][-90:] if r.stderr else ''))
