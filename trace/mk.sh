#!/usr/bin/env bash
# usage: [DEFS=-DVERSION=0xa000000] mk.sh ORIGINAL.fw   - builds the recorder out/trace.bin and the firmware that is recorded, out/traced.fw
set -e; cd "$(dirname "$(realpath "$0")")/.."; P=${NDK:+$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/}; mkdir -p out
${P}clang --target=armv5te-none-eabi -marm -mfloat-abi=soft -O2 -ffreestanding -fno-builtin -fno-pic -nostdlib -Wall -Wextra $DEFS -fuse-ld=lld -Wl,-T,trace/link.ld -Wl,--build-id=none -o out/trace.elf trace/entry.S trace/trace.c
${P}llvm-objcopy -O binary out/trace.elf out/trace.bin; python3 -I trace/build.py "${1:-s5p-mfc-v10.fw}" out/traced.fw; ls -l out/trace.bin out/traced.fw
