# SPDX-License-Identifier: MIT
"""usage: against.py RESULTS NAME...  - checksums of our firmware against those of the original (conf/orig)"""
import sys
ok = 0
for n in sys.argv[2:]:
    try: a = open(f'conf/orig/{n}.md5').read().split(); b = open(f'{sys.argv[1]}/{n}.md5').read().split()
    except OSError as e: print(n, e); continue
    same = sum(x == y for x, y in zip(a, b)); ok += same == len(a) == len(b)
    if not same == len(a) == len(b): print(f'{n}: original {len(a)} pictures, ours {len(b)}, identical {same}, first difference {next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))}')
print(ok, 'of', len(sys.argv) - 2, 'like the original')
