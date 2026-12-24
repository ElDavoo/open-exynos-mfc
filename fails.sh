#!/usr/bin/env bash
# usage: fails.sh FIRMWARE CODEC [NAME...]  - like conform.sh, but shows only the videos that are not identical
LINES_OUT=9999 "$(dirname "$(realpath "$0")")"/conform.sh "$@" > /tmp/fails.txt 2>&1; python3 -I -c "
import re
for l in open('/tmp/fails.txt'):
    m=re.search(r': (\d+)/(\d+) identical',l)
    if 'pushed' not in l and (not m or m[1]!=m[2]): print(l.rstrip())"
