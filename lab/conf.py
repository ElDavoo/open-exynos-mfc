# SPDX-License-Identifier: MIT
"""usage: conf.py SOURCE NAME   - conf/au/NAME.au (one length-prefixed packet per picture) and conf/ref/NAME.md5 (per picture, NV12, from FFmpeg)"""
import hashlib, json, struct, subprocess, sys, os
src, name = sys.argv[1:3]
run = lambda *a: subprocess.run(a, capture_output=True, check=True).stdout
extra = sys.argv[3:]                                  # demuxer, for example -f h264
j = json.loads(run('ffprobe', '-v', 'error', *extra, '-show_entries', 'packet=pos,size:stream=width,height,codec_name,pix_fmt', '-of', 'json', src))
d = open(src, 'rb').read(); st = j['streams'][0]; w, h = st['width'], st['height']
out = b''; pos = 0
for p in j['packets']:
    n = int(p['size']); o = int(p['pos']) if 'pos' in p else pos
    out += struct.pack('<I', n) + d[o:o + n]; pos = o + n
open(f'conf/au/{name}.au', 'wb').write(out)
p = subprocess.Popen(['ffmpeg', '-v', 'error', *extra, '-i', src, '-fps_mode', 'passthrough', '-pix_fmt', 'nv12', '-f', 'rawvideo', '-'], stdout=subprocess.PIPE)
size = w * h * 3 // 2; md = []
while (b := p.stdout.read(size)): md.append(hashlib.md5(b).hexdigest())
open(f'conf/ref/{name}.md5', 'w').write(f'{w}x{h} {st["codec_name"]} {st["pix_fmt"]}\n' + '\n'.join(md) + '\n')
print(name, f'{w}x{h}', st['pix_fmt'], len(j['packets']), 'packets', len(md), 'pictures')
