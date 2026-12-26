#!/usr/bin/env bash
# usage: driver.sh MODULE.ko|original  - loads this s5p-mfc module and tests what the driver itself does wrong: H.264 profile, VP8 and HEVC rate, flush
A="adb"; T=/data/local/tmp/mfc; H=$(dirname "$(realpath "$0")")
[ "$1" = original ] && K=/vendor_dlkm/lib/modules/s5p-mfc.ko || { $A push "$1" $T/test.ko >/dev/null; K=$T/test.ko; }
$A shell "test -s $T/drv.nv12" || $A push "$H/../conf/rc/cif.nv12" $T/drv.nv12 >/dev/null
$A shell "su -c 'cd $T; rmmod s5p_mfc; insmod $K || echo NOT LOADED; sleep 1; dmesg -c >/dev/null; mkdir -p drv; cd drv
for p in 0 1 2 4; do timeout 20 ../v4l2enc avc 352x288 ../drv.nv12 p\$p.es frames=5 hqi=26 hqp=28 joined=1 hprofile=\$p >/dev/null; done
timeout 30 ../v4l2enc vp8 352x288 ../drv.nv12 vp8.es frames=150 rc=1 rate=500000 gop=150 >/dev/null
timeout 30 ../v4l2enc hevc 352x288 ../drv.nv12 hevc.es frames=150 rc=1 rate=400000 gop=150 joined=1 emax=51 >/dev/null
for c in avc hevc vp8 mpeg4 h263; do bad=0; for n in 1 3 7 12 20 33; do timeout 20 ../ndkenc c2.v4l2.\$c.encoder 352x288 ../drv.nv12 f.es frames=60 flush=\$n > f.txt 2>&1 || bad=\$((bad+1)); done; echo \"flush \$c: \$bad of 6 failed\"; done
echo \"kernel: \$(dmesg | grep -c \"timed out\") timeouts, \$(dmesg | grep -cE \"WARNING|Oops|BUG\") warnings\"; chmod -R a+r .'"
D=$(mktemp -d); $A pull $T/drv "$D" >/dev/null 2>&1
python3 -I - "$D/drv" <<'PY'
import sys, os
d = sys.argv[1]; name = {66: 'baseline', 77: 'main', 100: 'high'}
for p, want in (0, 'baseline'), (1, 'constrained baseline'), (2, 'main'), (4, 'high'):
    b = open(f'{d}/p{p}.es', 'rb').read(); i = b.find(b'\0\0\1\x67')
    print(f'H.264 asked for {want}: profile_idc {b[i+4]} ({name.get(b[i+4])}), constraint flags {b[i+5]:02x}' if i >= 0 else f'H.264 {want}: no SPS')
for f, r in ('vp8', 500), ('hevc', 400):
    n = os.path.getsize(f'{d}/{f}.es'); k = sum(1 for _ in open(f'{d}/{f}.es.log')); print(f'{f}: {n * 8 / (k / 30) / 1000:.0f} kbit/s, asked for {r} ({k} buffers)')
PY
rm -r "$D"
