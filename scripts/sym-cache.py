#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

# Maps guest addresses to the shared cache image that contains them, without the ipsw tool:
# the cache header carries the image table (dyld_cache_image_text_info), and every entry names
# a load address, a text size and a path. The offset inside the image is printed too, so an
# address is comparable across boots even when no name is available.
#
#   scripts/sym-cache.py CACHE ADDR...
#   scripts/sym-cache.py --selftest

import struct
import sys

IMAGE_TEXT_FIELDS = 0x88  # dyld_cache_header.imagesTextOffset and imagesTextCount
IMAGE_INFO = 32  # uuid[16] loadAddress u64 textSegmentSize u32 pathFileOffset u32


def images(path):
    with open(path, "rb") as f:
        head = f.read(0x100)
        if len(head) < IMAGE_TEXT_FIELDS + 16 or not head.startswith(b"dyld_v1"):
            raise ValueError("not a dyld shared cache")
        text_off, text_count = struct.unpack_from("<QQ", head, IMAGE_TEXT_FIELDS)
        if not text_off or not text_count or text_count > 20000:
            raise ValueError("no image table")
        f.seek(text_off)
        raw = f.read(text_count * IMAGE_INFO)
        if len(raw) < text_count * IMAGE_INFO:
            raise ValueError("image table short")
        out = []
        for i in range(text_count):
            load, size, path_off = struct.unpack_from("<QII", raw, i * IMAGE_INFO + 16)
            f.seek(path_off)
            name = f.read(512).split(b"\0", 1)[0].decode("utf-8", "replace")
            out.append((load, size, name))
        out.sort()
        return out


def resolve(table, addr):
    for load, size, name in table:
        if load <= addr < load + size:
            return "%s+0x%x" % (name, addr - load)
    return None


def selftest():
    # A cache with two images, written the way the real one is laid out, so the parse and the
    # lookup are proven before a boot depends on them.
    import tempfile
    path = tempfile.mktemp()
    names = [b"/usr/lib/libsystem_kernel.dylib\0", b"/System/Library/Frameworks/UIKit.framework/UIKit\0"]
    hdr = bytearray(0x100)
    hdr[0:16] = b"dyld_v1  arm64e\0"
    text_off = 0x100
    path_base = text_off + IMAGE_INFO * len(names)
    blob = bytearray()
    at = path_base
    for i, (load, size) in enumerate([(0x180000000, 0x1000), (0x1c0000000, 0x8000)]):
        blob += bytes([i]) * 16 + struct.pack("<QII", load, size, at)
        at += len(names[i])
    hdr[0x58:0x68] = bytes.fromhex("27d5ae9924ff3d2fa638299d9d9e7865")  # cache UUID
    struct.pack_into("<QQ", hdr, 0x88, text_off, len(names))
    with open(path, "wb") as f:
        f.write(bytes(hdr) + bytes(blob))
        for n in names:
            f.write(n)
    t = images(path)
    assert resolve(t, 0x180000040) == "/usr/lib/libsystem_kernel.dylib+0x40", resolve(t, 0x180000040)
    assert resolve(t, 0x1c0001234) == "/System/Library/Frameworks/UIKit.framework/UIKit+0x1234"
    assert resolve(t, 0x200000000) is None
    print("selftest: 2 images parsed, addresses resolve to image+offset")


def main(argv):
    if len(argv) == 2 and argv[1] == "--selftest":
        selftest()
        return 0
    if len(argv) < 3:
        print("usage: sym-cache.py CACHE ADDR...", file=sys.stderr)
        return 2
    try:
        table = images(argv[1])
    except Exception as e:  # any failure prints the address, never fails the boot
        print("cache unreadable (%s): raw addresses only" % e)
        for a in argv[2:]:
            print(a)
        return 0
    print("%d images in the cache" % len(table))
    for a in argv[2:]:
        try:
            addr = int(a, 16)
        except ValueError:
            print(a)
            continue
        print("%s %s" % (a, resolve(table, addr) or "not in the cache"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
