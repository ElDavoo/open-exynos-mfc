#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: fuzz.sh [SECONDS] [SEEDS...]   - damaged videos against the decoders on the PC; needs clang with libFuzzer. JOBS=N processes; finds and inputs: ${OUT:-out/fuzz}
cd "$(dirname "$(realpath "$0")")/.."; S=${1:-60}; shift; export O=${OUT:-out/fuzz}; mkdir -p $O/corpus
export C="${CLANG:-clang} -DSIM -DWAIT=20 -DCORE_WAIT=20 -DCORE_IDLE=20 -Isim -O1 -g -w -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize=shift-base,signed-integer-overflow -fno-sanitize-recover=all"
echo stream pic conceal h264_parse h264 hevc_parse hevc vp8 mpeg4 mpeg2 | tr ' ' '\n' | xargs -P 12 -I{} sh -c '$C -c fw/{}.c -o $O/{}.o && objcopy --rename-section .data=fwdata --rename-section .bss=fwbss,alloc,load,data,contents $O/{}.o' || exit 1
$C -c sim/fuzz.c -o $O/main.o && ${CLANG:-clang} -fsanitize=fuzzer,address,undefined $O/*.o -o $O/fuzz || exit 1
for j in $(seq ${JOBS:-1}); do $O/fuzz -max_total_time=$S -max_len=${LEN:-6000} -timeout=5 -reload=5 -print_final_stats=1 -artifact_prefix=$O/ $O/corpus "$@" > $O/log$j 2>&1 & done; wait
grep -hE 'runtime error|ERROR: |SUMMARY' $O/log* | sed 's/==[0-9]*==//; s/0x[0-9a-f]*//g' | sort | uniq -c | sort -rn | head -20
echo "$(cat $O/log* | grep -oE 'executed_units: [0-9]+' | awk '{n += $2} END {print n + 0}') inputs, $(cat $O/log* | grep -oE 'cov: [0-9]+' | cut -d' ' -f2 | sort -n | tail -1) places reached"
