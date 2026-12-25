#!/usr/bin/env bash
# usage: run.sh STREAM...   - simulate and compare with out/tr/STREAM.bin
cd "$(dirname "$(realpath "$0")")/.."; mkdir -p out; sim/build.sh || exit 1
for s; do echo "== $s"; f=streams/$s.au; [ -e $f ] || f=conf/au/$s.au; timeout 60 ./out/sim $f ${PICS:-} > out/sim-$s.txt 2> out/sim-$s.err; tail -${ERR:-2} out/sim-$s.err; python3 -I sim/compare.py out/tr/$s.bin out/sim-$s.txt; done
