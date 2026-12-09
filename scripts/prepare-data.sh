#!/bin/sh
# Creates the parts of the Data volume (/private/var) that the restore process makes on
# a device and the firmware image does not carry.
set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
V=$D/root/private/var
R=$D/root
# The xART gigalocker SEP makes at restore, named after the platform UUID (gethostuuid).
dsh "mkdir -p $R/private/xarts && touch $R/private/xarts/6B0E3C9A-1D27-4F2A-9C11-D27A00000001.gl"
dsh "mkdir -p $V && cd $V && mkdir -p tmp vm boot containers/Shared/SystemGroup containers/Data/System \
  containers/Bundle/Application mobile/Library/Preferences mobile/Library/Caches mobile/Media \
  root/Library/Preferences root/Library/Caches db/timezone run/lockdown logs/CrashReporter \
  installd/Library/Caches keybags && chmod 1777 tmp && chmod 700 keybags && \
  ln -sf /usr/share/zoneinfo/UTC db/timezone/localtime 2>/dev/null; ls $V | head -50"
# The disk. IOKit publishes the phone's storage (disk0, its APFS container disk0s1 and the
# volumes), and devfs has its nodes; what disk0s1 holds is the image disks/disk0s1 beside
# the root. Restore formats the container: here the firmware's own newfs_apfs does, once.
# (The files live in the host directory, not in the image: the image is what a raw read
# of the disk sees, which is what the boot-time fsck checks.)
dsh "[ -s $D/disks/disk0s1 ]" || dsh "mkdir -p $D/disks && truncate -s 128G $D/disks/disk0s1 && \
  cd $D && $IK --root root --panel-port 0 /sbin/newfs_apfs -C -v System /dev/disk0s1 2>&1 | grep newfs_apfs; \
  od -A n -t x1 -j 32 -N 4 $D/disks/disk0s1 | grep -q '4e 58 53 42' || { echo 'newfs_apfs did not format disk0s1'; rm -f $D/disks/disk0s1; exit 1; }"
# The persona manifest restore leaves for usermanagerd: version 1, no users yet (it
# treats that as a first boot after erase install). Kept only if absent.
P=$(mktemp)
python3 -c "import plistlib,sys; sys.stdout.buffer.write(plistlib.dumps({'UsePersonaManifestVersion':1,'UsePersonaGenerationID':1,'UserPersonaDictionary':{}},fmt=plistlib.FMT_BINARY))" > "$P"
dsh "[ -e $V/keybags/persona.kb ]" || dpush "$P" $V/keybags/persona.kb
rm -f "$P"
# The Setup Assistant has run: what a device looks like after its first-boot setup
# (SetupDone and friends in com.apple.purplebuddy), so SpringBoard goes to the Home Screen
# instead of launching Setup. ForceNoBuddy is the firmware's own switch for the mini
# buddies an update would queue. Written every time (the migrators rewrite this file).
B=$(mktemp)
python3 -c "import plistlib,sys,datetime; sys.stdout.buffer.write(plistlib.dumps({'SetupDone':True,'SetupFinishedAllSteps':True,'SetupState':'SetupUsingAssistant','SetupVersion':11,'ForceNoBuddy':True,'SetupLastExit':datetime.datetime(2026,12,1),'setupMigratorVersion':13,'HSA2UpgradeMiniBuddy3Ran':True,'PaymentMiniBuddy4Ran':True,'Language':'en-US','Locale':'en_US'},fmt=plistlib.FMT_BINARY))" > "$B"
dpush "$B" $V/mobile/Library/Preferences/com.apple.purplebuddy.plist
rm -f "$B"
# No lock screen: the phone is a window on an Android device, which has its own. With
# SpringBoard's SBDontLockEver the boot ends at the Home Screen, the screen stays on (no
# auto-lock) and the side button does not lock. Set as a managed preference of the user
# (what a configuration profile would leave), not in com.apple.springboard.plist, which
# SpringBoard rewrites. IDROID_LOCKSCREEN=1 leaves the phone as it comes, with one.
M="$V/Managed Preferences/mobile"
if [ -n "$IDROID_LOCKSCREEN" ]; then
  dsh "rm -f '$M/com.apple.springboard.plist'"
else
  L=$(mktemp)
  python3 -c "import plistlib,sys; sys.stdout.buffer.write(plistlib.dumps({'SBDontLockEver':True},fmt=plistlib.FMT_BINARY))" > "$L"
  dsh "mkdir -p '$M'"
  dpush "$L" "$M/com.apple.springboard.plist"
  rm -f "$L"
fi
# Daemons backed by hardware drivers or sockets that do not exist here (SEP FairPlay DRM,
# IOWatchdog, NVMe panic log, CoreDevice TCP pairing): leaving them enabled makes launchd
# hold their MachServices while respawning them every 10s, stalling clients such as
# appstored (45s SystemAppMigrator timeout) and generating crash loops during boot.
DL="$V/db/com.apple.xpc.launchd/disabled.plist"
dsh "mkdir -p '$V/db/com.apple.xpc.launchd'"
DP=$(mktemp)
dsh "cat '$DL' 2>/dev/null || true" > "$DP"
python3 - "$DP" <<'PY'
import plistlib, sys
p = sys.argv[1]
raw = open(p, "rb").read()
data = {}
if raw.strip():
    try:
        data = plistlib.loads(raw)
    except Exception:
        data = {}
for label in (
    "com.apple.fairplayd.H2",
    "com.apple.watchdogd",
    "com.apple.DumpPanic",
    "com.apple.dt.remotepairingdeviced",
):
    data[label] = True
with open(p, "wb") as f:
    plistlib.dump(data, f, fmt=plistlib.FMT_XML)
PY
dpush "$DP" "$DL"
dsh "chmod 644 '$DL' && touch '$V/db/com.apple.xpc.launchd/disabled.migrated'"
rm -f "$DP"
