#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")/.."; mkdir -p conf/au conf/ref; ls conf/src | xargs -P 8 -I{} sh -c 'n={}; n=${n%.*}; [ -s conf/ref/$n.md5 ] || timeout 60 python3 -I lab/conf.py conf/src/{} $n -f h264 2>&1 | tail -1'
