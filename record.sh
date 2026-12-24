#!/usr/bin/env bash
# usage: record.sh PICTURES NAME...   - records the original firmware's register accesses for conformance videos into out/tr
cd "$(dirname "$(realpath "$0")")"; T=/data/local/tmp/mfc; N=$1; shift
adb push out/traced.fw out/trace.bin $T/ >/dev/null 2>&1; adb shell "cd $T; mkdir -p tr; rm -f tr/*; for s in $(echo $*); do timeout 40 ./mfctool -m -n $N -x trace.bin -t tr/\$s.bin traced.fw ${CODEC:-0} au/\$s.au tr/\$s.md5 2>/dev/null; done"
adb pull $T/tr/. out/tr/ >/dev/null 2>&1; adb shell "rm -rf $T/tr"
