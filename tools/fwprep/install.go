// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"debug/macho"
	"encoding/binary"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/blacktop/go-plist"
)

// A member of the IPSW: its name in the archive, its size unpacked, and whether the archive
// stores it (so it can be read where it lies) or deflates it (so it has to be inflated
// first). FirmwareDownload.java carries the same three, with the sizes in the archive.
type member struct {
	name   string
	size   uint64
	stored bool
}

// The firmware iDroid runs: one build, one phone. iOS 16.6.1 is the version this fork
// targets; 27.2.1 is the one it came from, kept so a root of either can still be made.
// Which one is in hand is decided by -version, or by which version's system image the
// firmware directory holds.
type firmware struct {
	version, build, url string
	ipswSize            int64
	system, cryptex     member
	tree                member // in the IPSW under Firmware/all_flash/, downloaded by base name
}

var firmwares = []firmware{
	{
		version: "16.6.1", build: "20G81",
		url:      "https://updates.cdn-apple.com/2023SummerFCS/fullrestores/042-44329/17C4DE84-C4BB-492B-AE32-AA9D84354BB7/iPhone14,7_16.6.1_20G81_Restore.ipsw",
		ipswSize: 6767482449,
		// The OS member is UDIF here (LZFSE runs inside it), not an AEA as on 27, and it is
		// stored: image.go opens whichever the magic says. The cryptex and the device tree
		// are deflated, which the app inflates as it downloads them.
		system:  member{"096-57494-082.dmg", 5228526978, true},
		cryptex: member{"096-57564-083.dmg", 2902458368, false},
		tree:    member{"DeviceTree.d27ap.im4p", 49769, false},
	},
	{
		version: "27.2.1", build: "24B156",
		url:      "https://updates.cdn-apple.com/2026FallFCS/c88fcdd7-5c0b-4f57-81f3-42fc081327fc/iPhone14,7_27.2.1_24B156_Restore.ipsw",
		ipswSize: 11435790353,
		system:  member{"141-10327-223.dmg.aea", 8388608000, true},
		cryptex: member{"141-09773-235.dmg.aea", 2415919104, true},
		tree:    member{"DeviceTree.d27ap.im4p", 51568, false},
	},
}

const deviceTreeDir = "Firmware/all_flash/" // in the IPSW; the download keeps the base name

// pickFirmware is the firmware named on the command line, or else the one whose system
// image is in dir, or else the version this fork targets.
func pickFirmware(version, dir string) firmware {
	if version != "" {
		for _, fw := range firmwares {
			if fw.version == version || fw.build == version {
				return fw
			}
		}
		return firmwares[0]
	}
	for _, fw := range firmwares {
		if _, err := os.Stat(filepath.Join(dir, fw.system.name)); err == nil {
			return fw
		}
	}
	return firmwares[0]
}

