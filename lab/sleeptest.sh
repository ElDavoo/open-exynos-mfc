#!/usr/bin/env bash
# usage: sleeptest.sh SCRIPT  - runs it on the tablet without a wake lock, waits until it says "finished"
T=/data/local/tmp/clips
adb push "$1" $T/sleep.sh >/dev/null 2>&1; adb shell "rm -f $T/sleep.txt; for f in ndkdec vp8alt.webm avc720.mp4; do stat -c '%n %s' $T/\$f; done; cd $T; ./ndkdec c2.v4l2.vp8.decoder vp8alt.webm; ./ndkdec c2.v4l2.avc.decoder avc720.mp4; sync; echo mfctest > /sys/power/wake_unlock; nohup sh $T/sleep.sh >/dev/null 2>&1 &"
sleep 30; for i in 1 2 3 4 5 6 7 8 9 10; do r=$(timeout 8 adb shell "cat $T/sleep.txt; uptime" 2>/dev/null); echo "$r" | grep -qE 'finished|up [0-2] min' && break; sleep 6; done; echo "$r"; timeout 5 adb shell 'echo mfctest > /sys/power/wake_lock'
