#!/bin/bash
# Runs a guest test program (tests/guest, build/guest) on the device with the GPU's host
# beside it, next to whatever system is booted there: its own copies of ikernel, the host and
# the library, its own socket and scratch directory (/data/local/tmp/idroid-gpu/test), the
# root read as it is.
#   scripts/test-gpu.sh [ikernel options] /usr/local/bin/PROGRAM [args]
#       e.g. scripts/test-gpu.sh /usr/local/bin/metaltri    (draws a triangle, reads it back)
#   scripts/test-gpu.sh --record [ikernel options] /usr/local/bin/PROGRAM [args]
#       no host: the Metal bundle is answered from the record of a device (gpu/record), which
#       is enough to make a device object and nothing more (metaldev); runs on the emulator too
# Logs: build/gpu/guest.log (ikernel and the program), build/gpu/host.log (gpu-host).
# The device scripts in gpu/tests use what this pushed.
set -eu
. "$(dirname "$0")/../gpu/env.sh"
: "${ANDROID_SERIAL:?the device to run on}"
M=$GPU_DEV/test
ROOT=/data/local/tmp/idroid/root
B=$ROOT/System/Library/Extensions/reims-graphics.bundle
SOCKET=${GPU_SOCKET:-@idroid-gpu-test}
RECORD=
if [ "${1:-}" = --record ]; then RECORD=1; shift; fi
adb shell "mkdir -p $M/bin $M/lib $M/tmp $B/_CodeSignature $ROOT/usr/local/bin"
adb push -q "$REPO/build/android/ikernel" $M/ikernel
adb push -q "$REPO/gpu/record/adreno840.igdv" $M/adreno840.igdv
for f in reims-graphics Info.plist wire-version-3 _CodeSignature/CodeResources; do
    adb push -q "$GPU_OUT/bundle/reims-graphics.bundle/$f" "$B/$f"
done
for t in metaldev metaltri metalsurf; do adb push -q "$REPO/build/guest/$t" $ROOT/usr/local/bin/$t; done
if [ -n "$RECORD" ]; then
    adb shell "cd $M && ./ikernel --root $ROOT --scratch $M --panel-port 0 --gpu-record $M/adreno840.igdv $* > guest.log 2>&1; echo \"exit \$?\""
    adb pull $M/guest.log "$GPU_OUT/guest.log" > /dev/null 2>&1
    exit 0
fi
adb push -q "$GPU_OUT/host/bin/gpu-host" "$GPU_OUT/host/bin/reims-vgpu-compile" $M/bin/
adb push -q "$GPU_OUT/host/lib/libreims_vgpu.so" $M/lib/
# The host, until the test ends.
adb shell "cd $M && rm -f test-host.log; \
  HOME=$M TMPDIR=$M/tmp nohup bin/gpu-host ${HOST_FLAGS--v} $SOCKET > test-host.log 2>&1 < /dev/null & \
  echo \$! > test-host.pid; \
  i=0; until grep -q 'listening on' test-host.log 2>/dev/null || [ \$i -ge 100 ]; do sleep 0.1; i=\$((i+1)); done; \
  grep -q 'listening on' test-host.log || { echo 'the host did not start'; cat test-host.log; exit 1; }; \
  ./ikernel --root $ROOT --scratch $M --panel-port 0 --gpu $SOCKET $* > guest.log 2>&1; echo \"exit \$?\"; \
  sleep 1; kill \$(cat test-host.pid); rm -f test-host.pid"
adb pull $M/guest.log "$GPU_OUT/guest.log" > /dev/null 2>&1
adb pull $M/test-host.log "$GPU_OUT/host.log" > /dev/null 2>&1
