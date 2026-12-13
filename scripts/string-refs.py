#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find the code that uses a string in a dyld shared cache, through the literals that hold it.

No boot. A string's address is rarely built by ADRP+ADD alone: the compiler puts the address in a
literal in __DATA or __const and the code loads it with ADRP+LDR. This searches every segment of
an image, in whichever subfile holds it, for 8-byte slots that hold one of the wanted strings'
addresses, then finds the ADRP+ADD and ADRP+LDR pairs that reach those slots, and prints each
candidate with the nearest pacibsp before it, which is where the enclosing function starts.

    scripts/string-refs.py CACHE "Software renderer" "Simulating crash"
"""
import array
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
SECTION_64 = 80
PACIBSP = 0xD503237F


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
    def __init__(self):
        self.maps, self.data = [], {}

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
        return [(p, foff + (addr - a)) for a, size, foff, p in self.maps if a <= addr and addr + n <= a + size]

    def read(self, addr, n):
        hits = self.locate(addr, n)
        if not hits:
            return None
        path, off = hits[0]
        return self.data[path][off:off + n]

    def bytes_of(self, addr, n):
        return self.read(addr, n)


def segments(files, load):
    head = files.read(load, 32)
    if not head:
        return []
    magic, _, _, _, ncmds, _, _, _ = struct.unpack("<IiiIIIII", head)
    if magic != 0xFEEDFACF:
        return []
    out, at = [], load + 32
    for _ in range(ncmds):
        cmd = files.read(at, 8)
        if not cmd:
            break
        what, size = struct.unpack("<II", cmd)
        if what == LC_SEGMENT_64 and size >= 72:
            seg = files.read(at, 72)
            name = seg[8:24].split(b"\0", 1)[0].decode("ascii", "replace")
            vmaddr, vmsize = struct.unpack_from("<QQ", seg, 24)
            out.append((name, vmaddr, vmsize))
        at += size
    return out


def pairs(text, base):
    words = array.array("I")
    words.frombytes(text[: len(text) & ~3])
    out = []
    for i in range(len(words) - 1):
        w0 = words[i]
        if (w0 & 0x9F000000) != 0x90000000:
            continue
        w1 = words[i + 1]
        imm = (((w0 >> 5) & 0x7FFFF) << 2) | ((w0 >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        page = ((base + i * 4) & ~0xFFF) + (imm << 12)
        rd = w0 & 0x1F
        if (w1 & 0x7F000000) == 0x11000000 and rd == ((w1 >> 5) & 0x1F) and not ((w1 >> 22) & 1):
            out.append((i, page + ((w1 >> 10) & 0xFFF), "add"))
        elif (w1 & 0xFFC00000) == 0xF9400000 and rd == ((w1 >> 5) & 0x1F):
            out.append((i, page + (((w1 >> 10) & 0xFFF) * 8), "ldr"))
    return out


def function_start(files, addr, low):
    """The nearest pacibsp at or before addr, within 4 KB, as the enclosing function's start."""
    at = addr & ~3
    for _ in range(1024):
        raw = files.read(at, 4)
        if not raw:
            return None
        if struct.unpack("<I", raw)[0] == PACIBSP:
            return at
        at -= 4
        if at < low:
            return None
    return None


def image_of(images, addr):
    for load, size, path in images:
        if load <= addr < load + size:
            return path
    return None


