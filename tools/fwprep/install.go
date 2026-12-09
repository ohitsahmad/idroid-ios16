package main

import (
	"bytes"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"time"

	"github.com/blacktop/go-plist"
)

// The IPSW's members the app downloads (FirmwareDownload.java).
const (
	systemImage  = "141-10327-223.dmg.aea"
	cryptexImage = "141-09773-235.dmg.aea"
	deviceTree   = "DeviceTree.d27ap.im4p"
)

// install makes a root ikernel boots out of the downloaded members, in `root`, which must
// not exist yet or be what an interrupted install left (it is started over). It is what
// scripts/demo.sh and scripts/prepare-data.sh do from a computer.
func install(args []string) error {
	fl := flag.NewFlagSet("install", flag.ExitOnError)
	firmware := fl.String("firmware", "", "directory of the downloaded members")
	root := fl.String("root", "", "the root to make")
	ikernel := fl.String("ikernel", "", "ikernel, which runs the firmware's newfs_apfs for the disk")
	keep := fl.Bool("keep", false, "keep the images afterwards")
	fl.Parse(args)
	if *firmware == "" || *root == "" || *ikernel == "" {
		usage()
	}
	img := func(name string) string { return filepath.Join(*firmware, name) }
	if err := os.RemoveAll(*root); err != nil {
		return err
	}

	// The System volume, with what restore leaves of the Data volume under private/var.
	step("system")
	im, err := openImage(img(systemImage))
	if err != nil {
		return err
	}
	// The volume's root has a .file (a placeholder of the APFS driver's) no root has.
	err = extract(im, "", *root, func(rel string) bool { return rel == ".file" }, progressBytes)
	im.Close()
	if err != nil {
		return fmt.Errorf("system volume: %w", err)
	}

	// The OS cryptex, where the System volume's System/Cryptexes/OS points.
	step("cryptex")
	im, err = openImage(img(cryptexImage))
	if err != nil {
		return err
	}
	err = extract(im, "", filepath.Join(*root, "private/preboot/Cryptexes/OS"), nil, progressBytes)
	im.Close()
	if err != nil {
		return fmt.Errorf("OS cryptex: %w", err)
	}

	step("cache")
	if err := prepareCache(filepath.Join(*root, "private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"),
		func(done, total int) { fmt.Printf("progress %d %d\n", done, total) }); err != nil {
		return fmt.Errorf("shared cache: %w", err)
	}

	step("registry")
	reg := filepath.Join(*root, "System/Library/Caches/idroid/registry.bin")
	if err := os.MkdirAll(filepath.Dir(reg), 0o755); err != nil {
		return err
	}
	if err := makeRegistry(img(deviceTree), reg); err != nil {
		return fmt.Errorf("registry: %w", err)
	}

	step("data")
	if err := prepareData(*root, *ikernel); err != nil {
		return fmt.Errorf("data volume: %w", err)
	}

	// What scripts/demo.sh marks a root it installed with.
	for _, f := range []string{".system-volume", "private/var/.data-volume"} {
		if err := os.WriteFile(filepath.Join(*root, f), nil, 0o644); err != nil {
			return err
		}
	}
	if !*keep {
		for _, name := range []string{systemImage, cryptexImage} {
			os.Remove(img(name))
			os.Remove(img(name) + ".key")
		}
	}
	step("done")
	return nil
}

func step(name string) { fmt.Println("step", name) }


func progressBytes(files, bytes int64) { fmt.Printf("progress %d %d\n", bytes, files) }

