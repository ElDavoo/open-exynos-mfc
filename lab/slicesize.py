#!/usr/bin/env python3
"""slicesize.py LIMIT FILE... - sizes in bytes of the slices (H.264, HEVC) or video packets (MPEG-4) of encoded streams"""
import re, sys
for name in sys.argv[2:]:
    d = open(name, 'rb').read(); at = []
    if d[:4] == b'\x00\x00\x01\xb0' or re.search(rb'\x00\x00\x01\xb6', d[:200]):		# MPEG-4: pictures and resync markers
        P = 0
        for m in re.finditer(rb'\x00\x00(\x01[\xb0-\xb6\x00-\x2f]|[\x80-\xff]|[\x40-\x7f])', d):
            if d[m.start() + 2] == 1:
                if d[m.start() + 3] == 0xb6: P = d[m.start() + 4] >> 6
                at.append((m.start(), d[m.start() + 3] == 0xb6))
            elif P or d[m.start() + 2] >= 0x80: at.append((m.start(), True))	# 15 + fcode zeros
    else:
        hevc = bool(re.search(rb'\x00\x00\x01[\x40\x42]\x01', d[:300]))
        for m in re.finditer(rb'\x00\x00\x00\x01(.)', d, re.S):
            t = m[1][0] >> 1 & 63 if hevc else m[1][0] & 31
            at.append((m.start(), t < 32 if hevc else t in (1, 5)))
    s = [b[0] - a[0] for a, b in zip(at, at[1:] + [(len(d), False)]) if a[1]]; n = int(sys.argv[1])
    print(f'{name.split("/")[-1]}: {len(s)} slices, mean {sum(s) / len(s):.0f}, largest {max(s)}' + (f', {sum(x > n for x in s)} TOO LARGE' if max(s) > n else ''))
