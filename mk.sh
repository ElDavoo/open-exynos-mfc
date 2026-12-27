#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")"; ./build.sh mfcfw fw/main.c fw/stream.c fw/pic.c fw/conceal.c fw/h264_parse.c fw/h264.c fw/hevc_parse.c fw/hevc.c fw/vp8.c fw/mpeg4.c fw/mpeg2.c fw/enc.c fw/enc_rate.c fw/enc_h264.c fw/enc_mpeg4.c fw/enc_hevc.c fw/enc_vp8.c
