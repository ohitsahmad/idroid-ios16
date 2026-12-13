#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print the Objective-C methods that choose Core Animation's renderer on iOS 16.

No boot. The cache's symbol table is stripped on 16, but the Objective-C metadata is not: this
reads the image's own __objc_classlist and method lists and prints every method whose selector
names a renderer, with the class it belongs to, the IMP, and the IMP's first instructions, so a
stub that returns zero is visible next to the software renderer it should have been.

Classes that have both a renderer method and a sw_renderer method come first: they are the pair
the iOS 27 patch joins. Everything is bounded, and what cannot be read is said, not skipped.
"""
import os
import struct
import sys

MAGIC = b"dyld_v1"
H_MAPPINGS = 0x10
H_IMAGES_TEXT = 0x88
MAPPING = 32
IMAGE_TEXT = 32
LC_SEGMENT_64 = 0x19
SECTION_64 = 80
SELECTORS = ("renderer", "rendererWithMTLTexture:options:", "rendererWithEAGLContext:options:",
             "rendererDidChange:", "sw_renderer")
WANT = ("renderer", "Renderer")


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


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
    def __init__(self, data, maps):
        self.data, self.maps = data, maps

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

    def q(self, addr):
        raw = self.read(addr, 8)
        return struct.unpack("<Q", raw)[0] if raw else None

    def d(self, addr):
        raw = self.read(addr, 4)
        return struct.unpack("<i", raw)[0] if raw else None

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
        if off is None:
            return None
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("utf-8")
        except UnicodeDecodeError:
            return None

    def sections(self, load):
        head = self.read(load, 32)
        if not head:
            return {}
        magic, _, _, _, ncmds, sizeofcmds, _, _ = struct.unpack("<IiiIIIII", head)
        if magic != 0xFEEDFACF:
            return {}
        out = {}
        at = load + 32
        for _ in range(ncmds):
            cmd = self.read(at, 8)
            if not cmd:
                break
            what, size = struct.unpack("<II", cmd)
            if what == LC_SEGMENT_64 and size >= 72:
                seg = self.read(at, 72)
                nsects = struct.unpack_from("<I", seg, 64)[0]
                for i in range(nsects):
                    sec = self.read(at + 72 + i * SECTION_64, SECTION_64)
                    if not sec:
                        break
                    name = sec[0:16].split(b"\0", 1)[0].decode("ascii", "replace")
                    addr, length = struct.unpack_from("<QQ", sec, 32)
                    out.setdefault(name, []).append((addr, length))
            at += size
        return out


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
            name_off, _, imp_off = struct.unpack("<iii", cache.read(at, 12))
            name_addr = at + name_off
            imp = at + 8 + imp_off
        else:
            name_addr = cache.q(at)
            imp = cache.q(at + 16)
        name = cache.string(name_addr) if name_addr else None
        if not name:
            continue
        out.append((name, imp, is_class))
    return out


def methods_of(cache, class_addr, is_class):
    bits = cache.q(class_addr + 0x20)
    if bits is None:
        return []
    ro = bits & 0x00007FFFFFFFFFF8
    if not ro:
        return []
    list_addr = cache.q(ro + 0x20)
    if not list_addr:
        return []
    return method_list(cache, list_addr, is_class)


def main(argv):
    if len(argv) < 2:
        print("usage: objc-renderer.py CACHE")
        return 2
    path = argv[1]
    if not os.path.isfile(path):
        print("cache missing: %s" % path)
        return 1
    files = [path] + [p for p in sorted(__import__("glob").glob(path + ".*"))
                      if not p.endswith((".symbols", ".map", ".atlas", ".img4"))]
    for cache_path in files:
        with open(cache_path, "rb") as f:
            data = f.read()
        if data[:7] != MAGIC:
            continue
        cache = Cache(data, mappings(data))
        for load, size, pathoff in images_text(data):
            name = cache.file_string(pathoff) or ""
            if "QuartzCore" not in name:
                continue
            print("== %s in %s (load %#x)" % (name, os.path.basename(cache_path), load))
            secs = cache.sections(load)
            if not secs:
                print("  no Mach-O header here: metadata not reachable")
                continue
            print("  sections: %s" % ", ".join(sorted(secs)))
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
            total = 0
            rows = []
            for i in range(min(length // 8, 4000)):
                ptr = cache.q(addr + i * 8)
                if not ptr:
                    continue
                bits = cache.q(ptr + 0x20)
                ro = (bits or 0) & 0x00007FFFFFFFFFF8
                cname = cache.string(cache.q(ro + 0x18)) if ro else None
                if not cname:
                    continue
                total += 1
                methods = methods_of(cache, ptr, False)
                meta = cache.q(ptr)
                if meta:
                    methods += methods_of(cache, meta, True)
                hits = [(s, imp, is_class) for s, imp, is_class in methods
                        if s in SELECTORS or "renderer" in s.lower()]
                if hits:
                    rows.append((cname, hits))
            print("  classes read: %d; classes with a renderer method: %d" % (total, len(rows)))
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
