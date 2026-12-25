#!/usr/bin/env bash
# makes the test videos of the other formats: NAME.au for the codec, NAME.nv12 from FFmpeg. usage: streams2.sh (needs ffmpeg with x265 and vpx)
cd "$(dirname "$(realpath "$0")")"; mkdir -p streams
mk() { n=$1; sz=$2; fr=$3; ext=$4; shift 4; ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=$sz:rate=25 -frames:v $fr -pix_fmt yuv420p "$@" streams/$n.$ext || return
 ffmpeg -hide_banner -loglevel error -y -i streams/$n.$ext -pix_fmt nv12 -f rawvideo streams/$n.nv12; python3 -I lab/split2.py streams/$n.$ext streams/$n.au | sed "s/^/$n: /"; }
H="-c:v libx265 -x265-params log-level=error"
mk hintra    320x240 5  hevc $H:keyint=1:no-info=1:no-sao=1:no-deblock=1:ctu=16:min-cu-size=16:no-wpp=1 -preset ultrafast
mk hbase     320x240 20 hevc $H:keyint=10:bframes=0:no-info=1:no-wpp=1 -preset ultrafast
mk hmain     640x360 30 hevc $H:keyint=15:bframes=3:no-info=1:no-wpp=1 -preset medium
mk hfull     1280x720 30 hevc $H:keyint=30:bframes=4:ref=4:weightp=1:weightb=1:tskip=1:amp=1:rect=1:no-info=1:wpp=1 -preset slow
mk v8base    320x240 20 ivf -c:v libvpx -b:v 500k -g 10 -deadline good
mk v8parts   640x360 30 ivf -c:v libvpx -b:v 1M -g 30 -slices 4 -auto-alt-ref 1 -lag-in-frames 10 -deadline good
mk m4simple  352x288 20 m4v -c:v mpeg4 -q:v 5 -g 10 -bf 0 -f m4v
mk m4adv     640x360 30 m4v -c:v mpeg4 -q:v 4 -g 15 -bf 2 -flags +qpel+mv4 -mpeg_quant 1 -f m4v
mk h263base  352x288 20 h263 -c:v h263 -q:v 5 -g 10
