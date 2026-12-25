#!/usr/bin/env bash
# usage: erec.sh LIST   - records the original firmware while it encodes. Lines of LIST: NAME CODEC WxH INPUT [name=value...]   (INPUT of conf/enc without .nv12)
# RECORDER=FILE: another build of the recorder. results: out/te/NAME.bin recording, NAME.es stream, NAME.log pictures
L=$(realpath "$1"); cd "$(dirname "$(realpath "$0")")/.."; T=/data/local/tmp/mfc; mkdir -p out/te
adb push ${RECORDER:-out/trace.bin} $T/trace.bin >/dev/null 2>&1; adb push out/traced.fw out/mfcenc $T/ >/dev/null 2>&1; adb push --sync conf/enc/. $T/enc/ >/dev/null 2>&1; C="cd $T; mkdir -p te; rm -f te/*;"
while read -r n c z i a; do [ -z "$i" ] || C="$C timeout 60 ./mfcenc traced.fw $c $z enc/$i.nv12 te/$n.es program=trace.bin trace=te/$n.bin $a 2>&1 | sed 's/^/$n: /'; mv te/$n.es.log te/$n.log;"; done < "$L"
echo "$C" > out/te/device.sh; adb push out/te/device.sh $T/erec.sh >/dev/null 2>&1; adb shell "sh $T/erec.sh" < /dev/null; adb pull $T/te/. out/te/ >/dev/null 2>&1; adb shell "rm -rf $T/te" < /dev/null
