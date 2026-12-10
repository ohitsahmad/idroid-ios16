// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"archive/zip"
	"bytes"
	"io"
	"os"
	"path/filepath"
	"testing"
)

func TestLocalIPSW(t *testing.T) {
	fw := firmware{
		version: "test", build: "0",
		system:  member{"111-00001-001.dmg", 3, true},  // stored: read where it lies
		cryptex: member{"111-00002-002.dmg", 3, false}, // deflated, as iOS 16's is
		tree:    member{"DeviceTree.d27ap.im4p", 3, false},
	}
	build := func(systemMethod uint16, duplicate bool) []byte {
		var b bytes.Buffer
		w := zip.NewWriter(&b)
		add := func(name string, method uint16) {
			f, e := w.CreateHeader(&zip.FileHeader{Name: name, Method: method})
			if e != nil {
				t.Fatal(e)
			}
			f.Write([]byte("abc"))
		}
		add(deviceTreeDir+fw.tree.name, zip.Deflate)
		add(fw.cryptex.name, zip.Deflate)
		add(fw.system.name, systemMethod)
		if duplicate {
			add(fw.system.name, zip.Store)
		}
		if e := w.Close(); e != nil {
			t.Fatal(e)
		}
		return b.Bytes()
	}
	raw := build(zip.Store, false)
	a, e := parseLocalIPSW(bytes.NewReader(raw), int64(len(raw)), fw)
	if e != nil {
		t.Fatal(e)
	}
	tree, e := a.tree()
	if e != nil || string(tree) != "abc" {
		t.Fatal(tree, e)
	}
	// The stored image is read in place.
	r, n, e := a.section(fw.system.name)
	if e != nil || n != 3 {
		t.Fatal(n, e)
	}
	b := make([]byte, 3)
	if _, e = r.ReadAt(b, 0); e != nil || string(b) != "abc" {
		t.Fatal(b, e)
	}
	if _, e = r.ReadAt(b, 3); e != io.EOF {
		t.Fatal(e)
	}
	// The deflated one uses a private, unlinked file until cleanup closes its descriptor.
	a.tempDir = t.TempDir()
	r, n, e = a.section(fw.cryptex.name)
	if e != nil || n != 3 {
		t.Fatal(n, e)
	}
	if _, e = r.ReadAt(b, 0); e != nil || string(b) != "abc" {
		t.Fatal(b, e)
	}
	tmp := a.inflated[fw.cryptex.name]
	if tmp == nil {
		t.Fatal("no inflated file")
	}
	name := tmp.Name()
	if filepath.Dir(name) != a.tempDir {
		t.Fatal("inflated file outside private directory:", name)
	}
	if _, e = os.Stat(name); !os.IsNotExist(e) {
		t.Fatal("inflated file was not unlinked:", name, e)
	}
	a.cleanup()
	if _, e = tmp.ReadAt(b, 0); e == nil {
		t.Fatal("cleanup left the inflated descriptor open")
	}
	// Corrupt the device tree CRC in the central directory, not an image:
	// an image's integrity is the installer's business.
	a2, e := parseLocalIPSW(bytes.NewReader(raw), int64(len(raw)), fw)
	if e != nil {
		t.Fatal(e)
	}
	a2.members[deviceTreeDir+fw.tree.name].CRC32 ^= 1
	if _, e = a2.tree(); e == nil {
		t.Fatal("device tree CRC corruption accepted")
	}
	// A stored image that the archive deflates cannot be read in place.
	if _, e = parseLocalIPSW(bytes.NewReader(build(zip.Deflate, false)), int64(len(build(zip.Deflate, false))), fw); e == nil {
		t.Fatal("compressed system image accepted")
	}
	if _, e = parseLocalIPSW(bytes.NewReader(build(zip.Store, true)), int64(len(build(zip.Store, true))), fw); e == nil {
		t.Fatal("duplicate member accepted")
	}
}
