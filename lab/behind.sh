#!/usr/bin/env bash
# usage: behind.sh FIRMWARE ["CODEC..."]   - decodes a selection and lists every write behind a buffer, and the work memory against the original's
cd "$(dirname "$(realpath "$0")")/.."; T=/data/local/tmp/mfc
ONLY=$2; adb push $1 $T/fw.bin >/dev/null 2>&1; adb push s5p-mfc-v10.fw $T/o.bin >/dev/null 2>&1
L="0:$(ls conf/ref | sed 's/\.md5//' | grep -vxFf <(cat conf/hevc.txt conf/vp8.txt conf/m4.txt conf/h263.txt) | grep -vE '^(v8|m_|h_|big_hevc|size_hevc)' | tr '\n' ' ') 17:$(cat conf/hevc.txt | tr '\n' ' ') big_hevc_1920x1920 size_hevc 14:$(cat conf/vp8.txt | tr '\n' ' ') v8_1080 v8_alta v8_parts8 v8_size 3:$(cat conf/m4.txt | tr '\n' ' ') 8:$(cat conf/h263.txt | tr '\n' ' ')"
[ "$ONLY" ] && L=$(for x in $L; do case $x in *:*) c=${x%%:*}; x=${x#*:}; k=1;; esac; case " $ONLY " in *" $c "*) echo -n "${k:+$c:}$x "; k=;; esac; done)
adb shell "cd $T; for x in $(echo $L); do case \$x in *:*) c=\${x%%:*}; x=\${x#*:};; esac; ./mfctool -m fw.bin \$c au/\$x.au r.md5 > b.txt 2>&1; ./mfctool -m -n 1 o.bin \$c au/\$x.au r.md5 > o.txt 2>&1; grep BEHIND b.txt | sort | uniq -c | sed \"s/^/\$c \$x: /\"; a=\$(grep -m1 scratch b.txt); o=\$(grep -m1 scratch o.txt); [ \"\$a\" = \"\$o\" ] || echo \"\$c \$x: ours \$a | original \$o\"; done"
