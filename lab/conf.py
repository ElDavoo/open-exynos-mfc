# SPDX-License-Identifier: MIT
"""usage: conf.py SOURCE NAME   - conf/au/NAME.au (one length-prefixed packet per picture) and conf/ref/NAME.md5 (per picture, NV12, from FFmpeg)"""
import hashlib, json, struct, subprocess, sys, os
src, name = sys.argv[1:3]
run = lambda *a: subprocess.run(a, capture_output=True, check=True).stdout
extra = sys.argv[3:]                                  # demuxer, for example -f h264
j = json.loads(run('ffprobe', '-v', 'error', *extra, '-show_entries', 'packet=pos,size:stream=width,height,codec_name,pix_fmt', '-of', 'json', src))
d = open(src, 'rb').read(); st = j['streams'][0]; w, h = st['width'], st['height']
out = b''; pos = 0
if d[:4] == b'DKIF':                                  # IVF: a header of 12 bytes before each picture
    j['packets'] = []; pos = struct.unpack_from('<H', d, 6)[0]
    while pos + 12 <= len(d):
        n = struct.unpack_from('<I', d, pos)[0]; j['packets'].append({'pos': pos + 12, 'size': n}); pos += 12 + n
for p in j['packets']:
    n = int(p['size']); o = int(p['pos']) if 'pos' in p else pos
    out += struct.pack('<I', n) + d[o:o + n]; pos = o + n
open(f'conf/au/{name}.au', 'wb').write(out)
# the size may change within a video: every picture as it is, not scaled to the first one
sizes = [tuple(int(x) for x in l.split(',')[:2]) for l in run('ffprobe', '-v', 'error', *extra, '-show_entries', 'frame=width,height', '-of', 'csv=p=0', src).decode().split()]
p = subprocess.Popen(['ffmpeg', '-v', 'error', *extra, '-i', src, '-fps_mode', 'passthrough', '-noautoscale', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-'], stdout=subprocess.PIPE)
md = [hashlib.md5(b).hexdigest() for b in (p.stdout.read(x * y + 2 * ((x + 1) // 2) * ((y + 1) // 2)) for x, y in sizes) if b]
open(f'conf/ref/{name}.md5', 'w').write(f'{w}x{h} {st["codec_name"]} {st["pix_fmt"]}\n' + '\n'.join(md) + '\n')
print(name, f'{w}x{h}', st['pix_fmt'], len(j['packets']), 'packets', len(md), 'pictures')
