# SPDX-License-Identifier: MIT
import sys, os
d = sys.argv[1]; ok = bad = 0; rows = []
for n in sys.argv[2:]:
    ref = open(f'conf/ref/{n}.md5').read().split('\n')[1:-1]
    try: got = open(f'{d}/{n}.md5').read().split()
    except OSError: got = []
    log = open(f'{d}/{n}.log').read().strip().split('\n')[-1] if os.path.exists(f'{d}/{n}.log') else 'no log'
    same = sum(a == b for a, b in zip(ref, got)); full = same == len(ref) == len(got); ok += full; bad += not full
    if not full: rows.append(f'{n}: {same}/{len(ref)} identical, {len(got)} decoded; first difference {next((i for i, (a, b) in enumerate(zip(ref, got)) if a != b), min(len(ref), len(got)))}; {log[:90]}')
print('\n'.join(rows)); print(f'{ok} of {ok + bad} videos identical in every picture')
