#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print where Core Animation decides which renderer the window server gets, on iOS 16.

No boot. Two halves, both bounded, and neither can fail a run:

  * the strings that sit in the renderer-selection code, and the code that references them:
    ADRP+ADD pairs, ADRP+LDR pairs and pointers in a literal pool or __const;
  * the cache's own local symbols whose names mention a renderer or the window server, with
    each function's first instructions, so a stub that returns zero is visible next to a real
    software renderer.

Each image is read once, whatever the number of subcaches.
"""
import array
import glob
import os
import struct
import subprocess
import sys

MAGIC = b"dyld_v1"
H_MAPPINGS = 0x10
H_LOCAL_SYMBOLS = 0x48
H_IMAGES_TEXT = 0x88
MAPPING = 32
IMAGE_TEXT = 32
NLIST64 = 16
WANTED = (b"Software renderer", b"Simulating crash", b"Failed to initialize Metal",
          b"OpenGLES contexts", b"CoreAnimation: ")
INTEREST = (b"renderer", b"Renderer", b"software", b"Software")
NAMES = ("renderer", "Renderer", "WindowServer", "Accel", "sw_renderer")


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


def cstr(b, off, limit=400):
    if off < 0 or off >= len(b):
        return ""
    end = b.find(b"\0", off, min(len(b), off + limit))
    return b[off:end].decode("utf-8", "replace") if end > off else ""


def file_offset(maps, addr):
    for a, size, foff, _ in maps:
        if a <= addr < a + size:
            return foff + (addr - a)
    return None


def cache_files(main):
    out = [main]
    for path in sorted(glob.glob(main + ".*")):
        if path.endswith((".symbols", ".map", ".atlas", ".img4")):
            continue
        try:
            with open(path, "rb") as f:
                if f.read(7) != MAGIC:
                    continue
        except OSError:
            continue
        out.append(path)
    return out


def local_symbols(data, base=0, size=0):
    """(address, name) of the local symbols in `data` at `base` (in-cache blob, or a .symbols)."""
    if not size:
        off, size = u64(data, H_LOCAL_SYMBOLS), u64(data, H_LOCAL_SYMBOLS + 8)
        if not off or not size or off + size > len(data):
            return []
        base = off
    if base + size > len(data):
        return []
    blob = data[base:base + size]
    try:
        nlist_off, nlist_count, strings_off, strings_size, _, _ = struct.unpack_from("<6I", blob, 0)
    except struct.error:
        return []
    if nlist_off + nlist_count * NLIST64 > len(blob) or strings_off + strings_size > len(blob):
        return []
    out = []
    for i in range(nlist_count):
        base = nlist_off + i * NLIST64
        strx, _, _, _, value = struct.unpack_from("<IBBHQ", blob, base)
        if strx >= strings_size:
            continue
        end = blob.find(b"\0", strings_off + strx, strings_off + strings_size)
        if end <= strings_off + strx:
            continue
        out.append((value, blob[strings_off + strx:end].decode("utf-8", "replace")))
    return out


def scan_pairs(text, base):
    """(word index, target) for every ADRP+ADD and ADRP+LDR pair in text."""
    words = array.array("I")
    words.frombytes(text[: len(text) & ~3])
    out = []
    for i in range(len(words) - 1):
        w0 = words[i]
        if (w0 & 0x9F000000) != 0x90000000:  # ADRP
            continue
        w1 = words[i + 1]
        imm = (((w0 >> 5) & 0x7FFFF) << 2) | ((w0 >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        page = (base + i * 4) & ~0xFFF
        page += imm << 12
        rd = w0 & 0x1F
        if (w1 & 0x7F000000) == 0x11000000 and rd == ((w1 >> 5) & 0x1F) and not ((w1 >> 22) & 1):
            out.append((i, page + ((w1 >> 10) & 0xFFF), "add"))
        elif (w1 & 0xFFC00000) == 0xF9400000 and rd == ((w1 >> 5) & 0x1F):  # LDR x, [x, #imm]
            out.append((i, page + (((w1 >> 10) & 0xFFF) * 8), "ldr"))
    return out


def pointer_slots(text, base, targets):
    """Addresses inside text that hold one of `targets` as a 64-bit pointer."""
    words = array.array("Q")
    words.frombytes(text[: len(text) & ~7])
    out = {}
    for i, value in enumerate(words):
        if value in targets:
            out.setdefault(value, []).append(base + i * 8)
    return out


def main(argv):
    if len(argv) < 2:
        print("usage: ca-scan.py CACHE")
        return 2
    path = argv[1]
    if not os.path.isfile(path):
        print("cache missing: %s" % path)
        return 1
    files = cache_files(path)
    print("%d cache file(s) beside %s" % (len(files), path))
    loaded, quartz, symbols = {}, [], []
    for cache in files:
        with open(cache, "rb") as f:
            data = f.read()
        if data[:7] != MAGIC:
            continue
        loaded[cache] = (data, mappings(data))
        for load, size, pathoff in images_text(data):
            name = cstr(data, pathoff)
            if "QuartzCore" in name and all(load != other[0] for other in quartz):
                quartz.append((load, size, name, cache))
        symbols.extend(local_symbols(data))
        # Release caches carry no in-cache symbol table; the sidecar next to them does, and its
        # blob starts at 0x4000 with the same six fields (this is how 27's symbols were read).
        sidecar = cache + ".symbols"
        if os.path.isfile(sidecar):
            with open(sidecar, "rb") as f:
                side = f.read()
            found = local_symbols(side, base=0x4000, size=max(0, len(side) - 0x4000))
            print("%s: %d local symbols" % (os.path.basename(sidecar), len(found)))
            symbols.extend(found)
    print("%d local symbols in the cache's own blobs" % len(symbols))
    for load, size, name, cache in quartz:
        print("QuartzCore: %s load %#x text %#x (table in %s)" % (name, load, size, os.path.basename(cache)))
    if not quartz:
        print("QuartzCore is in no image table: nothing to scan")
        return 0

    # 1. the strings, and the code that references them
    for load, size, name, cache in quartz:
        holder = next((c for c in loaded if file_offset(loaded[c][1], load) is not None), None)
        if not holder:
            print("  its text is in none of these files")
            continue
        data, maps = loaded[holder]
        start = file_offset(maps, load)
        text = data[start:start + size]
        print("== text read from %s at %#x (%d bytes)" % (os.path.basename(holder), start, len(text)))
        strings = {}
        for want in WANTED:
            at = text.find(want)
            while at >= 0 and len(strings) < 64:
                strings[load + at] = want.decode("utf-8", "replace")
                at = text.find(want, at + 1)
        print("  strings of interest: %d" % len(strings))
        for addr in sorted(strings):
            print("    %#x %r" % (addr, strings[addr]))
        seen = []
        for want in INTEREST:
            at = text.find(want)
            while at >= 0 and len(seen) < 40:
                end = text.find(b"\0", at, at + 120)
                if end > at:
                    try:
                        s = text[at:end].decode("ascii")
                    except UnicodeDecodeError:
                        s = ""
                    if len(s) >= 6 and s not in seen:
                        seen.append(s)
                at = text.find(want, at + 1)
        if seen:
            print("  strings that mention a renderer:")
            for s in seen[:40]:
                print("    %r" % s)
        if not strings:
            continue
        slots = pointer_slots(text, load, set(strings))
        pairs = scan_pairs(text, load)
        print("  ADRP+ADD/ADRP+LDR pairs: %d; pointer slots for these strings: %d"
              % (len(pairs), sum(len(v) for v in slots.values())))
        direct, indirect = {}, {}
        for i, target, kind in pairs:
            if target in strings:
                direct.setdefault(target, []).append((load + i * 4, kind))
            for value, addrs in slots.items():
                if target in addrs:
                    indirect.setdefault(value, []).append((load + i * 4, kind))
        for target in sorted(strings):
            print("    %r at %#x:" % (strings[target], target))
            for at, kind in direct.get(target, [])[:8]:
                print("      direct  %#x (%s)" % (at, kind))
            for at, kind in indirect.get(target, [])[:8]:
                print("      via slot %#x: %#x (%s)" % (slots[target][0], at, kind))
            if target not in direct and target not in indirect:
                print("      no reference found in this image")

    # 2. the symbols, with the first instructions of each function
    holder = next((c for c in loaded if file_offset(loaded[c][1], quartz[0][0]) is not None), None)
    if not holder or not symbols:
        print("== no symbols to name the renderer with")
        return 0
    data, maps = loaded[holder]
    load, size = quartz[0][0], quartz[0][1]
    start = file_offset(maps, load)
    text = data[start:start + size]
    named = [(a, n) for a, n in symbols if load <= a < load + size
             and any(k in n for k in NAMES)]
    named.sort()
    print("== QuartzCore symbols that mention a renderer or the window server: %d" % len(named))
    for addr, name in named[:400]:
        at = addr - load
        head = struct.unpack_from("<II", text, at) if at + 8 <= len(text) else (0, 0)
        stub = " STUB(returns 0)" if head == (0xD2800000, 0xD65F03C0) else ""
        print("  %#x %-90s %08x %08x%s" % (addr, name, head[0], head[1], stub))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
