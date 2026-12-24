#!/usr/bin/env bash
# usage: conform.sh FIRMWARE CODEC [NAME...]   - decodes the conformance videos (conf/au) on the tablet and compares every picture with FFmpeg's (conf/ref)
# results in out/conform-FIRMWARE.txt
cd "$(dirname "$(realpath "$0")")"; T=/data/local/tmp/mfc; F=$1; C=$2; shift 2; L=${*:-$(ls conf/ref | sed 's/\.md5$//')}; R=out/conform-$(basename ${F%.*}); mkdir -p $R; rm -f $R/*
adb get-state >/dev/null || exit 1
adb push $F $T/fw.bin >/dev/null; adb shell "mkdir -p $T/au"; adb push --sync conf/au/. $T/au/ >/dev/null 2>&1
adb shell "cd $T; mkdir -p res; rm -f res/*; for s in $(echo $L); do timeout 40 ./mfctool -m fw.bin $C au/\$s.au res/\$s.md5 2> res/\$s.log || echo \"exit \$?\" >> res/\$s.log; done"
adb pull $T/res/. $R/ >/dev/null 2>&1; python3 -I lab/score.py $R $L | tee $R.txt | tail -${LINES_OUT:-25}
