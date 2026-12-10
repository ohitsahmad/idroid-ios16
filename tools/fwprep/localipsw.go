// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"archive/zip"
	"fmt"
	"io"
	"os"
)

// localIPSW is an IPSW read where it lies: the device tree through the archive's own reader
// (which inflates it), and an image in place when the archive stores it. iOS 16's cryptex is
// deflated, so that one is inflated into a temporary file in the private work directory and read from
// there; iOS 27's two are stored.
type localIPSW struct {
	source   io.ReaderAt
	size     int64
	fw       firmware
	members  map[string]*zip.File // by name in the archive
	files    []*os.File           // the inflated members, closed by cleanup
	tempDir  string               // private writable directory; Android cannot use /data/local/tmp
	inflated map[string]*os.File  // by base name
}

func openLocalIPSW(f *os.File, fw firmware) (*localIPSW, error) {
	size, err := f.Seek(0, io.SeekEnd)
	if err != nil {
		return nil, fmt.Errorf("local IPSW must be seekable: %w", err)
	}
	if size != fw.ipswSize {
		return nil, fmt.Errorf("wrong IPSW size: %d (expected %d, %s %s)", size, fw.ipswSize, fw.version, fw.build)
	}
	return parseLocalIPSW(f, size, fw)
}

// archiveName is where a member sits in the IPSW: the device tree under Firmware/all_flash/,
// the images at the top.
func (a *localIPSW) archiveName(base string) string {
	if base == a.fw.tree.name {
		return deviceTreeDir + base
	}
	return base
}

func parseLocalIPSW(source io.ReaderAt, size int64, fw firmware) (*localIPSW, error) {
	z, err := zip.NewReader(source, size)
	if err != nil {
		return nil, err
	}
	a := &localIPSW{source: source, size: size, fw: fw, members: map[string]*zip.File{},
		inflated: map[string]*os.File{}}
	for _, m := range []member{fw.tree, fw.cryptex, fw.system} {
		name := a.archiveName(m.name)
		for _, f := range z.File {
			if f.Name != name {
				continue
			}
			if a.members[name] != nil {
				return nil, fmt.Errorf("duplicate member %s", name)
			}
			a.members[name] = f
		}
		f := a.members[name]
		if f == nil || f.UncompressedSize64 != m.size {
			return nil, fmt.Errorf("missing or wrong-sized member %s", name)
		}
		if m.stored && (f.Method != zip.Store || f.CompressedSize64 != m.size) {
			return nil, fmt.Errorf("%s is compressed; direct reading requires ZIP Store", name)
		}
	}
	return a, nil
}

func (a *localIPSW) section(name string) (io.ReaderAt, int64, error) {
	f := a.members[a.archiveName(name)]
	if f == nil {
		return nil, 0, fmt.Errorf("not a member: %s", name)
	}
	if f.Method == zip.Store {
		off, err := f.DataOffset()
		n := int64(f.UncompressedSize64)
		if err != nil || off < 0 || n < 0 || off > a.size || n > a.size-off {
			return nil, 0, fmt.Errorf("invalid member range: %s", name)
		}
		return io.NewSectionReader(a.source, off, n), n, nil
	}
	// Deflated: inflate it once, into a temporary file (the cryptex is 2.9 GB unpacked).
	if tmp, ok := a.inflated[name]; ok {
		return tmp, int64(f.UncompressedSize64), nil
	}
	tmp, err := os.CreateTemp(a.tempDir, "idroid-ipsw-*")
	if err != nil {
		return nil, 0, err
	}
	// The open descriptor outlives the directory entry on Linux, Android and macOS.
	// Unlink now so a force-stopped installer does not strand gigabytes of temp data.
	if err := os.Remove(tmp.Name()); err != nil {
		tmp.Close()
		return nil, 0, err
	}
	rc, err := f.Open()
	if err != nil {
		tmp.Close()
		return nil, 0, err
	}
	n, err := io.Copy(tmp, rc)
	rc.Close()
	if err != nil || n != int64(f.UncompressedSize64) {
		tmp.Close()
		return nil, 0, fmt.Errorf("inflating %s: %v after %d bytes", name, err, n)
	}
	a.files = append(a.files, tmp)
	a.inflated[name] = tmp
	return tmp, n, nil
}

func (a *localIPSW) tree() ([]byte, error) {
	f := a.members[a.archiveName(a.fw.tree.name)]
	if f == nil {
		return nil, fmt.Errorf("not a member: %s", a.fw.tree.name)
	}
	r, err := f.Open()
	if err != nil {
		return nil, err
	}
	defer r.Close()
	b, err := io.ReadAll(io.LimitReader(r, int64(f.UncompressedSize64)+1))
	if err != nil {
		return nil, err
	}
	if uint64(len(b)) != f.UncompressedSize64 {
		return nil, fmt.Errorf("device tree size mismatch")
	}
	return b, nil
}

// cleanup removes what the inflation left.
func (a *localIPSW) cleanup() {
	for _, f := range a.files {
		f.Close()
	}
	a.files, a.inflated = nil, map[string]*os.File{}
}
