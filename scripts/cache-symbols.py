#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find and read the cache's symbol file, if the firmware has one.

No boot. The shared cache on a release build carries no local symbols inside itself, but iOS also
ships dyld_shared_cache_arm64e.symbols beside it: a header, an nlist_64 array and a string pool.
This lists the cache's directory first, says plainly whether such a file is there, and if it is,
prints the names it holds that mention a renderer and the names around one address.

    scripts/cache-symbols.py CACHE [--near 0xADDR] [--range LO HI]
"""
import glob
import mmap
import os
import struct
import sys

MAGIC = b"dyld_v1"
H_IMAGES_TEXT = 0x88
IMAGE_TEXT = 32
HEADERS = (0, 0x4000)  # the local-symbols info sits at 0 in a plain file, at 0x4000 in a cache
NLIST64 = 16


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def images_text(data):
    off, count = u64(data, H_IMAGES_TEXT), u64(data, H_IMAGES_TEXT + 8)
    out = []
    if not count or count > 20000 or off + count * IMAGE_TEXT > len(data):
        return out
    for i in range(count):
        load, size, pathoff = struct.unpack_from("<QII", data, i * IMAGE_TEXT + off + 16)
        end = data.find(b"\0", pathoff, pathoff + 512)
        path = data[pathoff:end].decode("utf-8", "replace") if end > pathoff else ""
        out.append((load, size, path))
    return out


def parse_symbols(path):
    """(count, [(value, name)]) for a symbol file, or (None, reason)."""
    try:
        f = open(path, "rb")
        data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    except (OSError, ValueError) as err:
        return None, "cannot open: %s" % err
    for base in HEADERS:
        if base + 24 > len(data):
            continue
        nlist_off, nlist_count, strings_off, strings_size = struct.unpack_from("<IIII", data, base)
        if not nlist_count or nlist_count > 40_000_000:
            continue
        if base + nlist_off + nlist_count * NLIST64 > len(data):
            continue
        if base + strings_off + strings_size > len(data):
            continue
        out = []
        for i in range(nlist_count):
            at = base + nlist_off + i * NLIST64
            strx, _, _, _, value = struct.unpack_from("<IBBHQ", data, at)
            if strx >= strings_size:
                continue
            start = base + strings_off + strx
            end = data.find(b"\0", start, base + strings_off + strings_size)
            if end <= start:
                continue
            out.append((value, data[start:end].decode("utf-8", "replace")))
        return out, "header at %#x" % base
    return None, "no local-symbols header at %s" % (", ".join("%#x" % h for h in HEADERS),)


def main(argv):
    if len(argv) < 2:
        print("usage: cache-symbols.py CACHE [--near 0xADDR] [--range LO HI]")
        return 2
    path = argv[1]
    near = None
    lo = hi = None
    rest = argv[2:]
    i = 0
    while i < len(rest):
        if rest[i] == "--near" and i + 1 < len(rest):
            near = int(rest[i + 1], 16)
            i += 2
        elif rest[i] == "--range" and i + 2 < len(rest):
            lo, hi = int(rest[i + 1], 16), int(rest[i + 2], 16)
            i += 3
        else:
            i += 1
    if not os.path.exists(path):
        print("cache missing: %s" % path)
        return 1
    folder = os.path.dirname(path) or "."
    print("== %s" % folder)
    entries = []
    for name in sorted(os.listdir(folder)):
        full = os.path.join(folder, name)
        try:
            size = os.path.getsize(full)
        except OSError:
            continue
        entries.append((name, size))
        print("   %-44s %12d%s" % (name, size, "   <- a symbol file" if name.endswith(".symbols") else ""))
    if lo is None:
        try:
            with open(path, "rb") as f:
                head = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
            for load, size, name in images_text(head):
                if "QuartzCore.framework/QuartzCore" in name:
                    lo, hi = load, load + size
                    print("QuartzCore range from the image table: %#x - %#x" % (lo, hi))
                    break
        except (OSError, ValueError):
            pass
    candidates = [p for p in [path + ".symbols"] if os.path.isfile(p)]
    candidates += [p for p in sorted(glob.glob(os.path.join(folder, "*.symbols"))) if p not in candidates]
    if not candidates:
        print("no .symbols file in %s: this firmware carries none, and there is nothing to parse" % folder)
        return 0
    for candidate in candidates:
        print("== %s (%d bytes)" % (candidate, os.path.getsize(candidate)))
        symbols, note = parse_symbols(candidate)
        if symbols is None:
            print("   %s" % note)
            continue
        print("   %d symbols (%s)" % (len(symbols), note))
        if lo is not None:
            inside = [(v, n) for v, n in symbols if lo <= v < hi]
            print("   symbols inside QuartzCore's range: %d" % len(inside))
            named = [(v, n) for v, n in inside if "renderer" in n.lower()]
            print("   of those, names that mention a renderer: %d" % len(named))
            for value, name in sorted(named)[:200]:
                print("     %#x %s" % (value, name))
            near_hits = [(v, n) for v, n in inside if near is not None and abs(v - near) <= 0x400]
            if near is not None:
                print("   symbols within 0x400 of %#x: %d" % (near, len(near_hits)))
                for value, name in sorted(near_hits)[:80]:
                    print("     %#x %+d %s" % (value, value - near, name))
        if near is not None and lo is None:
            for value, name in sorted((v, n) for v, n in symbols if abs(v - near) <= 0x400)[:80]:
                print("     %#x %+d %s" % (value, value - near, name))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