def extent_of(files, start, limit=2048):
    """Bytes from a function's start to its first ret, or to the next pacibsp, capped."""
    at = start + 8
    for _ in range(limit // 4):
        raw = files.read(at, 4)
        if not raw:
            return at - start
        word = struct.unpack("<I", raw)[0]
        if word == PACIBSP:
            return at - start
        if word == 0xD65F03C0:
            return at - start + 4
        at += 4
    return limit


def callees(files, start, length, images, cap=12):
    out = []
    for at in range(start, start + length, 4):
        raw = files.read(at, 4)
        if not raw:
            break
        word = struct.unpack("<I", raw)[0]
        if (word & 0xFC000000) != 0x94000000:
            continue
        imm = word & 0x03FFFFFF
        if imm & (1 << 25):
            imm -= 1 << 26
        target = at + imm * 4
        name = image_of(images, target)
        out.append((at, target, name))
        if len(out) >= cap:
            break
    return out


def vtable_class(files, slot, segs, images):
    """Walk back for an Itanium vtable header and read its type_info name, if there is one."""
    for step in range(1, 40):
        header = slot - step * 8
        info_raw = files.read(header + 8, 8)
        if not info_raw:
            break
        info = struct.unpack("<Q", info_raw)[0] & 0x0000FFFFFFFFFFFF
        if not files.locate(info, 16):
            continue
        name_ptr = files.read(info + 8, 8)
        if not name_ptr:
            continue
        name_addr = struct.unpack("<Q", name_ptr)[0] & 0x0000FFFFFFFFFFFF
        if not files.locate(name_addr, 3):
            continue
        raw = files.read(name_addr, 200)
        if not raw or not raw.startswith(b"_Z"):
            continue
        end = raw.find(b"\0")
        name = raw[:end if end > 0 else len(raw)].decode("ascii", "replace")
        return header, name
    return None, None


def report_address(files, segs, text, addr, images):
    """Everything about one address: where it lives, its bytes, and what calls it."""
    hits = files.locate(addr, 4)
    print("address %#x" % addr)
    if not hits:
        print("  not in any mapped subfile")
        return
    for path, off in hits[:4]:
        print("  in %s at file offset %#x" % (os.path.basename(path), off))
    seg = next((s for s in segs if s[1] <= addr < s[1] + s[2]), None)
    print("  segment: %s" % (("%s vmaddr %#x" % (seg[0], seg[1])) if seg else "none"))
    before = files.read(addr - 32, 32)
    after = files.read(addr, 64)
    print("  32 bytes before: %s" % (" ".join("%02x" % b for b in before) if before else "(unmapped)"))
    print("  64 bytes after : %s" % (" ".join("%02x" % b for b in after) if after else "(unmapped)"))
    if after and len(after) >= 8:
        w0, w1 = struct.unpack_from("<II", after, 0)
        shape = []
        if w0 == PACIBSP:
            shape.append("starts with pacibsp (a real function prologue)")
        if w0 == 0xD2800000:
            shape.append("starts with mov x0, #0")
        if w1 == 0xD65F03C0:
            shape.append("second word is ret")
        print("  shape: %s" % (", ".join(shape) if shape else "none of the known shapes"))
    if not text:
        return
    blob = files.bytes_of(text[0], text[1]) or b""
    words = array.array("I")
    words.frombytes(blob[: len(blob) & ~3])
    callers = []
    for i, w in enumerate(words):
        if (w & 0xFC000000) not in (0x94000000, 0x14000000):
            continue
        imm = w & 0x03FFFFFF
        if imm & (1 << 25):
            imm -= 1 << 26
        pc = text[0] + i * 4
        if pc + imm * 4 == addr:
            callers.append((pc, "bl" if (w & 0xFC000000) == 0x94000000 else "b"))
    # A C++ virtual method is called through its vtable, not a bl: a slot holding this address
    # is what a virtual dispatch reads, and its absence is evidence too.
    slots = []
    for seg, vmaddr, vmsize in segs:
        blob = files.bytes_of(vmaddr, vmsize)
        if not blob:
            continue
        words = array.array("Q")
        words.frombytes(blob[: len(blob) & ~7])
        for i, value in enumerate(words):
            if value == addr:
                slots.append((seg, vmaddr + i * 8))
    print("  slots holding this address (a vtable entry, a function pointer): %d" % len(slots))
    for seg, at in slots[:8]:
        header, mangled = vtable_class(files, at, segs, images)
        print("    %s %#x%s" % (seg, at,
                                ("  vtable header %#x type_info %s" % (header, mangled)) if mangled else ""))
        # A vtable holds a class's virtuals in order, so the method beside this one is often the
        # implementation we are looking for. Each neighbour is printed with its first instructions.
        for delta in range(-8, 9):
            where = at + delta * 8
            raw = files.read(where, 8)
            if not raw:
                continue
            target = struct.unpack("<Q", raw)[0] & 0x0000FFFFFFFFFFFF
            # Only code: a vtable also holds a type_info pointer, and its neighbours can hold
            # data. A target that lands in no image's text is not a method.
            if not files.locate(target, 4) or not image_of(images, target):
                continue
            head = files.read(target, 8)
            words = struct.unpack("<II", head) if head else (0, 0)
            mark = " <- the address" if delta == 0 else ""
            length = extent_of(files, target)
            calls = callees(files, target, min(length, 512), images)
            where = sorted({c[2] for c in calls if c[2]})
            print("      %s%+#x -> %#x %08x %08x%s  extent %d%s"
                  % ("" if delta else "", delta * 8, target, words[0], words[1], mark, length,
                     ("  calls " + ", ".join(os.path.basename(w) for w in where[:4])) if where else ""))
    print("  direct bl/b targets: %d" % len(callers))
    for pc, kind in callers[:20]:
        start = function_start(files, pc, text[0])
        print("    %s at %#x, nearest pacibsp %s"
              % (kind, pc, ("%#x (+%#x)" % (start, pc - start)) if start else "none within 4 KB"))


def main(argv):
    if len(argv) < 2:
        print('usage: string-refs.py CACHE "STRING"...   |   string-refs.py CACHE 0xADDR...')
        return 2
    path = argv[1]
    wanted = [a.encode() for a in argv[2:]] or [b"Software renderer", b"Simulating crash"]
    if not os.path.isfile(path):
        print("cache missing: %s" % path)
        return 1
    files = Files()
    for candidate in [path] + [p for p in sorted(glob.glob(path + ".*"))
                               if not p.endswith((".symbols", ".map", ".atlas", ".img4"))]:
        files.add(candidate)
    print("%d cache file(s), %d mappings" % (len(files.data), len(files.maps)))
    image = None
    for cache_path, data in files.data.items():
        for load, size, pathoff in images_text(data):
            end = data.find(b"\0", pathoff, pathoff + 512)
            if end <= pathoff:
                continue
            name = data[pathoff:end].decode("utf-8", "replace")
            if "QuartzCore" in name and not name.startswith("/usr/lib/swift"):
                image = (load, size, name, cache_path)
                break
        if image:
            break
    if not image:
        print("QuartzCore is in no image table")
        return 0
    load, size, name, cache_path = image
    images = []
    for cache_path2, data in files.data.items():
        for l, s, pathoff in images_text(data):
            end = data.find(b"\0", pathoff, pathoff + 512)
            if end > pathoff:
                images.append((l, s, data[pathoff:end].decode("utf-8", "replace")))
    segs = segments(files, load)
    print("%s (load %#x), %d segments" % (name, load, len(segs)))
    for seg, vmaddr, vmsize in segs:
        print("  %-16s %#x size %#x" % (seg, vmaddr, vmsize))
    text_seg = next(((vmaddr, vmsize) for seg, vmaddr, vmsize in segs if seg == "__TEXT"), None)
    addrs = [a for a in argv[2:] if a.lower().startswith("0x")]
    if addrs:
        for a in addrs:
            report_address(files, segs, text_seg, int(a, 16), images)
        return 0
    strings = {}
    for seg, vmaddr, vmsize in segs:
        blob = files.bytes_of(vmaddr, vmsize)
        if not blob:
            continue
        for want in wanted:
            at = blob.find(want)
            while at >= 0 and len(strings) < 64:
                strings[vmaddr + at] = want.decode("utf-8", "replace")
                at = blob.find(want, at + 1)
    print("strings found: %d" % len(strings))
    for addr in sorted(strings):
        print("  %#x %r" % (addr, strings[addr]))
    if not strings:
        return 0
    slots = {}
    for seg, vmaddr, vmsize in segs:
        blob = files.bytes_of(vmaddr, vmsize)
        if not blob:
            continue
        words = array.array("Q")
        words.frombytes(blob[: len(blob) & ~7])
        for i, value in enumerate(words):
            if value in strings:
                slots.setdefault(value, []).append((seg, vmaddr + i * 8))
    print("pointer slots holding those addresses: %d" % sum(len(v) for v in slots.values()))
    for value in sorted(slots):
        for seg, at in slots[value][:4]:
            print("  %r at %#x holds %#x" % (strings[value], at, value))
    text = next(((vmaddr, vmsize) for seg, vmaddr, vmsize in segs if seg == "__TEXT"), None)
    if not text:
        print("no __TEXT segment")
        return 0
    blob = files.bytes_of(text[0], text[1]) or b""
    print("scanning %d bytes of text for loads of those slots" % len(blob))
    found = {}
    for i, target, kind in pairs(blob, text[0]):
        for value, places in slots.items():
            if any(addr == target for _, addr in places):
                found.setdefault(value, []).append((text[0] + i * 4, kind))
    print("code that loads a slot: %d string(s)" % len(found))
    for value in sorted(found):
        print("  %r at %#x:" % (strings[value], value))
        for at, kind in found[value][:8]:
            start = function_start(files, at, text[0])
            print("    %#x (%s) nearest pacibsp: %s"
                  % (at, kind, ("%#x (+%#x)" % (start, at - start)) if start else "none within 4 KB"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
