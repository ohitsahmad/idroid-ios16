#!/bin/sh
# Pushes ikernel and the guest test programs to the device and runs one:
#   scripts/run.sh [--log trap,missing] /usr/local/bin/hello [args...]
# ANDROID_SERIAL selects the device (default: the emulator).
set -e
cd "$(dirname "$0")/.."
export ANDROID_SERIAL="${ANDROID_SERIAL:-emulator-5554}"
D=/data/local/tmp/idroid
adb push -q scripts/kill-guests.sh $D/kill-guests.sh >/dev/null
adb shell "sh $D/kill-guests.sh" || true
adb push -q build/android/ikernel $D/ikernel >/dev/null
for f in build/guest/*; do
  case "$f" in *.dSYM) continue;; esac
  adb push -q "$f" $D/root/usr/local/bin/ >/dev/null
done
scripts/prepare-data.sh >/dev/null
adb shell "$D/ikernel --root $D/root $*"
