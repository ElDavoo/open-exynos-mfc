#!/usr/bin/env bash
# usage: make2.sh   - pictures with lengths and FFmpeg's checksums for the HEVC and VP8 conformance videos (needs ffmpeg)
cd "$(dirname "$(realpath "$0")")/.."; mkdir -p conf/au conf/ref
ls conf/hevc/src/* conf/vp8/src/* | xargs -P 8 -I{} sh -c 'f={}; b=${f##*/}; n=${b%.*}; e="-f hevc"; [ "${b##*.}" = ivf ] && e=; [ -s conf/ref/$n.md5 ] || timeout 300 python3 -I lab/conf.py $f $n $e 2>&1 | tail -1'
ls conf/hevc/src | sed 's/\.[^.]*$//' > conf/hevc.txt; ls conf/vp8/src | sed 's/\.[^.]*$//' > conf/vp8.txt; wc -l conf/hevc.txt conf/vp8.txt | head -2
