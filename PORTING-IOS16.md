# Porting iDroid to iOS 16 — working notes

Unofficial fork of [tiann/iDroid](https://github.com/tiann/iDroid), which runs iOS 27.2.1
(24B156, iPhone14,7). Goal: the same thing on iOS 16, for a the target device (MediaTek SoC: no PAuth,
no JSCVT, LSE atomics present, Linux 6.12).

Target firmware: **iOS 16.6.1, build 20G81, iPhone14,7** (the newest iOS 16 that exists for
the iPhone 14). IPSW:
`https://updates.cdn-apple.com/2023SummerFCS/fullrestores/042-44329/17C4DE84-C4BB-492B-AE32-AA9D84354BB7/iPhone14,7_16.6.1_20G81_Restore.ipsw`

The three members iDroid needs, as the BuildManifest names them:

| Role | iOS 27.2.1 | iOS 16.6.1 | How it differs |
| --- | --- | --- | --- |
| OS (root fs) | `141-10327-223.dmg.aea` | `096-57494-082.dmg` | UDIF disk image (LZFSE blocks, GPT, APFS partition at sector 34), not an AEA archive |
| Cryptex1,SystemOS | `141-09773-235.dmg.aea` | `096-57564-083.dmg` | raw APFS image, deflate-compressed inside the IPSW's zip |
| DeviceTree | `Firmware/all_flash/DeviceTree.d27ap.im4p` | same name | deflate-compressed in the zip |

Both are on Apple's CDN; the IPSW's members can be read by HTTP range without downloading the
whole 6.8 GB.

## Done

- `tools/fwprep/dmg.go` (commits 06b5f0a, 4e33d35): reads a UDIF image as the disk image it
  stands for — koly trailer, resource-fork blkx tables, LZFSE/LZVN/zlib/bzip2/raw blocks, and
  the APFS partition found by its NXSB superblock. Hooked into `image.openImageSource`, so
  everything above sees an APFS container at an offset, as with AEA.
- Verified: `fwprep ls` lists the iOS 16 root filesystem; `fwprep extract` pulls the whole
  iOS 16 cryptex (46 files, 3.3 GB, ~5 s), including the split dyld shared cache.

## Blocker

`fwprep install` (and any bulk extract of the OS member) fails on files larger than about
2 MB with `unexpected EOF`; small files copy fine.

Reproduced **without** the new code: dumping the same APFS container to a plain file and
reading it through `apfs.OpenReader` fails at exactly the same byte (AppStore binary,
offset 0x200000). So this is in the APFS reader, not in dmg.go.

Where to look: the OS volume is **sealed**, so `Reader.extentRoot != 0` and extents come from
the physical extent tree (`records(id, physical=true)`), unlike the cryptex (not sealed),
which reads fine. Suspects, in `github.com/blacktop/go-apfs@v1.0.34/reader.go`:

- `collect` — the physical extent tree's key layout (`rec.treeID(true)`) and the child range
  test `object < lower || object > upper`;
- `parseExtent` — `key[8:]` as the logical address, `value[0]&J_FILE_EXTENT_LEN_MASK` as the
  length: a layout that may not hold for iOS 16's on-disk format;
- `extentFile`'s contiguity check passes, and the extents it produces stay inside the
  container, so the failure is in the read path or in a metadata read during the walk.

Refined with a patched copy of the module: the failing read never reaches the plain-extent
reader. Reads of ordinary files go through `extentReader` and succeed (printed: one extent,
correct physical address, full length). The read that fails at 0x200000 is on a file whose
`ReaderAt` is something else — most likely `streamFile`, the data-stream reader used for
`decmpfs`-compressed files. So the next step is the compressed-file path (which decmpfs
variant iOS 16 uses), not the extent tree.

### Chunk magics (checked, not yet needed)

The 0x80000007 runs in the iOS 16 image are not one codec: 3,364 carry the `bvx2` magic
(LZVN) and 4 carry `bvxn` (LZFSE), each with a 12-byte header (magic, uncompressed size,
compressed size). `dmg.go` currently hands every run to the LZFSE decoder, which also accepts
the `bvx2` runs, so the image still reads correctly end to end; dispatching on the magic was
tried and changed nothing about the failure below, so it is not the cause.

## Found, not yet done

- **Shared cache is split.** iOS 16's cache is `dyld_shared_cache_arm64e` plus `.01` … `.NN`
  (about 20 files, 1.5 GB total). The main file holds one 0.4 MB mapping at 0x180000000.
  `tools/fwprep/cache.go` assumes iOS 27's header layout; the fields it reads at 0x10/0x14
  (mappingOffset/Count) do match, but the slide-info table it reads at 0x138/0x13c points at
  zeroes in these files, so the offsets must be re-derived for iOS 16's `dyld_cache_header`.
- **Mach numbering moved.** Diffing XNU's `.defs` between iOS 16 (`xnu-8792.61.2`) and the
  version the kernel's tables are generated from (`xnu-12377.1.9`): the `task` subsystem
  moved 55 of 58 routine IDs, `mach_vm` 14 of 28; `thread_act`, `host_priv`, `semaphore`,
  `memory_entry` unchanged. BSD syscalls are stable (444 of 445 identical). So `kernel/mig.cpp`
  needs a per-firmware ID translation, and `kernel/gen/*.inc` regenerated with
  `tools/gen_mig_names.py` against the iOS 16 XNU.
- **Guest binaries** (`guest/audio`, `guest/dns`, `guest/installer`, `tests/guest`) are built
  `-miphoneos-version-min=27.0`, arm64e. They need the iOS 16 SDK (old Xcode on a macOS
  runner) and `-miphoneos-version-min=16.0`.
- `install.go` and `FirmwareDownload.java` hardcode the iOS 27 member names and sizes, and the
  app downloads three members by byte range: needs a per-version table, and the deflated
  cryptex member has to be inflated on the device.
- `kernel/bsd_sysctl.cpp` reports 27.2.1/24B156 and `kernel/loader.cpp` writes the dyld
  dynamic region in dyld-1378's v3 layout; iOS 16 ships dyld-1042.

## Rules for this fork

Private repo, free CI where it works (paid minutes approved for macOS if needed). Upstream's
license and DCO sign-off apply; new files carry `SPDX-License-Identifier: GPL-3.0-or-later`.
