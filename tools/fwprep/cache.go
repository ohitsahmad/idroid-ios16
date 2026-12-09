package main

import (
	"encoding/binary"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
)

// The shared cache, prepared for a host that maps it at its unslid base with the
// pointer-authentication keys off: what fw/cache_apply.py does (the two must agree; it says
// why each change is made), in place.

const (
	pageAttrNoRebase = 0xFFFF
	mrsTpidrroMask   = 0xFFFFFFE0
	mrsTpidrro       = 0xD53BD060
	movFromX18       = 0xAA1203E0
)

type codePatch struct {
	addr   uint64
	expect []uint32
	words  []uint32
}

func branch(from, to uint64) uint32 { return 0x14000000 | uint32(((to-from)>>2)&0x3FFFFFF) }

var codePatches = []codePatch{
	{0x184301BB4, []uint32{0xD503237F}, []uint32{branch(0x184301BB4, 0x1846713D8)}}, // AccelServer::renderer -> sw_renderer
	{0x1846BA540, nil, []uint32{0xD2800000, 0xD65F03C0}},                            // CAMetalContextCreate -> NULL
}

var le = binary.LittleEndian

type mapping struct{ addr, size, foff, sfoff, sfsize uint64; initp uint32 }

func slideMappings(b []byte) []mapping {
	off, count := le.Uint32(b[0x138:]), le.Uint32(b[0x13c:])
	var out []mapping
	if off == 0 {
		return nil
	}
	for i := uint32(0); i < count; i++ {
		p := b[off+i*56:]
		out = append(out, mapping{addr: le.Uint64(p), size: le.Uint64(p[8:]), foff: le.Uint64(p[16:]),
			sfoff: le.Uint64(p[24:]), sfsize: le.Uint64(p[32:]), initp: le.Uint32(p[52:])})
	}
	return out
}

func plainMappings(b []byte) []mapping {
	off, count := le.Uint32(b[0x10:]), le.Uint32(b[0x14:])
	var out []mapping
	for i := uint32(0); i < count; i++ {
		p := b[off+i*32:]
		out = append(out, mapping{addr: le.Uint64(p), size: le.Uint64(p[8:]), foff: le.Uint64(p[16:]), initp: le.Uint32(p[28:])})
	}
	return out
}

func applySlideV5(b []byte, m mapping) (int, error) {
	s := b[m.sfoff:]
	version, pageSize, count := le.Uint32(s), le.Uint32(s[4:]), le.Uint32(s[8:])
	if version != 5 {
		return 0, fmt.Errorf("slide info v%d not handled (mapping at %#x)", version, m.addr)
	}
	valueAdd := le.Uint64(s[16:])
	fixed := 0
	for page := uint32(0); page < count; page++ {
		start := le.Uint16(s[24+page*2:])
		if start == pageAttrNoRebase {
			continue
		}
		loc := m.foff + uint64(page)*uint64(pageSize) + uint64(start)
		for {
			raw := le.Uint64(b[loc:])
			offset := raw & (1<<34 - 1)
			next := (raw >> 52) & 0x7FF
			var value uint64
			if raw>>63 != 0 {
				value = valueAdd + offset
			} else {
				value = (valueAdd + offset) | ((raw>>34)&0xFF)<<56
			}
			le.PutUint64(b[loc:], value)
			fixed++
			if next == 0 {
				break
			}
			loc += next * 8
		}
	}
	return fixed, nil
}

func rewriteTpidrro(b []byte, m mapping) int {
	n := 0
	for off := m.foff; off+4 <= m.foff+m.size; off += 4 {
		if w := le.Uint32(b[off:]); w&mrsTpidrroMask == mrsTpidrro {
			le.PutUint32(b[off:], movFromX18|(w&0x1F))
			n++
		}
	}
	return n
}

func applyCodePatches(b []byte) (int, error) {
	done := 0
	for _, p := range codePatches {
		for _, m := range plainMappings(b) {
			if p.addr < m.addr || p.addr >= m.addr+m.size {
				continue
			}
			off := m.foff + p.addr - m.addr
			same := true
			for i, w := range p.words {
				same = same && le.Uint32(b[off+uint64(i)*4:]) == w
			}
			if !same {
				for i, w := range p.expect {
					if have := le.Uint32(b[off+uint64(i)*4:]); have != w {
						return done, fmt.Errorf("patch at %#x: found %#x, not %#x", p.addr, have, w)
					}
				}
				for i, w := range p.words {
					le.PutUint32(b[off+uint64(i)*4:], w)
				}
			}
			done++
			break
		}
	}
	return done, nil
}

// prepareCache prepares the cache files in dir in place and deletes what the device has no
// use for (the symbols, the atlas).
func prepareCache(dir string, progress func(done, total int)) error {
	all, err := filepath.Glob(filepath.Join(dir, "dyld_shared_cache_arm64e*"))
	if err != nil {
		return err
	}
	sort.Strings(all)
	var files []string
	for _, p := range all {
		switch filepath.Ext(p) {
		case ".atlas", ".symbols", ".map":
			if err := os.Remove(p); err != nil {
				return err
			}
		default:
			files = append(files, p)
		}
	}
	// The files are independent of each other: `workers` at once.
	var done atomic.Int64
	var failure error
	var mu sync.Mutex
	next := make(chan string)
	var wg sync.WaitGroup
	for i := 0; i < workers; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for p := range next {
				err := prepareCacheFile(p)
				mu.Lock()
				if err != nil && failure == nil {
					failure = fmt.Errorf("%s: %w", filepath.Base(p), err)
				}
				n := int(done.Add(1))
				if progress != nil {
					progress(n, len(files))
				}
				mu.Unlock()
			}
		}()
	}
	for _, p := range files {
		next <- p
	}
	close(next)
	wg.Wait()
	return failure
}

func prepareCacheFile(path string) error {
	f, err := os.OpenFile(path, os.O_RDWR, 0)
	if err != nil {
		return err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil || info.Size() < 0x200 {
		return err
	}
	b, err := syscall.Mmap(int(f.Fd()), 0, int(info.Size()), syscall.PROT_READ|syscall.PROT_WRITE, syscall.MAP_SHARED)
	if err != nil {
		return err
	}
	defer syscall.Munmap(b)
	if !strings.HasPrefix(string(b[:7]), "dyld_v1") {
		return nil
	}
	for _, m := range slideMappings(b) {
		if m.sfsize == 0 {
			continue
		}
		if _, err := applySlideV5(b, m); err != nil {
			return err
		}
	}
	for _, m := range plainMappings(b) {
		if m.initp&4 != 0 {
			rewriteTpidrro(b, m)
		}
	}
	if _, err := applyCodePatches(b); err != nil {
		return err
	}
	// MAP_SHARED: the changes are the file's when it is unmapped.
	return nil
}

func cacheCmd(args []string) error {
	if len(args) != 1 {
		usage()
	}
	return prepareCache(args[0], func(done, total int) { fmt.Printf("progress %d %d\n", done, total) })
}
