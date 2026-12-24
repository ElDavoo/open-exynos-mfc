#!/usr/bin/env bash
# makes the test videos: NAME.au for the codec, NAME.md5 per picture from FFmpeg
cd "$(dirname "$(realpath "$0")")"; mkdir -p streams
mk() { n=$1; sz=$2; fr=$3; shift 3; ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=$sz:rate=25 -frames:v $fr -pix_fmt yuv420p -c:v libx264 "$@" -bsf:v h264_mp4toannexb -f h264 streams/$n.h264
 ffmpeg -hide_banner -loglevel error -y -i streams/$n.h264 -pix_fmt nv12 -f rawvideo streams/$n.nv12; python3 -I lab/split.py streams/$n.h264 streams/$n.au | sed "s/^/$n: /"; }
mk intra     320x240 10 -profile:v baseline -preset ultrafast -x264-params slices=1:keyint=1
mk base      320x240 30 -profile:v baseline -preset ultrafast -x264-params slices=1:keyint=10
mk base-ref  352x288 30 -profile:v baseline -preset slow -x264-params slices=1:keyint=30:ref=4
mk slices    352x288 20 -profile:v baseline -preset medium -x264-params slices=4:keyint=10
mk main      640x360 40 -profile:v main -preset medium -x264-params slices=1:keyint=20:bframes=2:weightp=2
mk high      1280x720 40 -profile:v high -preset medium -x264-params slices=1:keyint=30:bframes=3:b-pyramid=normal:8x8dct=1:ref=4
mk high1080  1920x1080 20 -profile:v high -preset medium -x264-params slices=1:keyint=20:bframes=3:8x8dct=1
mk inter     720x576 20 -profile:v high -preset medium -x264-params slices=1:keyint=20:bframes=2:tff=1
