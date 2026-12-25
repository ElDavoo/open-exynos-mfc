#!/usr/bin/env bash
# usage: clips.sh [-s] [NAME...]   - decodes the clips through Android's MediaCodec with the firmware in use, and compares each picture with FFmpeg's
cd "$(dirname "$(realpath "$0")")/.."; T=/data/local/tmp/clips; S=; [ "$1" = -s ] && { S=-s; shift; }
adb shell "mkdir -p $T; rm -f $T/*.sums"; A=
# after a crash files can be empty: compare the sizes
for f in out/clips/*.mp4 out/clips/*.webm out/clips/*.3gp out/ndkdec; do [ "$(adb shell "stat -c %s $T/${f##*/} 2>/dev/null" | tr -d '\r')" = "$(stat -c %s $f)" ] || adb push $f $T/ >/dev/null 2>&1; done; adb shell sync
comp() { case $1 in avc*) echo c2.v4l2.avc.decoder;; hevc*) echo c2.v4l2.hevc.decoder;; vp8*) echo c2.v4l2.vp8.decoder;; mpeg4*) echo c2.v4l2.mpeg4.decoder;; h263*) echo c2.v4l2.h263.decoder;; esac; }
for n in ${*:-$(ls out/clips | grep -E '\.(mp4|webm|3gp)$')}; do A="$A -- $(comp $n) $T/$n"; done
if [ "$ONE" ]; then for n in ${*:-$(ls out/clips | grep -E '\.(mp4|webm|3gp)$')}; do timeout 60 adb shell "$T/ndkdec $S $(comp $n) $T/$n"; done; else timeout 120 adb shell "$T/ndkdec $S ${A# --}"; fi
for n in ${*:-$(ls out/clips | grep -E '\.(mp4|webm|3gp)$')}; do rm -f /tmp/$n.sums; adb pull $T/$n.sums /tmp/ >/dev/null 2>&1; [ -s /tmp/$n.sums ] || { echo "  $n: NOTHING DECODED"; continue; }; python3 -I - $n <<'PY'
import sys
n=sys.argv[1]; a=open(f'out/clips/{n}.ref').read().split(); r=[l.split()[0] for l in open(f'/tmp/{n}.sums')]
if 'seek' in r: r=r[r.index('seek')+1:]
print(f'  {n}: {sum(x in a for x in r)} of {len(r)} pictures equal to FFmpeg\'s ({len(a)}), order '+('right' if [a.index(x) for x in r if x in a]==sorted(a.index(x) for x in r if x in a) else 'WRONG'))
PY
done
