# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy"]
# ///
"""Prepare a dyld shared cache for a native-execution host that maps it itself.

The XNU personality maps the cache at its unslid base (slide 0) and runs arm64e code with
the pointer-authentication keys off, so a signed pointer is the plain pointer. This tool
does once, offline, what the kernel and dyld would do at every boot:

- applies slide info v5 with slide 0: every chained rebase becomes the raw pointer
  (regular: value_add + offset | high8 << 56; auth: value_add + offset, no signature);
- rewrites `mrs xN, tpidrro_el0` to `mov xN, x18` in executable mappings (Linux keeps
  TPIDRRO_EL0 at zero; the runtime keeps the guest's thread pointer in x18, which
  Apple's ABI leaves to the platform).

The output directory gets APFS clones of the cache files (`cp -c`), patched in place, so
only changed blocks take space. A manifest records inputs, outputs and counts.

usage: uv run fw/cache_apply.py CACHE_DIR OUT_DIR
       uv run fw/cache_apply.py --patch-only OUT_DIR   (code patches only, in place)
"""
import hashlib
import json
import mmap
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

PAGE_ATTR_NO_REBASE = 0xFFFF
MRS_TPIDRRO_MASK, MRS_TPIDRRO = 0xFFFFFFE0, 0xD53BD060
MOV_FROM_X18 = 0xAA1203E0  # orr xN, xzr, x18


def header_slide_mappings(buf):
    off, count = struct.unpack_from("<II", buf, 0x138)
    if off == 0 or count == 0:
        return []
    out = []
    for i in range(count):
        addr, size, foff, sfoff, sfsize, flags, maxp, initp = struct.unpack_from(
            "<QQQQQQII", buf, off + i * 56)
        out.append(dict(addr=addr, size=size, foff=foff, sfoff=sfoff, sfsize=sfsize,
                        flags=flags, maxp=maxp, initp=initp))
    return out


def header_mappings(buf):
    off, count = struct.unpack_from("<II", buf, 0x10)
    return [dict(zip(("addr", "size", "foff", "maxp", "initp"),
                     struct.unpack_from("<QQQII", buf, off + i * 32))) for i in range(count)]


def apply_slide_v5(buf, m) -> int:
    version, page_size, count = struct.unpack_from("<III", buf, m["sfoff"])
    if version != 5:
        raise SystemExit(f"slide info v{version} not handled (mapping at {m['addr']:#x})")
    (value_add,) = struct.unpack_from("<Q", buf, m["sfoff"] + 16)
    starts = struct.unpack_from(f"<{count}H", buf, m["sfoff"] + 24)
    fixed = 0
    for page, start in enumerate(starts):
        if start == PAGE_ATTR_NO_REBASE:
            continue
        loc = m["foff"] + page * page_size + start
        while True:
            (raw,) = struct.unpack_from("<Q", buf, loc)
            offset = raw & ((1 << 34) - 1)
            nxt = (raw >> 52) & 0x7FF
            if raw >> 63:  # auth: no signature with the keys off
                value = value_add + offset
            else:
                high8 = (raw >> 34) & 0xFF
                value = (value_add + offset) | (high8 << 56)
            struct.pack_into("<Q", buf, loc, value)
            fixed += 1
            if nxt == 0:
                break
            loc += nxt * 8
    return fixed


def rewrite_tpidrro(buf, m) -> int:
    words = np.frombuffer(buf, dtype="<u4", count=m["size"] // 4, offset=m["foff"])
    hits = np.nonzero((words & MRS_TPIDRRO_MASK) == MRS_TPIDRRO)[0]
    if hits.size:
        w = np.ndarray(shape=words.shape, dtype="<u4", buffer=buf, offset=m["foff"])
        w[hits] = MOV_FROM_X18 | (w[hits] & 0x1F)
    return int(hits.size)


# Code patches, by unslid address: (address, expected words, new words, why).
def _b(frm, to):
    return 0x14000000 | (((to - frm) >> 2) & 0x3FFFFFF)


CODE_PATCHES = [
    # QuartzCore: no Metal device exists, so the window server composites in software.
    # CA::WindowServer::AccelServer::renderer() becomes a jump to Server::sw_renderer()
    # (the CPU renderer every server carries); render_update/render_surface take whatever
    # renderer() returns.
    (0x184301BB4, [0xD503237F], [_b(0x184301BB4, 0x1846713D8)], "AccelServer::renderer -> sw_renderer"),
    # CAMetalContextCreate() waits 30 s for an IOAcceleratorES service: return NULL at once.
    (0x1846BA540, None, [0xD2800000, 0xD65F03C0], "CAMetalContextCreate -> NULL"),
]


def apply_code_patches(buf) -> int:
    done = 0
    for addr, expect, new, _why in CODE_PATCHES:
        for m in header_mappings(buf):
            if m["addr"] <= addr < m["addr"] + m["size"]:
                off = m["foff"] + addr - m["addr"]
                have = list(struct.unpack_from(f"<{len(new)}I", buf, off))
                if have == new:
                    done += 1
                    break
                if expect and have[:len(expect)] != expect:
                    raise SystemExit(f"patch at {addr:#x}: found {have[0]:#x}, not {expect[0]:#x}")
                struct.pack_into(f"<{len(new)}I", buf, off, *new)
                done += 1
                break
    return done


def patch_only(out_dir: str) -> None:
    """Applies CODE_PATCHES to an already prepared cache; prints the files changed."""
    for p in sorted(Path(out_dir).glob("dyld_shared_cache_arm64e*")):
        if p.suffix in (".atlas", ".symbols", ".map", ".json"):
            continue
        with p.open("r+b") as f, mmap.mmap(f.fileno(), 0) as buf:
            if buf[:7] == b"dyld_v1" and (n := apply_code_patches(buf)):
                buf.flush()
                print(f"{p.name}: {n} code patches")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 24):
            h.update(chunk)
    return h.hexdigest()


def main(src_dir: str, out_dir: str) -> None:
    src, out = Path(src_dir), Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    files = sorted(p for p in src.glob("dyld_shared_cache_arm64e*")
                   if p.suffix not in (".atlas", ".symbols", ".map"))
    manifest = {"source": str(src.resolve()), "files": {}}
    for p in files:
        dst = out / p.name
        if dst.exists():
            dst.unlink()
        subprocess.run(["cp", "-c", str(p), str(dst)], check=True)  # APFS clone
        with dst.open("r+b") as f, mmap.mmap(f.fileno(), 0) as buf:
            if not buf[:7] == b"dyld_v1":
                continue
            rebases = sum(apply_slide_v5(buf, m) for m in header_slide_mappings(buf)
                          if m["sfsize"])
            tp = sum(rewrite_tpidrro(buf, m) for m in header_mappings(buf) if m["initp"] & 4)
            apply_code_patches(buf)
            buf.flush()
        manifest["files"][p.name] = {"rebases": rebases, "tpidrro": tp}
        if rebases or tp:
            print(f"{p.name}: {rebases:,} rebases, {tp:,} tpidrro rewrites", flush=True)
    manifest["totals"] = {k: sum(v[k] for v in manifest["files"].values())
                          for k in ("rebases", "tpidrro")}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=1))
    print("totals:", manifest["totals"])


if __name__ == "__main__":
    if sys.argv[1] == "--patch-only":
        patch_only(sys.argv[2])
    else:
        main(sys.argv[1], sys.argv[2])
