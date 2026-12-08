#!/bin/sh
# Builds the guest test programs (arm64e, iOS SDK) into build/guest.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/guest
for src in tests/guest/*.c tests/guest/*.m; do
  [ -f "$src" ] || continue
  name=$(basename "${src%.*}")
  xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -g \
    -fobjc-arc -framework Foundation -framework IOKit -lsqlite3 "$src" -o "build/guest/$name"
done
ls build/guest
