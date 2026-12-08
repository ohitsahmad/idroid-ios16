# Sourced by the scripts that set a device up. Where iOS lives on the device:
#   IDROID_TARGET=shell (default)  /data/local/tmp/idroid, run by adb's shell user
#   IDROID_TARGET=app              the app's data directory, run by the app (dev.idroid.panel)
# Defines D (the directory holding root/, disks/, logs), IK (ikernel there), and
#   dsh 'commands'      run shell commands on the device as the owner of D
#   dpush LOCAL REMOTE  copy a local file to a path the owner of D can write
export ANDROID_SERIAL="${ANDROID_SERIAL:-emulator-5554}"
PKG=dev.idroid.panel
STAGE=/data/local/tmp/idroid
if [ "${IDROID_TARGET:-shell}" = app ]; then
  D=/data/user/0/$PKG/files
  # The app is debuggable: run-as gives its identity (files in its data directory can
  # only be made by it). ikernel is the native library the package manager unpacked.
  AS="run-as $PKG"
  IK="$(adb shell pm path $PKG | tr -d '\r' | sed -n 's|^package:\(.*\)/base.apk$|\1|p')/lib/arm64/libikernel.so"
  dpush() {
    adb push -q "$1" "/data/local/tmp/idroid-push.$$" >/dev/null
    dsh "cp /data/local/tmp/idroid-push.$$ '$2'"
    adb shell rm -f "/data/local/tmp/idroid-push.$$"
  }
else
  D=$STAGE
  AS=
  IK=$D/ikernel
  dpush() { adb push -q "$1" "$2" >/dev/null; }
fi
dsh() { printf '%s\n' "$1" | adb shell $AS sh; }
# Ends every guest process on the device (both targets: only the owner sees its own).
# Repeats until a pass finds none: processes forked while a pass runs are missed by it.
dkill() {
  adb shell am force-stop $PKG
  for as in "" "run-as $PKG"; do
    printf '%s\n' 'i=0; n=1; while [ $n -gt 0 ] && [ $i -lt 20 ]; do n=0; i=$((i+1)); for p in /proc/[0-9]*; do for t in $p/task/*; do case "$(readlink $t/exe 2>/dev/null)" in */ikernel*|*/libikernel.so) kill -9 ${p#/proc/} 2>/dev/null; n=$((n+1)); break;; esac; done; done; done' | adb shell $as sh 2>/dev/null || true
  done
}
