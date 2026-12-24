#!/usr/bin/env bash
# builds mfclab.ko against the kernel build directory of the ROM's configuration
D=$(dirname "$(realpath "$0")"); R=$(realpath $D/../../..); cd $R
nix-shell tools/kshell.nix --run "make -C src/linux-wwan O=$R/kout/wwan M=$D ARCH=arm64 LLVM=1 HOSTCC=gcc LOCALVERSION=+ KBUILD_MODPOST_WARN=1 modules" 2>&1 | grep -v 'WARNING: modpost.*undefined' | tail -8; ls -l $D/*.ko
