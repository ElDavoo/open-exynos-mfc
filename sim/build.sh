#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")/.."; gcc -DSIM -g -O1 -fsanitize=address,undefined -Wall -Wno-unused-function -Wno-parentheses -Isim -o out/sim sim/sim.c fw/stream.c fw/pic.c fw/conceal.c fw/h264_parse.c fw/h264.c fw/hevc_parse.c fw/hevc.c fw/vp8.c fw/mpeg4.c fw/mpeg2.c
