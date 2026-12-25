#!/usr/bin/env bash
# usage: tool.sh [NAME...]   - builds the test programs lab/NAME.c (mfctool: decoder, mfcenc: encoder) for the device and copies them there
cd "$(dirname "$(realpath "$0")")/.."; mkdir -p out; for n in ${*:-mfctool mfcenc}; do ${NDK:?set NDK to the path of an Android NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang -O2 -Wall -Wextra -static -Wno-unused-result -o out/$n lab/$n.c -lm && adb push out/$n /data/local/tmp/mfc/ >/dev/null; done
