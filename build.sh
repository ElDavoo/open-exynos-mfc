#!/usr/bin/env bash
# usage: build.sh NAME [source...]   - builds out/NAME.bin for the codec's ARM core; NDK=path of an Android NDK, else clang and lld from PATH
set -e; cd "$(dirname "$(realpath "$0")")"; N=$1; shift; S=${@:-fw/$N.c}; P=${NDK:+$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/}; mkdir -p out
${P}clang --target=armv5te-none-eabi -marm -mfloat-abi=soft -Os -ffreestanding -fno-builtin -fno-pic -nostdlib -Wall -Wextra $DEFS -fuse-ld=lld -Wl,-T,fw/link.ld -Wl,--build-id=none -o out/$N.elf fw/start.S $S
${P}llvm-objcopy -O binary out/$N.elf out/$N.bin; ls -l out/$N.bin
