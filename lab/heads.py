#!/usr/bin/env python3
# usage: heads.py CODEC IN.au OUTDIR  - test data for the end of a buffer: the headers of the first picture alone, then the video;
# variants with zeros behind the header (z0 to z64) and with a start code cut in two by the end (cut1 to cut3). Run mfctool with
# BEHIND_DATA=1, which puts the next picture directly behind the data, as in a buffer that is used again.
import os, struct, sys
codec, path, out = sys.argv[1:]
d = open(path, 'rb').read(); o = 0; frames = []
while o < len(d):
    n, = struct.unpack_from('<I', d, o); frames.append(d[o + 4:o + 4 + n]); o += 4 + n
b = frames[0]
def first(t):  # a start code that begins a picture
    return {'mpeg2': t in (0, 0xb8), 'h264': t & 31 in (1, 5), 'hevc': (t >> 1 & 63) < 32, 'mpeg4': t in (0xb3, 0xb6)}[codec]
i = b.find(b'\0\0\1')
while i >= 0 and not first(b[i + 3]): i = b.find(b'\0\0\1', i + 3)
if i <= 0: sys.exit('no header in the first picture')
if codec in ('h264', 'hevc') and b[i - 1] == 0: i -= 1
name = os.path.basename(path)[:-3]
def write(tag, chunks): open(f'{out}/{name}-{tag}.au', 'wb').write(b''.join(struct.pack('<I', len(c)) + c for c in chunks))
for z in (0, 1, 2, 3, 4, 5, 16, 64): write(f'z{z}', [b[:i] + bytes(z)] + frames)
for k in (1, 2, 3): write(f'cut{k}', [b[:i] + b'\0\0\1'[:k], b'\0\0\1'[k:] + b[i:]] + frames)
