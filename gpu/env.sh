# Sourced by the GPU scripts (bash): where things are, and the NDK's compilers for Android
# arm64 as cargo and the C builds want them.
#   IDROID_GPU_SRC  the directory holding the reims-vgpu and metal2vulkan working copies,
#                   side by side (default work/src; scripts/gpu-sources.sh makes them)
#   ANDROID_NDK     NDK 29
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
GPU_SRC=${IDROID_GPU_SRC:-$REPO/work/src}
RVG=$GPU_SRC/reims-vgpu
M2V=$GPU_SRC/metal2vulkan
GPU_OUT=$REPO/build/gpu
# On the device: the host, its library and its files; guests' scratch for the tests.
GPU_DEV=/data/local/tmp/idroid-gpu
NDK=${ANDROID_NDK:-$HOME/dev/env/android-sdk/ndk/29.0.14206865}
NDK_BIN=$(echo "$NDK"/toolchains/llvm/prebuilt/*/bin)
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$NDK_BIN/aarch64-linux-android33-clang
export CC_aarch64_linux_android=$NDK_BIN/aarch64-linux-android33-clang
export CXX_aarch64_linux_android=$NDK_BIN/aarch64-linux-android33-clang++
export AR_aarch64_linux_android=$NDK_BIN/llvm-ar
