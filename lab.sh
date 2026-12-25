#!/usr/bin/env bash
# usage: lab.sh load|unload                      - swap the ROM's video driver for mfclab, or back
#        lab.sh run FIRMWARE.bin STREAM [args]   - decode streams/STREAM.au and compare every picture with FFmpeg's
cd "$(dirname "$(realpath "$0")")"; T=/data/local/tmp/mfc
[ "$(adb shell id -u)" = 0 ] || { adb root >/dev/null; sleep 3; adb wait-for-device; }
case $1 in
load) adb shell "su -c 'mkdir -p $T; chown shell $T; dmesg -c >/dev/null; rmmod s5p_mfc 2>/dev/null; rmmod mfclab 2>/dev/null'"; adb push lab/mfclab.ko out/mfctool streams/*.au $T/ 2>&1 | tail -1; adb shell "su -c 'insmod $T/mfclab.ko; dmesg | tail -3; ls -lZ /dev/mfclab'";;
unload) adb shell "su -c 'rmmod mfclab; insmod /vendor_dlkm/lib/modules/s5p-mfc.ko; dmesg | grep registered | tail -2'";;
run) F=$2; S=$3; shift 3; adb push $F $T/fw.bin >/dev/null 2>&1
 timeout 90  adb shell "su -c 'cd $T; timeout 60 ./mfctool $* fw.bin ${CODEC:-0} $S.au out.nv12; chmod 644 out.nv12 trace.bin 2>/dev/null'" 2>&1; timeout 60 adb pull $T/out.nv12 out/$S.nv12 >/dev/null 2>&1; case "$*" in *-t*) adb pull $T/trace.bin out/trace-$S.bin 2>&1 | tail -1;; esac
 case $S in intra|base|hintra|hbase|v8base) z=320x240;; base-ref|slices|m4simple|h263base) z=352x288;; main|hmain|v8parts|m4adv) z=640x360;; high|hfull) z=1280x720;; high1080) z=1920x1080;; inter) z=720x576;; esac
 python3 -I lab/compare.py streams/$S.nv12 out/$S.nv12 $z;;
esac