// install makes a root ikernel boots out of the downloaded members, in `root`, which must
// not exist yet or be what an interrupted install left (it is started over).
func install(args []string) error {
	fl := flag.NewFlagSet("install", flag.ExitOnError)
	firmware := fl.String("firmware", "", "directory of the downloaded members")
	root := fl.String("root", "", "the root to make")
	ikernel := fl.String("ikernel", "", "ikernel, which runs the firmware's newfs_apfs for the disk")
	local := fl.Bool("local-ipsw", false, "read a seekable IPSW on stdin or a passed descriptor")
	socket := fl.String("local-ipsw-socket", "", "private Unix socket for IPSW descriptor")
	keep := fl.Bool("keep", false, "keep the images afterwards")
	version := fl.String("version", "", "the firmware: 16.6.1 (what this fork targets) or 27.2.1; default is whichever the directory holds")
	fl.Parse(args)
	if *firmware == "" || *root == "" || *ikernel == "" {
		usage()
	}
	fw := pickFirmware(*version, *firmware)
	img := func(name string) string { return filepath.Join(*firmware, name) }
	open := func(name string) (*image, error) { return openImage(img(name)) }
	if *local {
		if err := os.MkdirAll(*firmware, 0700); err != nil {
			return err
		}
		source := os.Stdin
		if *socket != "" {
			var err error
			source, err = receiveFirmwareFD(*socket)
			if err != nil {
				return err
			}
			defer source.Close()
		}
		archive, err := openLocalIPSW(source, fw)
		if err != nil {
			return err
		}
		archive.tempDir = *firmware
		defer archive.cleanup()
		tree, err := archive.tree()
		if err != nil {
			return err
		}
		// Keep the tiny device tree separate; the large images are never copied (a stored one
		// is read where it lies, a deflated one through a temporary file).
		if err := os.WriteFile(img(fw.tree.name)+".local", tree, 0600); err != nil {
			return err
		}
		defer os.Remove(img(fw.tree.name) + ".local")
		open = func(name string) (*image, error) {
			r, size, err := archive.section(name)
			if err != nil {
				return nil, err
			}
			return openImageSource(img(name), r, size)
		}
	}
	if err := os.RemoveAll(*root); err != nil {
		return err
	}

	// The System volume, with what restore leaves of the Data volume under private/var.
	step("system")
	im, err := open(fw.system.name)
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
	im, err = open(fw.cryptex.name)
	if err != nil {
		return err
	}
	err = extract(im, "", filepath.Join(*root, "private/preboot/Cryptexes/OS"), nil, progressBytes)
	im.Close()
	if err != nil {
		return fmt.Errorf("OS cryptex: %w", err)
	}

	step("cache")
	if err := prepareCache(filepath.Join(*root, "private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"), HostOptions(),
		func(done, total int) { fmt.Printf("progress %d %d\n", done, total) }); err != nil {
		return fmt.Errorf("shared cache: %w", err)
	}

	step("arch")
	reportSelectors(*root, "usr/libexec/backboardd", []uint32{79, 74, 27})
	reportImports(*root, "usr/libexec/backboardd", "IOMobileFramebuffer")
	reportArch(*root,
		"Applications/PreBoard.app/PreBoard",
		"System/Library/CoreServices/SpringBoard.app/SpringBoard",
		"Applications/AAUIViewService.app/AAUIViewService",
		"Applications/MobileSMS.app/MobileSMS",
		"System/Library/PrivateFrameworks/iTunesStoreUI.framework/PlugIns/SUAskPermissionExtension.appex/SUAskPermissionExtension",
		"usr/libexec/backboardd",
		"usr/libexec/lsd",
		"sbin/launchd")

	step("registry")
	treePath := img(fw.tree.name)
	if *local {
		treePath += ".local"
	}
	if err := installRegistry(*root, treePath); err != nil {
		return fmt.Errorf("registry: %w", err)
	}

	step("data")
	if err := prepareData(*root, *ikernel, false); err != nil {
		return fmt.Errorf("data volume: %w", err)
	}

	// What scripts/demo.sh marks a root it installed with.
	for _, f := range []string{".system-volume", "private/var/.data-volume"} {
		if err := os.WriteFile(filepath.Join(*root, f), nil, 0o644); err != nil {
			return err
		}
	}
	if !*keep && !*local {
		for _, name := range []string{fw.system.name, fw.cryptex.name} {
			os.Remove(img(name))
			os.Remove(img(name) + ".key")
		}
	}
	step("done")
	return nil
}

func step(name string) { fmt.Println("step", name) }

func progressBytes(files, bytes int64) { fmt.Printf("progress %d %d\n", bytes, files) }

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



// reportImports prints the names a guest binary imports from a framework, so a method number seen
// on a connection can be named by the API the caller actually asks for.
func reportImports(root, path, prefix string) {
	f, err := macho.Open(filepath.Join(root, path))
	if err != nil {
		fmt.Printf("imports: %s: %v\n", path, err)
		return
	}
	defer f.Close()
	syms, err := f.ImportedSymbols()
	if err != nil {
		fmt.Printf("imports: %s: %v\n", path, err)
		return
	}
	shown := 0
	for _, name := range syms {
		if len(prefix) > 0 && !strings.Contains(name, prefix) {
			continue
		}
		fmt.Printf("import: %s\n", name)
		shown++
	}
	fmt.Printf("imports: %d of %d symbols match %q in %s\n", shown, len(syms), prefix, path)
}

