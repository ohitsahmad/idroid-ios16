#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print the Objective-C methods that choose Core Animation's renderer on iOS 16.

No boot. The cache's symbol table is stripped on 16, but the Objective-C metadata is not: this
reads the image's own __objc_classlist and method lists and prints every method whose selector
names a renderer, with the class it belongs to, the IMP, and the IMP's first instructions, so a
stub that returns zero is visible next to the software renderer it should have been.

A split cache puts an image's __TEXT in one subfile and its __DATA in another, at addresses far
apart, so every read here goes through one index built from every subfile's own mappings, and
the file that holds an address is the file that is read. Pointers are chained fixups on 16, so
they are decoded through the image's own LC_DYLD_CHAINED_FIXUPS table before they are followed.

Classes that have both a renderer method and a sw_renderer method come first: they are the pair
the iOS 27 patch joins. When a byte cannot be read, the candidate files and offsets are printed
rather than a zero.
"""
import glob
import mmap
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
FORMAT_OFFSET = (6, 9, 12)


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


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


class Files:
    """Every cache subfile, indexed by the address ranges its own header declares."""

    def __init__(self):
        self.maps = []  # (addr, size, fileoff, path)
        self.data = {}

    def add(self, path):
        try:
            f = open(path, "rb")
            data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        except (OSError, ValueError):
            return False
        if data[:7] != MAGIC:
            return False
        self.data[path] = data
        for addr, size, foff, _ in mappings(data):
            self.maps.append((addr, size, foff, path))
        return True

    def locate(self, addr, n=1):
        out = []
        for a, size, foff, path in self.maps:
            if a <= addr and addr + n <= a + size:
                out.append((path, foff + (addr - a)))
        return out

    def read(self, addr, n):
        hits = self.locate(addr, n)
        if not hits:
            return None
        path, off = hits[0]
        return self.data[path][off:off + n]

    def path_of(self, addr):
        hits = self.locate(addr)
        return hits[0][0] if hits else None


class Image:
    def __init__(self, files, load, name):
        self.files, self.load, self.name = files, load, name
        self.fixups, self.format, self.note = {}, 0, "none"

    def read(self, addr, n):
        return self.files.read(addr, n)

    def q(self, addr):
        raw = self.read(addr, 8)
        return struct.unpack("<Q", raw)[0] if raw else None

    def string(self, addr, limit=256):
        if addr is None:
            return None
        hits = self.files.locate(addr)
        if not hits:
            return None
        path, off = hits[0]
        data = self.files.data[path]
        end = data.find(b"\0", off, off + limit)
        if end < 0:
            return None
        try:
            return data[off:end].decode("utf-8")
        except UnicodeDecodeError:
            return None

    def decode(self, raw):
        if not raw:
            return None
        if self.format in (1, 9, 12):
            if raw >> 63:  # authenticated rebase: the target is the low 32 bits
                target = raw & 0xFFFFFFFF
                return self.load + target if self.format in FORMAT_OFFSET else target
            target = raw & 0x7FFFFFFFFFF
            return self.load + target if self.format in FORMAT_OFFSET else target
        if self.format in (2, 6):
            if raw >> 63:
                return None
            target = raw & 0xFFFFFFFFF
            return self.load + target if self.format == 6 else target
        return None

    def pointer(self, addr):
        if addr in self.fixups:
            return self.fixups[addr]
        raw = self.read(addr, 8)
        if not raw:
            return None
        value = struct.unpack("<Q", raw)[0]
        if self.files.locate(value):
            return value
        decoded = self.decode(value)
        return decoded if decoded and self.files.locate(decoded) else None

    def commands(self):
        head = self.read(self.load, 32)
        if not head:
            return []
        magic, _, _, _, ncmds, _, _, _ = struct.unpack("<IiiIIIII", head)
        if magic != 0xFEEDFACF:
            return []
        out, at = [], self.load + 32
        for _ in range(ncmds):
            cmd = self.read(at, 8)
            if not cmd:
                break
            what, size = struct.unpack("<II", cmd)
            out.append((what, at, size))
            at += size
        return out

    def sections(self):
        out = {}
        for what, at, size in self.commands():
            if what != LC_SEGMENT_64 or size < 72:
                continue
            seg = self.read(at, 72)
            segname = seg[8:24].split(b"\0", 1)[0].decode("ascii", "replace")
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from("<QQQQ", seg, 24)
            nsects = struct.unpack_from("<I", seg, 64)[0]
            for i in range(nsects):
                sec = self.read(at + 72 + i * SECTION_64, SECTION_64)
                if not sec:
                    break
                name = sec[0:16].split(b"\0", 1)[0].decode("ascii", "replace")
                addr, length = struct.unpack_from("<QQ", sec, 32)
                out.setdefault(name, []).append((addr, length, segname, vmaddr, vmsize, fileoff, filesize))
        return out

    def chained(self):
        cmd = next((c for c in self.commands() if c[0] == LC_DYLD_CHAINED_FIXUPS), None)
        if not cmd:
            self.note = "no LC_DYLD_CHAINED_FIXUPS"
            return
        head = self.read(cmd[1], 16)
        if not head:
            self.note = "the fixups command itself is unreadable"
            return
        dataoff, datasize = struct.unpack_from("<II", head, 8)
        owner = self.files.path_of(self.load)
        if owner is None or dataoff + datasize > len(self.files.data[owner]):
            self.note = "the fixups blob is outside the file that holds the header"
            return
        data = self.files.data[owner]
        starts = dataoff + u32(data, dataoff + 4)
        seg_count = u32(data, starts)
        decoded = 0
        for i in range(min(seg_count, 64)):
            seg_off = u32(data, starts + 4 + 4 * i)
            if not seg_off:
                continue
            info = starts + seg_off
            page_size, pointer_format = u16(data, info + 4), u16(data, info + 6)
            seg_vmoff = u64(data, info + 8)
            page_count = u16(data, info + 20)
            self.format = pointer_format
            for page in range(page_count):
                start = u16(data, info + 22 + 2 * page)
                if start == 0xFFFF:
                    continue
                at = start & 0x7FFF
                while at != 0xFFFF:
                    loc = self.load + seg_vmoff + page * page_size + at
                    raw = self.read(loc, 8)
                    if not raw:
                        break
                    value = struct.unpack("<Q", raw)[0]
                    if not (value >> 62) & 1:
                        target = self.decode(value)
                        if target is not None:
                            self.fixups[loc] = target
                            decoded += 1
                    nxt = (value >> 51) & (0xFFFFFF if self.format == 12 else 0x7FF)
                    if not nxt:
                        break
                    at += nxt * 4
        self.note = "format %d, %d chained pointers decoded" % (self.format, decoded)


def image_segments(image):
    out = []
    for what, at, size in image.commands():
        if what != 0x19 or size < 72:
            continue
        seg = image.read(at, 72)
        if not seg:
            continue
        name = seg[8:24].split(b"\0", 1)[0].decode("ascii", "replace")
        vmaddr, vmsize = struct.unpack_from("<QQ", seg, 24)
        out.append((name, vmaddr, vmsize))
    return out


def method_list(image, addr, is_class, who=""):
    """Every entry, unresolved ones included: a count with no names is not evidence."""
    head = image.read(addr, 8)
    if not head:
        return [], {"list": addr, "error": "unreadable head"}
    entsize_flags, count = struct.unpack("<II", head)
    relative = bool(entsize_flags & 0x80000000)
    step = entsize_flags & 0xFFFC
    info = {"list": addr, "entsize_flags": entsize_flags, "count": count, "relative": relative, "step": step}
    if count > 5000 or step < 12:
        info["error"] = "count or entsize out of range"
        return [], info
    # 0x40000000 marks a list whose entries name a SEL slot rather than the string itself: the
    # entry's nameOffset reaches a pointer, and the selector string is behind that pointer.
    indirect = bool(entsize_flags & 0x40000000)
    info["indirect"] = indirect
    lo, hi = getattr(image, "methname", (0, 0))
    out = []
    for i in range(count):
        at = addr + 8 + i * step
        if relative:
            raw = image.read(at, 12)
            if not raw:
                break
            name_off, _, imp_off = struct.unpack("<iii", raw)
            name_addr = at + name_off
            if indirect:
                slot = image.pointer(name_addr)
                name = image.string(slot) if slot else None
                if not name:
                    name = image.string(name_addr)
            else:
                name = image.string(name_addr)
            if name is not None and lo and not (lo <= (name_addr if not indirect else (slot or 0)) < hi):
                name = None  # not a selector in __objc_methname: say so rather than print junk
            # The IMP offset is relative to the entry, but a list in a shared cache may carry an
            # offset from the image base; take whichever lands in a mapped range.
            imp = None
            for candidate in (at + 8 + imp_off, image.load + imp_off, imp_off):
                if candidate and image.files.locate(candidate):
                    imp = candidate
                    break
        else:
            name_addr = image.pointer(at)
            imp = image.pointer(at + 16)
            name = image.string(name_addr) if name_addr else None
        if name is not None and not name.replace(":", "").replace("_", "").isalnum():
            name = None  # a plausible count with implausible names is not evidence
        out.append((name, imp, is_class, name_addr, at))
    return out, info


def ro_of(image, class_addr):
    bits = image.pointer(class_addr + 0x20)
    if not bits:
        return None, None
    return bits, bits & 0x00007FFFFFFFFFF8


def describe_ro(image, ro):
    raw = image.read(ro, 0x48) if ro else None
    if not raw:
        return "unreadable"
    flags, start, size, reserved = struct.unpack_from("<IIII", raw, 0)
    name = image.pointer(ro + 0x18)
    methods = image.pointer(ro + 0x20)
    return ("flags %#x instanceStart %d instanceSize %d name %#x baseMethods %#x"
            % (flags, start, size, name or 0, methods or 0))


def methods_of(image, class_addr, is_class, who=""):
    bits, ro = ro_of(image, class_addr)
    if not ro:
        return [], [{"list": 0, "error": "no class_ro_t"}]
    list_addr = image.pointer(ro + 0x20)
    if not list_addr:
        return [], [{"list": 0, "error": "no baseMethods"}]
    methods, info = method_list(image, list_addr, is_class, who)
    return methods, [info]


def hexdump(files, addr, n):
    raw = files.read(addr, n)
    return " ".join("%02x" % b for b in raw) if raw else "(unreadable)"


def main(argv):
    if len(argv) < 2:
        print("usage: objc-renderer.py CACHE")
        return 2
    path = argv[1]
    if not os.path.isfile(path):
        print("cache missing: %s" % path)
        return 1
    files = Files()
    for candidate in [path] + [p for p in sorted(glob.glob(path + ".*"))
                               if not p.endswith((".symbols", ".map", ".atlas", ".img4"))]:
        files.add(candidate)
    print("%d cache file(s) indexed, %d mappings" % (len(files.data), len(files.maps)))
    seen = set()
    for cache_path, data in list(files.data.items()):
        for load, size, pathoff in images_text(data):
            end = data.find(b"\0", pathoff, pathoff + 512)
            if end <= pathoff:
                continue
            try:
                name = data[pathoff:end].decode("utf-8")
            except UnicodeDecodeError:
                continue
            if "QuartzCore" not in name or name in seen:
                continue
            seen.add(name)
            image = Image(files, load, name)
            print("== %s (load %#x, header in %s)" % (name, load, os.path.basename(cache_path)))
            image.chained()
            print("  chained fixups: %s" % image.note)
            secs = image.sections()
            if not secs:
                print("  no Mach-O header at the load address: metadata not reachable")
                continue
            print("  sections: %d" % len(secs))
            meth = secs.get("__objc_methname", [])
            if meth:
                addr, length = meth[0][0], meth[0][1]
                image.methname = (addr, addr + length)
                blob = files.read(addr, min(length, 1 << 20)) or b""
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
                else:
                    print("  __objc_methname at %#x: %d bytes, none of the renderer names"
                          % (addr, len(blob)))
            classlists = secs.get("__objc_classlist", [])
            if not classlists:
                print("  no __objc_classlist: the class list is not in this image")
                continue
            print("  __objc_classlist sections: %d" % len(classlists))
            rows, names, decoded, skipped, no_methods = [], [], 0, 0, []
            detail = []
            watched = ("CARenderer", "CAWindowServer", "CAWindowServerDisplay")
            for addr, length, segname, vmaddr, vmsize, fileoff, filesize in classlists:
                slots = min(length // 8, 6000)
                holders = files.locate(addr, 16)
                print("    %#x: %d slots, segment %s (vmaddr %#x size %#x, fileoff %#x size %#x), in %s"
                      % (addr, slots, segname, vmaddr, vmsize, fileoff, filesize,
                         ", ".join("%s+%#x" % (os.path.basename(p), o) for p, o in holders) or "no file"))
                print("    first 16 bytes: %s" % hexdump(files, addr, 16))
                for i in range(slots):
                    ptr = image.pointer(addr + i * 8)
                    if not ptr or not files.locate(ptr):
                        skipped += 1
                        continue
                    bits, ro = ro_of(image, ptr)
                    cname = image.string(image.pointer(ro + 0x18)) if ro else None
                    if not cname:
                        skipped += 1
                        continue
                    decoded += 1
                    methods, infos = methods_of(image, ptr, False)
                    meta = image.pointer(ptr)
                    meta_ro = None
                    if meta and files.locate(meta):
                        meta_bits, meta_ro = ro_of(image, meta)
                        more, meta_infos = methods_of(image, meta, True)
                        methods += more
                        infos += meta_infos
                    hits = [(s, imp, is_class) for s, imp, is_class, _, _ in methods
                            if s and (s in SELECTORS or "renderer" in s.lower())]
                    names.append((cname, len(methods), len(hits)))
                    if not methods:
                        no_methods.append(cname)
                    if hits:
                        rows.append((cname, hits))
                    detail.append((cname, ptr, bits, ro, meta, meta_ro, methods, infos))
            print("  classlist slots decoded: %d; skipped: %d; classes with a renderer method: %d"
                  % (decoded, skipped, len(rows)))
            renderer_named = [n for n, _, _ in names if "renderer" in n.lower()]
            print("  classes whose name mentions a renderer: %s"
                  % (", ".join(renderer_named) if renderer_named else "none"))
            print("  classes whose method list read as empty: %d%s"
                  % (len(no_methods), (" (" + ", ".join(no_methods[:12]) + ")") if no_methods else ""))
            print("  every class read, with its selectors (%d shown per class):" % 12)
            for cname, ptr, bits, ro, meta, meta_ro, methods, infos in detail[:400]:
                print("    %s  (%d methods)" % (cname, len(methods)))
                for name, imp, is_class, name_addr, at in methods[:12]:
                    if name:
                        print("      %s%s" % ("+" if is_class else "-", name))
                    else:
                        print("      ? unresolved selector: selref %#x, bytes %s"
                              % (name_addr or 0, hexdump(files, at, 12)))
                if len(methods) > 12:
                    print("      ... %d more" % (len(methods) - 12))
            print("  the classes that choose a renderer, in full:")
            for cname, ptr, bits, ro, meta, meta_ro, methods, infos in detail:
                if cname not in watched:
                    continue
                print("    class %s at %#x" % (cname, ptr))
                print("      bits %#x -> class_ro_t %#x: %s" % (bits or 0, ro or 0, describe_ro(image, ro)))
                if meta_ro:
                    print("      metaclass %#x -> class_ro_t %#x: %s"
                          % (meta, meta_ro, describe_ro(image, meta_ro)))
                else:
                    print("      metaclass %#x: no class_ro_t" % (meta or 0))
                for info in infos:
                    span = info.get("count", 0) * info.get("step", 0)
                    room = None
                    if info.get("list"):
                        for seg, vmaddr, vmsize in image_segments(image):
                            if vmaddr <= info["list"] < vmaddr + vmsize:
                                room = vmaddr + vmsize - info["list"]
                                break
                    print("      method list %#x: entsize_flags %#x (relative %s, indirect %s, step %d), count %d"
                          % (info.get("list", 0), info.get("entsize_flags", 0),
                             info.get("relative", False), info.get("indirect", False),
                             info.get("step", 0), info.get("count", 0)))
                    if room is not None:
                        print("        needs %#x bytes, %#x remain in its segment%s"
                              % (8 + span, room, "  COUNT LOOKS WRONG" if 8 + span > room else ""))
                    if info.get("error"):
                        print("        %s" % info["error"])
                for name, imp, is_class, name_addr, at in methods:
                    if name:
                        head = image.read(imp, 8) if imp else None
                        words = struct.unpack("<II", head) if head else (0, 0)
                        stub = " STUB(returns 0)" if words == (0xD2800000, 0xD65F03C0) else ""
                        print("      %s%s IMP %#x %08x %08x%s"
                              % ("+" if is_class else "-", name, imp or 0, words[0], words[1], stub))
                    else:
                        print("      ? unresolved selector: selref %#x, bytes %s"
                              % (name_addr or 0, hexdump(files, at, 12)))
            if not decoded:
                print("  first slot raw: %s" % hexdump(files, addr, 8))
                first = image.pointer(addr)
                if first and files.locate(first):
                    print("  that class: %s" % hexdump(files, first, 0x28))
                    bits = image.pointer(first + 0x20)
                    ro = (bits or 0) & 0x00007FFFFFFFFFF8
                    print("  its bits %#x -> class_ro_t %#x: %s"
                          % (bits or 0, ro, hexdump(files, ro, 0x48)))

            def rank(row):
                sels = {s for s, _, _ in row[1]}
                both = any("sw_renderer" in s for s in sels) and any("sw_renderer" not in s for s in sels)
                return (0 if both else 1, 0 if any("renderer" in s for s in sels) else 1, row[0])

            for cname, hits in sorted(rows, key=rank)[:60]:
                print("  class %s" % cname)
                for sel, imp, is_class in hits[:8]:
                    head = image.read(imp, 8) if imp else None
                    words = struct.unpack("<II", head) if head else (0, 0)
                    stub = " STUB(returns 0)" if words == (0xD2800000, 0xD65F03C0) else ""
                    print("    %s%s IMP %#x %08x %08x%s"
                          % ("+" if is_class else "-", sel, imp or 0, words[0], words[1], stub))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
