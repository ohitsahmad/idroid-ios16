#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The kernel job's build, on this machine: same NDK, same ABI, same platform, same build type.
# It is the gate before a push: a push to ios16 starts no boot, but a broken commit that reaches
# the workflow costs one.
#
# The NDK is found through ANDROID_NDK, then the usual SDK location, then the unpacked r29 this
# box keeps. If it is not there, say so and stop: the point is the real build, not a lookalike.
set -euo pipefail
cd "$(dirname "$0")/.."
NDK="${ANDROID_NDK:-}"
if [[ -z "$NDK" ]]; then
  for c in "$HOME/dev/env/android-sdk/ndk/29.0.14206865" "${ANDROID_HOME:-/nonexistent}/ndk/29.0.14206865" /tmp/ndk/android-ndk-r29; do
    if [[ -f "$c/build/cmake/android.toolchain.cmake" ]]; then NDK="$c"; break; fi
  done
fi
if [[ -z "$NDK" || ! -f "$NDK/build/cmake/android.toolchain.cmake" ]]; then
  echo "no NDK found: set ANDROID_NDK (29.0.14206865)" >&2
  exit 1
fi
rev=$(sed -n "s/^Pkg.Revision = //p" "$NDK/source.properties" 2>/dev/null || true)
out="${IDROID_BUILD_DIR:-build/android}"
start=$(date +%s)
cmake -S . -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-33 >/dev/null
cmake --build "$out" >/dev/null
end=$(date +%s)
echo "local build: NDK ${rev:-unknown} ($NDK), arm64-v8a, android-33, RelWithDebInfo"
echo "local build: $out/ikernel $(stat -c %s "$out/ikernel") bytes, $((end - start))s"
