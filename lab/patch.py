# SPDX-License-Identifier: MIT
"""usage: patch.py NAME NEW FIELD=VALUE...  - conf/au/NAME.au with other values in its headers, as conf/au/NEW.au (needs MPEG4=1 NOTE=1 out/sim)"""
import os, struct, subprocess, sys
name, new = sys.argv[1:3]; want = dict(x.split('=') for x in sys.argv[3:]); d = open(f'conf/au/{name}.au', 'rb').read(); au = []; p = 0
while p + 4 <= len(d): n = struct.unpack_from('<I', d, p)[0]; au.append(bytearray(d[p + 4:p + 4 + n])); p += 4 + n
o = subprocess.run(['out/sim', f'conf/au/{name}.au'], env=dict(os.environ, NOTE='1', MPEG4='1'), capture_output=True, text=True).stdout; done = set()
for l in o.splitlines():
    if l[:2] != 'N ': continue
    _, k, f, pos, n = l.split(); k = max(int(k) - 1, 0); pos = int(pos); n = int(n)
    if f not in want or (k, pos) in done: continue
    done.add((k, pos)); v = int(want[f])
    for i in range(n):
        b = pos + i; m = 128 >> (b & 7); au[k][b >> 3] = (au[k][b >> 3] & ~m) | (m if v >> (n - 1 - i) & 1 else 0)
open(f'conf/au/{new}.au', 'wb').write(b''.join(struct.pack('<I', len(a)) + a for a in au)); open(f'conf/m4/{new}.m4v', 'wb').write(b''.join(au)); print(new, len(done), 'fields changed')
