#!/bin/bash
# boot-wait.sh [boot-gpu.sh options]: boots with the GPU and the frame log, brings the app to
# the front, waits until the Home Screen has drawn, wakes the panel and unlocks.
# The system is busy for some minutes after that (cpu.sh shows when it is quiet): rates
# measured before are low.
: "${ANDROID_SERIAL:?the device}"
HERE=$(cd "$(dirname "$0")" && pwd)
S=$HERE/../../scripts
timeout 170 bash "$S/boot-gpu.sh" --log frames "$@" 2>&1 | tail -1
adb shell 'am start -n dev.idroid.panel/.MainActivity >/dev/null 2>&1; i=0; while [ $i -lt 45 ]; do sleep 2; i=$((i+1)); n=$(grep -a -c "frames:" /data/local/tmp/idroid/boot.log); [ "$n" -ge 8 ] && break; done; sleep 16; echo waited $i'
bash "$S/panel.sh" wake sleep 1 swipe 0.5 0.995 0.5 0.35 0.2 sleep 2.5 key home sleep 1.5 > /dev/null 2>&1
