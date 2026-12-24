# SPDX-License-Identifier: MIT
"""usage: show.py TRACE.bin [first [last]]  - prints the recorded register accesses"""
import struct, sys
b = open(sys.argv[1], 'rb').read(); n, bad = struct.unpack_from('<2I', b); a = int(sys.argv[2]) if len(sys.argv) > 2 else 1; z = int(sys.argv[3]) if len(sys.argv) > 3 else n
print(n, 'records', hex(bad))
for i in range(a, min(z, n) + 1):
    pc, w, v, c = struct.unpack_from('<4I', b, 16 * i)
    print(f'{i:6d} {pc:05x} {"W" if w >> 31 else "r"}{["", "b", "h"][w >> 28 & 7] if (w >> 28 & 7) < 3 else "?"} {w & 0xfffff:05x} {v:08x}' + (f' x{c}' if c > 1 else ''))
