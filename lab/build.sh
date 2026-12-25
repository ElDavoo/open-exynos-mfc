#!/usr/bin/env bash
# usage: KDIR=/path/to/kernel/build lab/build.sh   - builds mfclab.ko against the build directory of the device's kernel
make -C "${KDIR:?set KDIR to the build directory of the kernel}" M="$(dirname "$(realpath "$0")")" ARCH=arm64 LLVM=1 modules
