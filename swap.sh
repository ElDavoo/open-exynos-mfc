#!/usr/bin/env bash
# usage: swap.sh FIRMWARE.bin|original  - runs the video driver with another firmware until the next restart, opens the decoder once
M=/data/local/tmp/mfc-test.fw
[ "$1" = original ] || adb push "$1" $M >/dev/null
adb shell "su -c 'F=/vendor/firmware/s5p-mfc-v10.fw; ns() { nsenter -t 1 -m -- \"\$@\"; }; ns umount \$F 2>/dev/null
[ \"$1\" = original ] || { chown 0:0 $M; chmod 644 $M; chcon u:object_r:vendor_firmware_file:s0 $M; ns mount -o bind $M \$F; }
rmmod s5p_mfc && insmod /vendor_dlkm/lib/modules/s5p-mfc.ko debug=${DEBUG:-0}; sleep 1; dmesg -c >/dev/null
D=\$(grep -l s5p-mfc-dec /sys/class/video4linux/*/name | sed s:/name:: | xargs basename); echo \"decoder: \$D, firmware \$(ns sha256sum \$F | cut -c1-12)\"
timeout 5 sh -c \"exec 3<>/dev/\$D; echo opened; exec 3>&-\"; dmesg | grep -iE \"mfc|codec|iommu|sysmmu\" | tail -20'"
