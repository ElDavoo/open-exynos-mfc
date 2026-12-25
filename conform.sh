#!/usr/bin/env bash
# usage: conform.sh FIRMWARE CODEC [NAME...]   - decodes the conformance videos (conf/au) on the tablet and compares every picture with FFmpeg's (conf/ref)
# results in out/conform-FIRMWARE.txt, kernel log in out/conform-FIRMWARE.kmsg. KEEP=1 keeps the results of an earlier run and does the missing videos only
cd "$(dirname "$(realpath "$0")")"; T=/data/local/tmp/mfc; F=$1; C=$2; shift 2; L=${*:-$(ls conf/ref | sed 's/\.md5$//')}; R=out/conform-$(basename ${F%.*}); mkdir -p $R; [ "$KEEP" ] || rm -f $R/*
timeout 5 adb shell 'ls /dev/mfclab' >/dev/null || { echo 'no /dev/mfclab: lab.sh load'; exit 1; }
adb push $F $T/fw.bin >/dev/null 2>&1; adb shell "mkdir -p $T/au $T/res; rm -f $T/res/*"; adb push --sync conf/au/. $T/au/ >/dev/null 2>&1
timeout 900 adb shell "dmesg -w" > $R.kmsg 2>/dev/null & K=$!
for s in $L; do
	[ "$KEEP" ] && [ -s $R/$s.md5 ] && continue
	timeout 60 adb shell "cd $T; echo 'video $s' > /dev/kmsg; timeout 40 ./mfctool -m fw.bin $C au/$s.au res/$s.md5 2> res/$s.log || echo \"exit \$?\" >> res/$s.log; cat res/$s.log" > $R/$s.log 2>/dev/null || { echo "$s: the tablet does not answer"; break; }
	timeout 20 adb pull $T/res/$s.md5 $R/ >/dev/null 2>&1
done
kill $K 2>/dev/null; python3 -I lab/score.py $R $L > $R.txt; tail -${LINES_OUT:-25} $R.txt
