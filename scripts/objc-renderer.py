#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print the Objective-C methods that choose Core Animation's renderer on iOS 16.

No boot. The cache's symbol table is stripped on 16, but the Objective-C metadata is not: this
reads the image's own __objc_classlist and method lists and prints every method whose selector
names a renderer, with the class it belongs to, the IMP, and the IMP's first instructions, so a
stub that returns zero is visible next to the software renderer it should have been.

The cache stores its pointers as chained fixups (arm64e authenticated ones included), so every
pointer here is decoded through the image's own LC_DYLD_CHAINED_FIXUPS table before it is
followed; a raw read of one of those slots is not an address. When nothing decodes, the raw
bytes are printed so the format is visible instead of guessed at again.

Classes that have both a renderer method and a sw_renderer method come first: they are the pair
the iOS 27 patch joins.
"""
import glob
import os
import struct
import sys

MAGIC = b"dyld_v1"
H_MAPPINGS = 0x10
H_IMAGES_TEXT = 0x88
MAPPING = 32
IMAGE_TEXT = 32
LC_SEGMENT_64 = 0x19
LC_DYLD_CHAINED_FIXUPS = 0x80000034
SECTION_64 = 80
SELECTORS = ("renderer", "rendererWithMTLTexture:options:", "rendererWithEAGLContext:options:",
             "rendererDidChange:", "sw_renderer")
WANT = ("renderer", "Renderer")
# chained pointer formats whose rebase target is an offset from the image base
FORMAT_OFFSET = (6, 9, 12)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def mappings(b):
    off, count = u32(b, H_MAPPINGS), u32(b, H_MAPPINGS + 4)
    out = []
    for i in range(count):
        if off + (i + 1) * MAPPING > len(b):
            break
        addr, size, foff, maxp, initp = struct.unpack_from("<QQQII", b, off + i * MAPPING)
        out.append((addr, size, foff, initp))
    return out


def images_text(b):
    off, count = u64(b, H_IMAGES_TEXT), u64(b, H_IMAGES_TEXT + 8)
    out = []
    if not count or count > 20000 or off + count * IMAGE_TEXT > len(b):
        return out
    for i in range(count):
        load, size, pathoff = struct.unpack_from("<QII", b, i * IMAGE_TEXT + off + 16)
        out.append((load, size, pathoff))
    return out


class Cache:
    def __init__(self, data, maps, load):
        self.data, self.maps, self.load = data, maps, load
        self.fixups, self.format, self.fixup_note = {}, 0, "none"

    def offset(self, addr):
        for a, size, foff, _ in self.maps:
            if a <= addr < a + size:
                return foff + (addr - a)
        return None

    def read(self, addr, n):
        off = self.offset(addr)
        if off is None or off + n > len(self.data):
            return None
        return self.data[off:off + n]

    def file_string(self, off, limit=512):
        if off < 0 or off >= len(self.data):
            return None
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("utf-8")
        except UnicodeDecodeError:
            return None

    def string(self, addr, limit=256):
        off = self.offset(addr)
        return self.file_string(off, limit) if off is not None else None

    def decode(self, raw):
        """A chained pointer's target, under the format this image declares."""
        if not raw:
            return None
        auth = raw >> 63
        if self.format in (1, 9, 12):
            if auth:
                target = raw & 0xFFFFFFFF
                return self.load + target if self.format in FORMAT_OFFSET else target
            target = raw & 0x7FFFFFFFFFF
            return self.load + target if self.format in FORMAT_OFFSET else target
        if self.format in (2, 6):
            if raw >> 63:
                return None  # a bind: no address to read here
            target = raw & 0xFFFFFFFFF
            return self.load + target if self.format == 6 else target
        return None

    def q(self, addr):
        if addr in self.fixups:
            return self.fixups[addr]
        raw = self.read(addr, 8)
        return struct.unpack("<Q", raw)[0] if raw else None

    def pointer(self, addr):
        """The pointer stored at `addr`, decoded whether it is a fixup or a plain address."""
        if addr in self.fixups:
            return self.fixups[addr]
        raw = self.read(addr, 8)
        if not raw:
            return None
        value = struct.unpack("<Q", raw)[0]
        if self.load <= value < self.load + 0x8000000:
            return value
        decoded = self.decode(value)
        if decoded and self.offset(decoded) is not None:
            return decoded
        return None

    def load_commands(self):
        head = self.read(self.load, 32)
        if not head:
            return None, []
        magic, _, _, _, ncmds, _, _, _ = struct.unpack("<IiiIIIII", head)
        if magic != 0xFEEDFACF:
            return None, []
        out = []
        at = self.load + 32
        for _ in range(ncmds):
            cmd = self.read(at, 8)
            if not cmd:
                break
            what, size = struct.unpack("<II", cmd)
            out.append((what, at, size))
            at += size
        return head, out

    def sections(self):
        _, cmds = self.load_commands()
        out = {}
        for what, at, size in cmds:
            if what != LC_SEGMENT_64 or size < 72:
                continue
            seg = self.read(at, 72)
            nsects = struct.unpack_from("<I", seg, 64)[0]
            for i in range(nsects):
                sec = self.read(at + 72 + i * SECTION_64, SECTION_64)
                if not sec:
                    break
                name = sec[0:16].split(b"\0", 1)[0].decode("ascii", "replace")
                addr, length = struct.unpack_from("<QQ", sec, 32)
                out.setdefault(name, []).append((addr, length))
        return out

    def chained(self):
        """Decode the image's chained fixups into {location address: target address}."""
        _, cmds = self.load_commands()
        cmd = next((c for c in cmds if c[0] == LC_DYLD_CHAINED_FIXUPS), None)
        if not cmd:
            self.fixup_note = "no LC_DYLD_CHAINED_FIXUPS"
            return
        head = self.read(cmd[1], 16)
        dataoff, datasize = struct.unpack_from("<II", head, 8)
        if dataoff + datasize > len(self.data):
            self.fixup_note = "fixups outside the file"
            return
        fixups_version, starts_offset = u32(self.data, dataoff), u32(self.data, dataoff + 4)
        starts = dataoff + starts_offset
        seg_count = u32(self.data, starts)
        decoded = 0
        for i in range(min(seg_count, 64)):
            seg_off = u32(self.data, starts + 4 + 4 * i)
            if not seg_off:
                continue
            info = starts + seg_off
            size, page_size, pointer_format = u16(self.data, info), u16(self.data, info + 4), u16(self.data, info + 6)
            seg_vmoff = u64(self.data, info + 8)
            page_count = u16(self.data, info + 20)
            self.format = pointer_format
            page_start = info + 22
            for page in range(page_count):
                start = u16(self.data, page_start + 2 * page)
                if start == 0xFFFF:
                    continue
                chain = [start & 0x7FFF] if start & 0x8000 else [start]
                for at in chain:
                    while at != 0xFFFF:
                        loc = seg_vmoff + page * page_size + at
                        off = self.offset(self.load + loc)
                        if off is None or off + 8 > len(self.data):
                            break
                        raw = u64(self.data, off)
                        if not (raw >> 62) & 1:  # a bind has no address here
                            target = self.decode(raw)
                            if target is not None:
                                self.fixups[self.load + loc] = target
                                decoded += 1
                        nxt = (raw >> 51) & (0xFFFFFF if self.format == 12 else 0x7FF)
                        if not nxt:
                            break
                        at += nxt * 4
        self.fixup_note = "format %d, %d chained pointers decoded" % (self.format, decoded)


