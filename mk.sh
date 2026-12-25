#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")"; ./build.sh mfcfw fw/main.c fw/stream.c fw/pic.c fw/h264_parse.c fw/h264.c fw/hevc_parse.c fw/hevc.c fw/vp8.c fw/mpeg4.c
