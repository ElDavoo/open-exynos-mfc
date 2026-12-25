#!/usr/bin/env bash
# usage: enc.sh NAME...   - runs our encoders on the PC with the settings of the recordings out/te/NAME.bin, and lists the registers that differ at each start of the core
cd "$(dirname "$(realpath "$0")")/.."; gcc -DSIM -g -O1 -fsanitize=address,undefined -Wall -Wno-unused-function -Wno-parentheses -o out/simenc sim/enc.c fw/enc*.c fw/pic.c || exit 1
for n; do ./out/simenc out/te/$n.sim out/te/$n.bin ${PICS:-} && python3 -I trace/ecmp.py out/te/$n.bin out/te/$n.sim; done