def method_list(cache, addr, is_class):
    head = cache.read(addr, 8)
    if not head:
        return []
    entsize_flags, count = struct.unpack("<II", head)
    if count > 5000:
        return []
    relative = bool(entsize_flags & 0x80000000)
    step = entsize_flags & 0xFFFC
    if step < 12:
        return []
    out = []
    for i in range(count):
        at = addr + 8 + i * step
        if relative:
            raw = cache.read(at, 12)
            if not raw:
                break
            name_off, _, imp_off = struct.unpack("<iii", raw)
            name_addr = at + name_off
            imp = at + 8 + imp_off
        else:
            name_addr = cache.pointer(at)
            imp = cache.pointer(at + 16)
        name = cache.string(name_addr) if name_addr else None
        if not name:
            continue
        out.append((name, imp, is_class))
    return out


def methods_of(cache, class_addr, is_class):
    bits = cache.pointer(class_addr + 0x20)
    if not bits:
        return []
    ro = bits & 0x00007FFFFFFFFFF8
    if not ro:
        return []
    list_addr = cache.pointer(ro + 0x20)
    if not list_addr:
        return []
    return method_list(cache, list_addr, is_class)


def hexdump(cache, addr, n):
    raw = cache.read(addr, n)
    return " ".join("%02x" % b for b in raw) if raw else "(unreadable)"


