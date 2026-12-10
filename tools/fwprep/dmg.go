// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"compress/bzip2"
	"compress/flate"
	"compress/zlib"
	"encoding/binary"
	"fmt"
	"io"
	"sort"
	"sync"

	"github.com/blacktop/go-plist"
	"github.com/blacktop/lzfse-cgo"
)

// Firmware before iOS 17 ships its volumes as UDIF (".dmg") images: a whole disk, GPT and
// APFS partition, stored as compressed blocks described by the resource fork at the end of
// the file. Later firmware ships AEA archives instead (image.go). This reads a UDIF image
// as the plain disk image it stands for, so that the rest of fwprep sees the same thing
// either way: an APFS container at an offset.
//
// Only what an IPSW's volumes use is handled: block types raw, zero, zlib, bzip2, LZFSE and
// LZVN, and a single fork.

const (
	kolySize = 512

	blockZero   = 0x00000000
	blockRaw    = 0x00000001 // stored, not compressed
	blockIgnore = 0x00000002 // no data at all: reads as zero
	blockADC    = 0x80000004
	blockZlib   = 0x80000005
	blockBzip2  = 0x80000006
	blockLZFSE  = 0x80000007
	blockLZVN   = 0x80000008

	blockTerminator = 0xFFFFFFFF
)

// dmgBlock is one run of the image: count sectors at sector, held in the file at coff.
type dmgBlock struct {
	typ           uint32
	sector, count uint64
	coff, clen    uint64
}

// dmgImage is a UDIF file read as the disk image it holds.
type dmgImage struct {
	f      io.ReaderAt
	size   int64 // of the file
	blocks []dmgBlock
	sector uint64 // sectors before the first block's sector
	mu     sync.Mutex
	cache  map[int][]byte // decompressed block data, by index
	order  []int
}

// isDMG reports whether f is a UDIF image: its last 512 bytes are the koly trailer.
func isDMG(f io.ReaderAt, size int64) bool {
	if size < kolySize {
		return false
	}
	var magic [4]byte
	if _, err := f.ReadAt(magic[:], size-kolySize); err != nil {
		return false
	}
	return string(magic[:]) == "koly"
}

func openDMG(f io.ReaderAt, size int64) (*dmgImage, error) {
	koly := make([]byte, kolySize)
	if _, err := f.ReadAt(koly, size-kolySize); err != nil {
		return nil, fmt.Errorf("koly: %w", err)
	}
	if string(koly[:4]) != "koly" {
		return nil, fmt.Errorf("not a UDIF image")
	}
	xmlOff := binary.BigEndian.Uint64(koly[216:])
	xmlLen := binary.BigEndian.Uint64(koly[224:])
	if xmlOff == 0 || xmlLen == 0 || int64(xmlOff+xmlLen) > size {
		return nil, fmt.Errorf("UDIF resource fork at %#x+%#x is outside the file", xmlOff, xmlLen)
	}
	xml := make([]byte, xmlLen)
	if _, err := f.ReadAt(xml, int64(xmlOff)); err != nil {
		return nil, fmt.Errorf("UDIF resource fork: %w", err)
	}
	// Decoded as a generic map: the resource fork's own keys ("resource-fork", "blkx",
	// "Data") do not survive a struct's field names, and there is nothing to type here.
	var doc map[string]any
	if _, err := plist.Unmarshal(xml, &doc); err != nil {
		return nil, fmt.Errorf("UDIF resource fork: %w", err)
	}
	rf, _ := doc["resource-fork"].(map[string]any)
	list, _ := rf["blkx"].([]any)
	d := &dmgImage{f: f, size: size, cache: map[int][]byte{}}
	for _, item := range list {
		e, ok := item.(map[string]any)
		if !ok {
			continue
		}
		data, _ := e["Data"].([]byte)
		if len(data) == 0 {
			continue
		}
		blocks, err := mishBlocks(data, size)
		if err != nil {
			// A partition this does not read (a second fork, an exotic one) is skipped;
			// the APFS partition is what the caller wants and it is a plain run.
			continue
		}
		d.blocks = append(d.blocks, blocks...)
	}
	if len(d.blocks) == 0 {
		return nil, fmt.Errorf("UDIF: no blocks")
	}
	sort.Slice(d.blocks, func(i, j int) bool { return d.blocks[i].sector < d.blocks[j].sector })
	d.sector = d.blocks[0].sector
	return d, nil
}

// mishBlocks parses one blkx table's descriptors. The descriptor array's offset in the table
// depends on the checksum's width, which differs between writers, so it is found by what
// parses: every type known and every run inside the file.
func mishBlocks(data []byte, size int64) ([]dmgBlock, error) {
	if len(data) < 0xC4 || string(data[:4]) != "mish" {
		return nil, fmt.Errorf("not a mish table")
	}
	base := binary.BigEndian.Uint64(data[8:])
	sectors := binary.BigEndian.Uint64(data[16:])
	for _, off := range []int{0xCC, 0xC4, 0xD4} {
		n := (len(data) - off) / 40
		if n == 0 {
			continue
		}
		blocks := make([]dmgBlock, 0, n)
		ok := true
		for i := 0; i < n; i++ {
			b := data[off+i*40:]
			blk := dmgBlock{
				typ:    binary.BigEndian.Uint32(b[0:]),
				sector: binary.BigEndian.Uint64(b[8:]),
				count:  binary.BigEndian.Uint64(b[16:]),
				coff:   binary.BigEndian.Uint64(b[24:]),
				clen:   binary.BigEndian.Uint64(b[32:]),
			}
			if blk.typ == blockTerminator {
				// The table ends with one: the image's whole sector count, no data.
				break
			}
			switch blk.typ {
			case blockZero, blockRaw, blockIgnore, blockADC, blockZlib, blockBzip2, blockLZFSE, blockLZVN:
			default:
				ok = false
			}
			if blk.coff+blk.clen > uint64(size) {
				ok = false
			}
			blk.sector += base
			blocks = append(blocks, blk)
			if !ok {
				break
			}
		}
		// The descriptors must cover the table's own sector count: a wrong starting offset
		// parses as blocks of type 0, so the types alone do not settle it.
		var covered uint64
		for _, b := range blocks {
			covered += b.count
		}
		if ok && covered == sectors {
			return blocks, nil
		}
	}
	return nil, fmt.Errorf("mish: no descriptor layout parses")
}

