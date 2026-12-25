#!/usr/bin/env bash
# usage: swap.sh FIRMWARE.bin|original  - runs the video driver with another firmware until the next restart, opens the decoder once
M=/data/local/tmp/mfc-test.fw; S=$(mktemp)
[ "$1" = original ] || adb push "$1" $M >/dev/null
cat > "$S" <<'DEVICE'
M=/data/local/tmp/mfc-test.fw; F=/vendor/firmware/s5p-mfc-v10.fw; V=/data/local/tmp/mfc-vendor
ns() { nsenter -t 1 -m -- "$@"; }
# take away our own mount only: with Magisk the file of the ROM is a mount too, on an empty file
while ns grep "$F" /proc/mounts | tail -1 | grep -q ext4; do ns umount $F || break; done
if ! ns test -s $F; then	# such a mount is lost: get the file from the read-only partition again
	mkdir -p $V; ns mount -t erofs -o ro "$(ns grep ' /vendor erofs ' /proc/mounts | head -1 | cut -d' ' -f1)" $V && ns mount -o bind $V/firmware/s5p-mfc-v10.fw $F
fi
[ "$1" = original ] || { chown 0:0 $M; chmod 644 $M; chcon u:object_r:vendor_firmware_file:s0 $M; ns mount -o bind $M $F; }
rmmod s5p_mfc && insmod /vendor_dlkm/lib/modules/s5p-mfc.ko debug=${2:-0}; sleep 1; dmesg -c >/dev/null
D=$(grep -l s5p-mfc-dec /sys/class/video4linux/*/name | sed s:/name:: | xargs basename); echo "decoder: $D, firmware $(ns sha256sum $F | cut -c1-12)"
timeout 5 sh -c "exec 3<>/dev/$D; echo opened; exec 3>&-"; dmesg | grep -iE "mfc|codec|iommu|sysmmu" | tail -20
DEVICE
adb push "$S" /data/local/tmp/mfc-swap.sh >/dev/null; rm "$S"; adb shell "su -c 'sh /data/local/tmp/mfc-swap.sh $([ "$1" = original ] && echo original || echo test) ${DEBUG:-0}'"