// reportSelectors prints, from a guest binary's own code, every site that sets up a
// IOMobileFramebuffer method call with one of `sels`, with the code around it. A method number
// alone says nothing: the strings the surrounding code refers to say what the call is for.
func reportSelectors(root, path string, sels []uint32) {
	f, err := macho.Open(filepath.Join(root, path))
	if err != nil {
		fmt.Printf("sel: %s: %v\n", path, err)
		return
	}
	defer f.Close()
	var text []byte
	var base uint64
	for _, sec := range f.Sections {
		if sec.Seg == "__TEXT" && sec.Name == "__text" {
			text, _ = sec.Data()
			base = sec.Addr
		}
	}
	if len(text) < 16 {
		fmt.Printf("sel: %s: no __text\n", path)
		return
	}
	word := func(off int) uint32 { return binary.LittleEndian.Uint32(text[off:]) }
	for _, sel := range sels {
		want := 0x52800001 | sel<<5 // mov w1, #sel
		found := 0
		for off := 0; off+4*6 < len(text); off += 4 {
			if word(off) != want {
				continue
			}
			call := false
			for k := 1; k <= 4; k++ {
				if word(off+4*k)&0xfc000000 == 0x94000000 {
					call = true
				}
			}
			if !call {
				continue
			}
			found++
			fmt.Printf("sel %d at %#x:", sel, base+uint64(off))
			for k := -24; k <= 12; k++ {
				if off+4*k >= 0 && off+4*k+4 <= len(text) {
					fmt.Printf(" %08x", word(off+4*k))
				}
			}
			fmt.Printf("\n")
		}
		fmt.Printf("sel %d: %d call sites in %s\n", sel, found, path)
	}
}

// reportArch prints each of `paths`' Mach-O cputype and cpusubtype as the file itself has them,
// with its size, and the pair the kernel reports for the guest beside them. The preboard stage
// is decided by whether MobileInstallation finds a binary to be this machine's architecture, and
// that answer is in the file rather than in a boot: this prints it before anything runs.
func reportArch(root string, paths ...string) {
	for _, p := range paths {
		path := filepath.Join(root, p)
		f, err := os.Open(path)
		if err != nil {
			fmt.Printf("arch: %s: %v\n", p, err)
			continue
		}
		var h [4096]byte
		n, _ := io.ReadFull(f, h[:])
		f.Close()
		size := int64(-1)
		if st, err := os.Stat(path); err == nil {
			size = st.Size()
		}
		// A fat file is what MobileInstallation calls a FAT input file, and it compares the
		// architecture it picks out of it; a thin one is compared as it stands. Print which,
		// and every slice, so the line can be read against the message the check logs.
		if n >= 8 && binary.BigEndian.Uint32(h[:]) == 0xcafebabe {
			count := binary.BigEndian.Uint32(h[4:])
			if count > 16 {
				count = 16
			}
			fmt.Printf("arch: %s: FAT, %d slices, size %d\n", p, binary.BigEndian.Uint32(h[4:]), size)
			for i := uint32(0); i < count; i++ {
				off := 8 + 20*int(i)
				if off+20 > n {
					break
				}
				fmt.Printf("arch:   slice %d: cputype %#x cpusubtype %#x\n", i,
					binary.BigEndian.Uint32(h[off:]), binary.BigEndian.Uint32(h[off+4:]))
			}
			continue
		}
		if n < 32 || binary.LittleEndian.Uint32(h[:]) != 0xfeedfacf {
			fmt.Printf("arch: %s: not a 64-bit Mach-O (%d bytes)\n", p, n)
			continue
		}
		fmt.Printf("arch: %s: thin, cputype %#x cpusubtype %#x size %d\n",
			p, binary.LittleEndian.Uint32(h[4:]), binary.LittleEndian.Uint32(h[8:]), size)
	}
	// What the guest says it is (kernel/bsd_sysctl.cpp): the other half of the comparison.
	fmt.Printf("arch: the guest reports hw.cputype 0x100000c hw.cpusubtype 0x80000002\n")
}
