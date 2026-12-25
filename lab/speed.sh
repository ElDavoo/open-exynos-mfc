#!/usr/bin/env bash
# usage: speed.sh FIRMWARE...   - time for each picture, for some videos of 1920x1080 and small ones
cd "$(dirname "$(realpath "$0")")/.."; T=/data/local/tmp/mfc
for f in "$@"; do adb push $f $T/fw.bin >/dev/null 2>&1; echo "== $f"; for v in "0 high1080" "0 high" "0 au/CAPAMA3_Sand_F" "0 au/src19td.IBP" "17 au/AMP_D_Hisilicon" "17 au/WPP_A_ericsson_MAIN_2" "17 hfull" "14 au/v8_1080" "14 au/vp80-007" "3 au/m_fhd" "3 au/m_slices" "8 au/h_cif"; do set -- $v; echo "$2: $(timeout 60 adb shell "cd $T; TIME=1 ./mfctool -m fw.bin $1 $2.au r.md5 2>&1" | grep TIME)"; done; done
