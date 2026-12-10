#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds the guest audio driver (guest/audio: a CoreAudio server plug-in, arm64e, iOS SDK)
# into build/guest-audio/iDroidAudio.driver, the bundle as it goes into the root's
# /Library/Audio/Plug-Ins/HAL (scripts/install-audio.sh puts it there).
set -e
cd "$(dirname "$0")/.."
O=build/guest-audio/iDroidAudio.driver
rm -rf "$O" && mkdir -p "$O"
# An iOS SDK older than 27's has no CoreAudio/AudioServerPlugIn.h (the interface is the same
# one macOS has had for years): take the macOS SDK's header, through a directory that gives it
# its framework-style path.
INC=
if ! echo '#include <CoreAudio/AudioServerPlugIn.h>' | xcrun -sdk iphoneos clang -arch arm64e -x c -fsyntax-only - 2>/dev/null; then
  H="$(xcrun -sdk macosx --show-sdk-path)/System/Library/Frameworks/CoreAudio.framework/Headers"
  mkdir -p build/guest-audio/inc && ln -sfn "$H" build/guest-audio/inc/CoreAudio
  INC="-idirafter build/guest-audio/inc"
fi
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=16.0 -O1 -g -Wall -Wno-unused-parameter -bundle $INC \
  -framework CoreFoundation -framework CoreAudio guest/audio/idroid_audio.c -o "$O/iDroidAudio"
rm -rf "$O/iDroidAudio.dSYM"
# dyld loads nothing unsigned; any signature does (ad hoc, in the binary).
codesign -f -s - "$O/iDroidAudio" 2>/dev/null
cp guest/audio/Info.plist "$O/Info.plist"
ls -l "$O"