// Size is the disk image's size in bytes: to the end of its last block.
func (d *dmgImage) Size() int64 {
	last := d.blocks[len(d.blocks)-1]
	return int64((last.sector + last.count) * 512)
}

// ReadAt reads the disk image, decompressing the blocks that cover the range.
func (d *dmgImage) ReadAt(p []byte, off int64) (int, error) {
	if off < 0 {
		return 0, fmt.Errorf("negative offset")
	}
	total := d.Size()
	read := 0
	for read < len(p) {
		if off >= total {
			return read, io.EOF
		}
		i := d.find(uint64(off) / 512)
		if i < 0 {
			// A hole between blocks reads as zero, as an unallocated sector would.
			n := len(p) - read
			for j := 0; j < n; j++ {
				p[read+j] = 0
			}
			return len(p), nil
		}
		blk := d.blocks[i]
		buf, err := d.block(i)
		if err != nil {
			return read, err
		}
		start := uint64(off) - blk.sector*512
		if start >= uint64(len(buf)) {
			return read, fmt.Errorf("block %d: offset %#x past its %#x bytes", i, start, len(buf))
		}
		n := copy(p[read:], buf[start:])
		read += n
		off += int64(n)
	}
	return read, nil
}

// find returns the index of the block holding sector, or -1.
func (d *dmgImage) find(sector uint64) int {
	i := sort.Search(len(d.blocks), func(i int) bool {
		return d.blocks[i].sector+d.blocks[i].count > sector
	})
	if i < len(d.blocks) && d.blocks[i].sector <= sector {
		return i
	}
	return -1
}

// block returns block i's data, decompressed, kept in a small cache: reads walk the image in
// order, and a block is read again only when a range spans it.
func (d *dmgImage) block(i int) ([]byte, error) {
	d.mu.Lock()
	if b, ok := d.cache[i]; ok {
		d.mu.Unlock()
		return b, nil
	}
	d.mu.Unlock()
	blk := d.blocks[i]
	want := int(blk.count * 512)
	var out []byte
	switch blk.typ {
	case blockZero, blockIgnore:
		out = make([]byte, want)
	case blockRaw:
		out = make([]byte, want)
		if _, err := d.f.ReadAt(out, int64(blk.coff)); err != nil {
			return nil, fmt.Errorf("block %d: %w", i, err)
		}
	default:
		comp := make([]byte, blk.clen)
		if _, err := d.f.ReadAt(comp, int64(blk.coff)); err != nil {
			return nil, fmt.Errorf("block %d: %w", i, err)
		}
		var err error
		switch blk.typ {
		case blockZlib:
			var r io.ReadCloser
			if r, err = zlib.NewReader(bytes.NewReader(comp)); err != nil {
				// Some writers store a bare deflate stream.
				r = flate.NewReader(bytes.NewReader(comp))
			}
			out, err = io.ReadAll(r)
			if err == nil {
				err = r.Close()
			}
		case blockBzip2:
			out, err = io.ReadAll(bzip2.NewReader(bytes.NewReader(comp)))
		case blockLZFSE:
			out = lzfse.DecodeBuffer(comp)
			if len(out) == 0 {
				err = fmt.Errorf("LZFSE block did not decode")
			}
		case blockLZVN:
			out = make([]byte, want)
			if n := int(lzfse.DecodeLZVNBuffer(comp, out)); n != want {
				err = fmt.Errorf("LZVN block decoded to %d of %d bytes", n, want)
			}
		default:
			err = fmt.Errorf("block type %#x", blk.typ)
		}
		if err != nil {
			return nil, fmt.Errorf("block %d: %w", i, err)
		}
	}
	if len(out) != want {
		return nil, fmt.Errorf("block %d: %d bytes, want %d", i, len(out), want)
	}
	d.mu.Lock()
	if len(d.order) >= 16 {
		delete(d.cache, d.order[0])
		d.order = d.order[1:]
	}
	d.cache[i] = out
	d.order = append(d.order, i)
	d.mu.Unlock()
	return out, nil
}

// apfsWindow finds the APFS container in a disk image and returns its offset and size: the
// container superblock starts 32 bytes before its NXSB magic, and the blocks after it say how
// big the container is.
func apfsWindow(r io.ReaderAt, size int64) (int64, int64, error) {
	const probe = 8 << 20
	head := make([]byte, probe)
	n, _ := r.ReadAt(head, 0)
	head = head[:n]
	for off := 0; ; {
		i := bytes.Index(head[off:], []byte("NXSB"))
		if i < 0 {
			break
		}
		start := int64(off+i) - 32
		if start >= 0 {
			sb := make([]byte, 0x200)
			if _, err := r.ReadAt(sb, start); err == nil {
				if blockSize := binary.LittleEndian.Uint32(sb[36:]); blockSize >= 4096 && blockSize <= 65536 {
					blocks := binary.LittleEndian.Uint64(sb[40:])
					if span := int64(blocks) * int64(blockSize); span > 0 && start+span <= size {
						return start, span, nil
					}
				}
			}
		}
		off += i + 4
	}
	return 0, 0, fmt.Errorf("no APFS container in the first %d bytes", probe)
}
