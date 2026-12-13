#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print where Core Animation decides which renderer the window server gets.

No boot. It reads a shared cache's own image table, finds QuartzCore, prints the strings that sit
in the renderer-selection code, and the code that references them (the ADRP+ADD pair that builds
each string's address), so a patch site can be picked by eye. Every list is bounded, and nothing
here can fail a run: what it cannot read, it says.
"""
import array
import glob
import os
import struct
import subprocess
import sys

MAGIC = b"dyld_v1"
HEADER_MAPPINGS = 0x10  # dyld_cache_header.mappingOffset and mappingCount
HEADER_IMAGES_TEXT = 0x88  # dyld_cache_header.imagesTextOffset and imagesTextCount
MAPPING = 32  # address u64 size u64 fileOffset u64 maxProt u32 initProt u32
IMAGE_TEXT = 32  # uuid[16] loadAddress u64 textSegmentSize u32 pathFileOffset u32
WANTED = (b"Software renderer", b"Simulating crash", b"Failed to initialize Metal",
          b"OpenGLES contexts", b"CoreAnimation: ")
INTEREST = (b"renderer", b"Renderer", b"software", b"Software")


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def mappings(b):
    off, count = u32(b, HEADER_MAPPINGS), u32(b, HEADER_MAPPINGS + 4)
    out = []
    for i in range(count):
        if off + (i + 1) * MAPPING > len(b):
            break
        addr, size, foff, maxp, initp = struct.unpack_from("<QQQII", b, off + i * MAPPING)
        out.append((addr, size, foff, initp))
    return out


def images_text(b):
    off, count = u64(b, HEADER_IMAGES_TEXT), u64(b, HEADER_IMAGES_TEXT + 8)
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


def scan_pairs(text, base):
    """(word index, target address) of every ADRP+ADD pair in `text`."""
    words = array.array("I")
    words.frombytes(text[: len(text) & ~3])
    found = []
    for i in range(len(words) - 1):
        w0 = words[i]
        if (w0 & 0x9F000000) != 0x90000000:  # ADRP
            continue
        w1 = words[i + 1]
        if (w1 & 0x7F000000) != 0x11000000:  # ADD (immediate, 64-bit)
            continue
        if (w0 & 0x1F) != ((w1 >> 5) & 0x1F) or ((w1 >> 22) & 1):
            continue
        imm = (((w0 >> 5) & 0x7FFFF) << 2) | ((w0 >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        pc = (base + i * 4) & ~0xFFF
        found.append((i, (pc + (imm << 12) + ((w1 >> 10) & 0xFFF)) & 0xFFFFFFFFFFFFFFFF))
    return found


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
    loaded, wanted = {}, []
    for cache in files:
        with open(cache, "rb") as f:
            data = f.read()
        if data[:7] != MAGIC:
            print("== %s: not a cache" % cache)
            continue
        maps = mappings(data)
        images = images_text(data)
        print("== %s (%d bytes): %d mappings, %d images" % (cache, len(data), len(maps), len(images)))
        loaded[cache] = (data, maps)
        for load, size, pathoff in images:
            name = cstr(data, pathoff)
            if "QuartzCore" in name:
                wanted.append((load, size, name))
    if not wanted:
        print("QuartzCore is in no image table: nothing to scan")
        return 0
    for load, size, name in wanted:
        print("QuartzCore: %s load %#x text %#x" % (name, load, size))
        holder = next((c for c in loaded if file_offset(loaded[c][1], load) is not None), None)
        if not holder:
            print("  its text is in none of these files")
            continue
        data, maps = loaded[holder]
        start = file_offset(maps, load)
        text = data[start:start + size]
        print("  text read from %s at file offset %#x (%d bytes)" % (holder, start, len(text)))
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
            print("  other strings that mention a renderer:")
            for s in seen[:40]:
                print("    %r" % s)
        if not strings:
            print("  no renderer strings in this image")
            continue
        pairs = scan_pairs(text, load)
        hits = {}
        for i, target in pairs:
            if target in strings:
                hits.setdefault(target, []).append(load + i * 4)
        print("  ADRP+ADD pairs: %d; strings referenced by code: %d" % (len(pairs), len(hits)))
        addrs = []
        for target in sorted(hits):
            print("    %r at %#x referenced by:" % (strings[target], target))
            for at in hits[target][:8]:
                print("      %#x" % at)
                addrs.append(at)
        if addrs and os.environ.get("CA_SCAN_IPSW", "1") != "0":
            print("  names (ipsw dyld a2s):")
            try:
                out = subprocess.run(["ipsw", "dyld", "a2s", holder] + ["%#x" % a for a in addrs[:32]],
                                     capture_output=True, text=True, timeout=600)
                print((out.stdout or out.stderr or "    (no output)").strip())
            except (OSError, subprocess.SubprocessError) as err:
                print("    ipsw unavailable: %s" % err)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
