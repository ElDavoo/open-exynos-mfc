#!/usr/bin/env bash
cd "$(dirname "$(realpath "$0")")/.."; ${NDK:?set NDK to an Android NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang -O2 -Wall -Wextra -static -Wno-unused-result -o out/mfctool lab/mfctool.c -lm && adb push out/mfctool /data/local/tmp/mfc/ >/dev/null
