#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")"; ./build.sh h264fw fw/main.c fw/stream.c fw/pic.c fw/h264_parse.c fw/h264.c