def main(argv):
    if len(argv) < 2:
        print("usage: objc-renderer.py CACHE")
        return 2
    path = argv[1]
    if not os.path.isfile(path):
        print("cache missing: %s" % path)
        return 1
    files = [path] + [p for p in sorted(glob.glob(path + ".*"))
                      if not p.endswith((".symbols", ".map", ".atlas", ".img4"))]
    seen = set()
    for cache_path in files:
        with open(cache_path, "rb") as f:
            data = f.read()
        if data[:7] != MAGIC:
            continue
        maps = mappings(data)
        for load, size, pathoff in images_text(data):
            name = None
            off = pathoff
            if off < len(data):
                end = data.find(b"\0", off, off + 512)
                if end > off:
                    try:
                        name = data[off:end].decode("utf-8")
                    except UnicodeDecodeError:
                        name = None
            if not name or "QuartzCore" not in name or name in seen:
                continue
            cache = Cache(data, maps, load)
            if cache.offset(load) is None:
                continue
            seen.add(name)
            print("== %s in %s (load %#x)" % (name, os.path.basename(cache_path), load))
            cache.chained()
            print("  chained fixups: %s" % cache.fixup_note)
            secs = cache.sections()
            if not secs:
                print("  no Mach-O header here: metadata not reachable")
                continue
            print("  sections: %d (%s)" % (len(secs), ", ".join(sorted(secs))))
            meth = secs.get("__objc_methname", [])
            if meth:
                addr, length = meth[0]
                blob = cache.read(addr, min(length, 1 << 20)) or b""
                found = []
                for want in WANT:
                    at = blob.find(want.encode())
                    while at >= 0 and len(found) < 40:
                        end = blob.find(b"\0", at)
                        if end > at:
                            s = blob[at:end].decode("utf-8", "replace")
                            if s not in found:
                                found.append(s)
                        at = blob.find(want.encode(), at + 1)
                if found:
                    print("  selectors in __objc_methname: %s" % ", ".join(found[:40]))
            classlist = secs.get("__objc_classlist", [])
            if not classlist:
                print("  no __objc_classlist: the class list is not in this image")
                continue
            addr, length = classlist[0]
            slots = min(length // 8, 6000)
            print("  __objc_classlist at %#x: %d slots" % (addr, slots))
            print("  first 16 bytes: %s" % hexdump(cache, addr, 16))
            rows, decoded, skipped = [], 0, 0
            for i in range(slots):
                ptr = cache.pointer(addr + i * 8)
                if not ptr or cache.offset(ptr) is None:
                    skipped += 1
                    continue
                bits = cache.pointer(ptr + 0x20)
                ro = (bits or 0) & 0x00007FFFFFFFFFF8
                cname = cache.string(cache.pointer(ro + 0x18)) if ro else None
                if not cname:
                    skipped += 1
                    continue
                decoded += 1
                methods = methods_of(cache, ptr, False)
                meta = cache.pointer(ptr)
                if meta and cache.offset(meta) is not None:
                    methods += methods_of(cache, meta, True)
                hits = [(s, imp, is_class) for s, imp, is_class in methods
                        if s in SELECTORS or "renderer" in s.lower()]
                if hits:
                    rows.append((cname, hits))
            print("  classlist slots decoded: %d; skipped: %d; classes with a renderer method: %d"
                  % (decoded, skipped, len(rows)))
            if not decoded:
                first = cache.pointer(addr)
                print("  first slot raw: %s" % hexdump(cache, addr, 8))
                if first and cache.offset(first) is not None:
                    print("  that class: %s" % hexdump(cache, first, 0x28))
                    bits = cache.pointer(first + 0x20)
                    ro = (bits or 0) & 0x00007FFFFFFFFFF8
                    print("  its bits %#x -> class_ro_t %#x: %s"
                          % (bits or 0, ro, hexdump(cache, ro, 0x48)))
            def rank(row):
                sels = {s for s, _, _ in row[1]}
                both = any("sw_renderer" in s for s in sels) and any("sw_renderer" not in s for s in sels)
                return (0 if both else 1, 0 if any("renderer" in s for s in sels) else 1, row[0])
            for cname, hits in sorted(rows, key=rank)[:60]:
                print("  class %s" % cname)
                for sel, imp, is_class in hits[:8]:
                    head = cache.read(imp, 8) if imp else None
                    words = struct.unpack("<II", head) if head else (0, 0)
                    stub = " STUB(returns 0)" if words == (0xD2800000, 0xD65F03C0) else ""
                    print("    %s%s IMP %#x %08x %08x%s"
                          % ("+" if is_class else "-", sel, imp or 0, words[0], words[1], stub))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