// prepareData makes what restore makes on a device and the image does not carry:
// scripts/prepare-data.sh, which says why each is there.
func prepareData(root, ikernel string) error {
	v := filepath.Join(root, "private/var")
	if err := os.MkdirAll(filepath.Join(root, "private/xarts"), 0o755); err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(root, "private/xarts/6B0E3C9A-1D27-4F2A-9C11-D27A00000001.gl"), nil, 0o644); err != nil {
		return err
	}
	for _, d := range []string{"tmp", "vm", "boot", "containers/Shared/SystemGroup", "containers/Data/System",
		"containers/Bundle/Application", "mobile/Library/Preferences", "mobile/Library/Caches", "mobile/Media",
		"root/Library/Preferences", "root/Library/Caches", "db/timezone", "run/lockdown", "logs/CrashReporter",
		"installd/Library/Caches", "keybags"} {
		if err := os.MkdirAll(filepath.Join(v, d), 0o755); err != nil {
			return err
		}
	}
	if err := os.Chmod(filepath.Join(v, "tmp"), 0o777|os.ModeSticky); err != nil {
		return err
	}
	if err := os.Chmod(filepath.Join(v, "keybags"), 0o700); err != nil {
		return err
	}
	os.Remove(filepath.Join(v, "db/timezone/localtime"))
	if err := os.Symlink("/usr/share/zoneinfo/UTC", filepath.Join(v, "db/timezone/localtime")); err != nil {
		return err
	}

	// The disk: the image beside the root, formatted by the firmware's own newfs_apfs.
	disks := filepath.Join(filepath.Dir(root), "disks")
	image := filepath.Join(disks, "disk0s1")
	if err := os.MkdirAll(disks, 0o755); err != nil {
		return err
	}
	os.Remove(image)
	f, err := os.Create(image)
	if err != nil {
		return err
	}
	err = f.Truncate(128 << 30)
	f.Close()
	if err != nil {
		return err
	}
	scratch := filepath.Join(filepath.Dir(root), "fwprep-scratch")
	os.RemoveAll(scratch)
	if err := os.MkdirAll(scratch, 0o755); err != nil {
		return err
	}
	cmd := exec.Command(ikernel, "--root", root, "--scratch", scratch, "--panel-port", "0",
		"/sbin/newfs_apfs", "-C", "-v", "System", "/dev/disk0s1")
	cmd.Dir = filepath.Dir(root)
	out, err := cmd.CombinedOutput()
	os.RemoveAll(scratch)
	magic := make([]byte, 4)
	if g, e := os.Open(image); e == nil {
		g.ReadAt(magic, 32)
		g.Close()
	}
	if string(magic) != "NXSB" {
		os.Remove(image)
		return fmt.Errorf("newfs_apfs did not format disk0s1 (%v): %s", err, lastLines(out, 10))
	}

	if err := writePlist(filepath.Join(v, "keybags/persona.kb"), map[string]any{
		"UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": map[string]any{}}); err != nil {
		return err
	}
	if err := writePlist(filepath.Join(v, "mobile/Library/Preferences/com.apple.purplebuddy.plist"), map[string]any{
		"SetupDone": true, "SetupFinishedAllSteps": true, "SetupState": "SetupUsingAssistant", "SetupVersion": 11,
		"ForceNoBuddy": true, "SetupLastExit": time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC), "setupMigratorVersion": 13,
		"HSA2UpgradeMiniBuddy3Ran": true, "PaymentMiniBuddy4Ran": true, "Language": "en-US", "Locale": "en_US"}); err != nil {
		return err
	}
	// Daemons of hardware that is not here, which launchd would respawn every 10 s.
	launchd := filepath.Join(v, "db/com.apple.xpc.launchd")
	if err := os.MkdirAll(launchd, 0o755); err != nil {
		return err
	}
	disabled := map[string]any{}
	for _, label := range []string{"com.apple.fairplayd.H2", "com.apple.watchdogd", "com.apple.DumpPanic",
		"com.apple.dt.remotepairingdeviced"} {
		disabled[label] = true
	}
	b, err := plist.MarshalIndent(disabled, plist.XMLFormat, "\t")
	if err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(launchd, "disabled.plist"), b, 0o644); err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(launchd, "disabled.migrated"), nil, 0o644); err != nil {
		return err
	}
	managed := filepath.Join(v, "Managed Preferences/mobile")
	if err := os.MkdirAll(managed, 0o755); err != nil {
		return err
	}
	return writePlist(filepath.Join(managed, "com.apple.springboard.plist"), map[string]any{"SBDontLockEver": true})
}

func writePlist(path string, v any) error {
	b, err := plist.Marshal(v, plist.BinaryFormat)
	if err != nil {
		return err
	}
	return os.WriteFile(path, b, 0o644)
}

func lastLines(b []byte, n int) string {
	lines := bytes.Split(bytes.TrimSpace(b), []byte("\n"))
	if len(lines) > n {
		lines = lines[len(lines)-n:]
	}
	return string(bytes.Join(lines, []byte("\n")))
}
