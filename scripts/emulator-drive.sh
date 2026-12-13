#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Drives the app on a running Android emulator (.github/workflows/emulator-ios16.yml): installs
# the APK, lifts Android's limit on an app's child processes as scripts/demo.sh does, opens the
# first-run guide, steps through it, and, where FIRMWARE=1, lets it download and prepare iOS 16
# and start it. Screenshots, the UI hierarchy, logcat and the app's own log are left in $OUT.
#
# It never fails the run: what the screen shows is the result, and that is what gets uploaded.
set -u

OUT="${OUT:-emulator-out}"
APK="${APK:?the APK to install}"
MINUTES="${MINUTES:-10}"
FIRMWARE="${FIRMWARE:-0}"
PKG=dev.idroid.panel

mkdir -p "$OUT/shots"
say() { echo "emulator-drive: $*"; }

shot() {  # shot NAME
    adb exec-out screencap -p > "$OUT/shots/$1.png" 2>/dev/null || true
    say "screenshot $1"
}

dump() {  # dump: the screen's hierarchy, in $OUT/ui.xml
    adb shell uiautomator dump /sdcard/ui.xml >/dev/null 2>&1 || return 1
    adb exec-out cat /sdcard/ui.xml > "$OUT/ui.xml" 2>/dev/null || return 1
    [ -s "$OUT/ui.xml" ]
}

tap_text() {  # tap_text "Next": the middle of the first thing on the screen that says it
    want="$1"
    dump || { say "no hierarchy to look in for \"$want\""; return 1; }
    node=$(grep -o "text=\"$want\"[^>]*bounds=\"\[[0-9]*,[0-9]*\]\[[0-9]*,[0-9]*\]\"" "$OUT/ui.xml" | head -1)
    if [ -z "$node" ]; then say "nothing says \"$want\""; return 1; fi
    box=$(echo "$node" | sed -n 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p')
    set -- $box
    x=$(( ($1 + $3) / 2 ))
    y=$(( ($2 + $4) / 2 ))
    say "tap \"$want\" at $x,$y"
    adb shell input tap "$x" "$y"
}

has_text() {
    dump || return 1
    grep -q "text=\"$1\"" "$OUT/ui.xml"
}

# ---- the emulator ----

adb wait-for-device
n=0
while [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" != "1" ]; do
    n=$((n + 1))
    if [ "$n" -gt 240 ]; then say "the emulator never finished booting"; exit 0; fi
    sleep 5
done
say "booted: $(adb shell getprop ro.product.cpu.abi | tr -d '\r'), Android $(adb shell getprop ro.build.version.release | tr -d '\r') (API $(adb shell getprop ro.build.version.sdk | tr -d '\r'))"
adb shell input keyevent 82 >/dev/null 2>&1 || true
adb shell svc power stayon true >/dev/null 2>&1 || true

# The guide's child-process step: the limit lifted as scripts/demo.sh lifts it, so the step passes.
adb shell device_config set_sync_disabled_for_tests persistent >/dev/null 2>&1 || true
adb shell device_config put activity_manager max_phantom_processes 2147483647 >/dev/null 2>&1 || true
adb shell settings put global settings_enable_monitor_phantom_procs false >/dev/null 2>&1 || true

adb logcat -c >/dev/null 2>&1 || true
adb logcat -v time > "$OUT/logcat.txt" 2>/dev/null &
LOGCAT=$!

if ! adb install -r -g "$APK"; then
    say "the APK did not install"
    adb logcat -d > "$OUT/logcat.txt" 2>/dev/null || true
    exit 0
fi
adb shell pm grant "$PKG" android.permission.POST_NOTIFICATIONS >/dev/null 2>&1 || true

adb shell am start -W -n "$PKG/.MainActivity" > "$OUT/start.txt" 2>&1 || true
sleep 8
shot 01-welcome
say "the guide: $(has_text 'Welcome to iDroid' && echo shown || echo 'not the welcome page')"

# Through the guide: Start, then Next until the firmware step (or the device says no).
CAN=1
tap_text "Start" && sleep 5 && shot 02-device
if has_text "This device cannot run iOS."; then
    CAN=0
    say "this emulator cannot run iOS (not arm64): the guide says so and stops here"
else
    tap_text "Next" && sleep 4 && shot 03-graphics
    sleep 6   # the GPU probe
    tap_text "Next" && sleep 4 && shot 04-background
    tap_text "Next" && sleep 4 && shot 05-firmware
fi

# iOS 16 itself, where asked for: the firmware, then the first start.
if [ "$CAN" = "0" ]; then
    say "no firmware on this architecture: there is nothing here that could run it"
elif [ "$FIRMWARE" = "1" ] || [ "$FIRMWARE" = "true" ]; then
    if tap_text "Download"; then
        say "downloading the firmware: up to $MINUTES minutes of screenshots"
        left=$((MINUTES * 60))
        while [ "$left" -gt 0 ]; do
            sleep 30
            left=$((left - 30))
            shot "06-firmware-$(( (MINUTES * 60 - left) / 30 ))"
            if has_text "Start iOS"; then
                say "the firmware is prepared: starting iOS 16"
                tap_text "Start iOS"
                break
            fi
        done
    fi
    # iOS drawing or not drawing is what this is for: look at it for a while.
    left=$((MINUTES * 60))
    while [ "$left" -gt 0 ]; do
        sleep 30
        left=$((left - 30))
        shot "07-panel-$(( (MINUTES * 60 - left) / 30 ))"
    done
fi

# ---- what is left of it ----

adb exec-out run-as "$PKG" cat files/ikernel.log > "$OUT/ikernel.log" 2>/dev/null || true
adb shell dumpsys activity processes > "$OUT/processes.txt" 2>/dev/null || true
adb shell ps -A > "$OUT/ps.txt" 2>/dev/null || true
kill "$LOGCAT" 2>/dev/null || true
sleep 1
adb logcat -d > "$OUT/logcat-tail.txt" 2>/dev/null || true
say "done: $(ls "$OUT/shots" | wc -l) screenshots in $OUT/shots"
exit 0
