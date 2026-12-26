#!/system/bin/sh
# On the tablet: sleepdrv.sh MODULE.ko [mode] [rounds]  - goes to sleep while the codec works. mode: mem (sleeps 4 s) or devices (the kernel only tests the drivers and wakes them again, like an aborted sleep)
cd /data/local/tmp/mfc/drv; M=${2:-mem}; R=${3:-1}; exec > ../sleep-$(basename $1 .ko)-$M.txt 2>&1; sync
rmmod s5p_mfc; insmod $1 || exit 1; sleep 1; dmesg -c > /dev/null
C=/data/local/tmp/clips; ok=0; bad=0
nap() { sleep $1; if [ $M = mem ]; then echo 0 > /sys/class/rtc/rtc0/wakealarm; echo +4 > /sys/class/rtc/rtc0/wakealarm; else echo $M > /sys/power/pm_test; fi; echo mem > /sys/power/state; echo "  slept: $?"; echo none > /sys/power/pm_test 2>/dev/null; }
for n in $(seq $R); do for c in vp8:vp8alt.webm:150 avc:avc720.mp4:240; do
	f=$(echo $c | cut -d: -f2); cp $C/$f z.$f; l=0; [ $f = avc720.mp4 ] && l=5
	timeout 60 $C/ndkdec2 -l $l c2.v4l2.${c%%:*}.decoder z.$f > d.txt 2>&1 & p=$!; nap 1.$n; wait $p; cat d.txt; grep -q "^z.$f: ${c##*:} pictures.*second)$" d.txt && ok=$((ok+1)) || bad=$((bad+1)); sync
done; for c in avc hevc vp8 mpeg4; do
	timeout 60 ../ndkenc c2.v4l2.$c.encoder 352x288 ../drv.nv12 z.es frames=200 pace=1 > d.txt 2>&1 & p=$!; nap 1.$n; wait $p; cat d.txt; k=$(grep -c . z.es.log); [ $k -ge 200 ] && ok=$((ok+1)) || bad=$((bad+1)); echo "  $k buffers"; sync
done; done
dmesg | grep -iE "mfc.*(err|time|fail)|WARN|sysmmu" | cut -c1-110 | sort | uniq -c | sort -rn | head -8; echo "finished: $ok good, $bad bad"; sync
