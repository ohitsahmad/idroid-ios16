#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds and runs the host-side tests (tests/host) on the device, or on this machine with
# IDROID_TARGET=local (scripts/device.sh). Where there is no NDK (it has none for arm64
# Linux) a build/host/locktest brought from another machine's build is run.
#   scripts/test-host.sh [build]    build: only builds (for another machine to run)
set -e
cd "$(dirname "$0")/.."
export ANDROID_SERIAL="${ANDROID_SERIAL:-emulator-5554}"
NDK="${ANDROID_NDK:-$HOME/dev/env/android-sdk/ndk/29.0.14206865}"
CXX="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin 2>/dev/null | head -1)/clang++"
mkdir -p build/host
if [ -x "$CXX" ]; then
  "$CXX" --target=aarch64-linux-android33 -std=gnu++20 -O2 -static -fno-exceptions -fno-rtti \
    tests/host/locktest.cpp kernel/shm.cpp -o build/host/locktest
elif [ ! -f build/host/locktest ]; then
  echo "test-host.sh: no NDK ($NDK) and no build/host/locktest" >&2; exit 1
fi
[ "$1" = build ] && exit 0
if [ "${IDROID_TARGET:-shell}" = local ]; then
  . scripts/device.sh
  chmod 755 build/host/locktest
  exec build/host/locktest
fi
adb push -q build/host/locktest /data/local/tmp/idroid/locktest >/dev/null
adb shell /data/local/tmp/idroid/locktest
