#!/usr/bin/env bash
# usage: run.sh STREAM...   - simulate and compare with out/tr/STREAM.bin
cd "$(dirname "$(realpath "$0")")/.."; ${NDK:?set NDK to an Android NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/clang -DSIM -g -O1 -Wall -Wno-unused-function -c -o /dev/null fw/h264.c 2>/dev/null
gcc -DSIM -g -O1 -fsanitize=address,undefined -Wall -Wno-unused-function -o out/sim sim/sim.c fw/stream.c fw/pic.c fw/h264_parse.c fw/h264.c || exit 1
for s; do echo "== $s"; f=streams/$s.au; [ -e $f ] || f=conf/au/$s.au; timeout 60 ./out/sim $f ${PICS:-} > out/sim-$s.txt 2> out/sim-$s.err; tail -${ERR:-2} out/sim-$s.err; python3 -I sim/compare.py out/tr/$s.bin out/sim-$s.txt; done
