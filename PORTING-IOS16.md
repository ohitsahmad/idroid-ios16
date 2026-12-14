# Porting iDroid to iOS 16 — working notes

Unofficial fork of [tiann/iDroid](https://github.com/tiann/iDroid), which runs iOS 27.2.1
(24B156, iPhone14,7). Goal: the same thing on iOS 16, for an arm64 Android phone with a
MediaTek SoC (no PAuth, no JSCVT, LSE atomics present, Linux 6.12).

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
  iOS 16 cryptex (46 files, 3.3 GB, ~5 s), including the split dyld shared cache, and reads
  the OS member's files, compressed ones included.

## Blocker, solved

`fwprep extract` used to fail on files over about 2 MB with `unexpected EOF`. Reproduced
without the new code: dumping the APFS container to a plain file and reading it through
`apfs.OpenReader` failed at the same byte, so the fault was below the APFS reader, in the
bytes the dump itself contained.

Root cause: the UDIF block type numbers were swapped in `dmg.go`. Type `0x1` is data stored
as is, type `0x2` is a run with no data at all. With them swapped, every stored run was
written as zeros and every empty run was read as if it held data. This image has 418 stored
runs (about 1.7 GB) against 3,369 LZFSE runs, so most of the image was fine and the holes
landed wherever a file's data crossed a stored run: the AppStore binary's compressed chunks
36 to 115 fell in one, which is why its reads ended in zeros.

Fixed by swapping the two constants. Verified: the AppStore binary extracts to 10,647,632
bytes, exactly its decmpfs size, and `file` reads it as a Mach-O arm64e executable. A whole
root-fs extract now runs at about 85 MB/s with no errors (8.5 GB, 141,725 files in 100 s,
cut off only by the shell's time limit).

Diagnosis path, kept because it is how the next one will be found: the failing read is on a
decmpfs file with its payload in the resource fork (method 4, zlib, 163 chunks of 64 KB). Its
resource fork is one APFS extent, its chunk table parses, and chunks 0 to 36 and 116 to 161
decompress while 37 to 115 do not, because those bytes in the dump were zero. The DMG's own
block table says those sectors belong to a stored run, not an empty one.

## Port details

- **The shared cache is split.** `System/Library/Caches/com.apple.dyld/`
  holds `dyld_shared_cache_arm64e` (393,216 bytes: a header, one mapping, and the subcache
  table) plus 44 numbered subcaches `.01` to `.44`, three named ones (`.27.dylddata`,
  `.28.dyldlinkedit`, `.44.dyldlinkedit`) and `.symbols`, 3.3 GB together. Every one of them, main file and subcache
  alike, puts its mapping table at file offset 0x200 (offset 512, count 1) and maps the whole
  file at offset 0. The subcache table is at 175,024 in the main file, 56 bytes an entry:
  uuid[16], cache VM offset[8], suffix[4] (".01"), 28 bytes reserved. The main file covers
  0x180000000 + 0x5c000, and the subcaches follow it in address order (`.01` at 0x18005c000,
  `.07` at 0x19385c000, `.19` at 0x1bbc60000).
- **The rebases are slide info v3, in `.27.dylddata`, and `cache.go` now applies it.** The
  cache header's `mappingWithSlideOffset` is 0x238, one entry a file, 56 bytes each: address,
  size, fileOffset, slideInfoFileOffset, slideInfoFileSize, flags, maxProt, initProt. The
  numbered subcaches carry no slide info (it is zero in all of them): every rebase in the
  cache is in a data mapping, and the data mappings live together in `.27.dylddata` (183 MB,
  six mappings, five with slide info). That slide info is **version 3**
  (`dyld_cache_slide_info3`): page size 0x1000, 11,832 / 11,992 / 11,444 / 9,224 pages a
  mapping, `auth_value_add` 0x180000000 (the cache base). A page's rebases are one chain of
  8-byte pointers: `page_starts[page]` is the first one's offset **in bytes** (0xFFFF for a
  page with none), each later step's `offsetToNextPointer` counts pointers, an authenticated
  pointer's target is `auth_value_add + its low 32 bits`, and a plain one is
  `((raw >> 43) & 0xFF) << 56 | raw & ((1 << 43) - 1)`. That is `dyld/SharedCacheRuntime.cpp`'s
  own v3 walk ("initial offset is byte based"), and `applySlideV3` in `cache.go` does it with
  slide 0. On the whole `.27.dylddata` it rewrote 12,677,032 slots and every one is a cache
  address afterwards; 11,654 of them keep a nonzero top byte, which is the format's high8 and
  not an error. iOS 27's cache is version 5 instead, which the fork already handled, so the
  pass now takes whichever version a mapping carries. A whole cache of 45 files prepares in
  about 4 seconds.
- **Code patches are per version now (`codePatch.major`, from the main file's osVersion at 0x16c).** CAMetalContextCreate on 16.6.1 is 0x18865C6F8 (found by name in `.symbols`, whose local-symbols info starts at 0x4000 with the fields nlistOffset, nlistCount, stringsOffset, stringsSize, entriesOffset, entriesCount, then 16-byte entries); it is patched to return NULL and a full cache prepares with it. **Still open:** iOS 16 has no `AccelServer` symbol and `Server::renderer()` (0x1887e42ec) is already `mov x0,#0; ret`, so the software-renderer redirect has no known site until a boot shows which renderer() the window server asks. `kernel/loader.cpp` `restore_metal_compositor` still holds 27's addresses (it leaves the CPU path alone on a mismatch). `kernel/bsd_sysctl.cpp` reports 16.6.1/20G81; its kern.version string (xnu-8796.141.3~6, 22.6.0) is from memory, not checked against a device.

  Older note, for the 27 table: `codePatches` in `cache.go` patches
  QuartzCore at 0x184301BB4 (`CA::WindowServer::AccelServer::renderer()`, to the software
  renderer) and 0x1846BA540 (`CAMetalContextCreate`, to return NULL); on iOS 16 those
  addresses hold other code (0x2c4e2c52 at the first, and the `expect` check correctly refuses
  to patch it), so `fwprep cache` stops there. `-nopatch` runs the rest of the pass without
  them (45 files, 4 seconds), and a spot check of a prepared cache shows the rebases are now
  plain: libobjc's `__objc_selrefs` read 0x80001825a59d4 before and 0x1825a59d4 after, and
  `__AUTH`'s 0x80156ae15e707ca0 becomes 0x1de707ca0. Both sites have to be re-derived for iOS 16 by
  symbol rather than by address: the image's exports trie or LC_SYMTAB names the function, and
  the patch's `expect` word confirms the spot.
- **The Mach routine numbers did not move at all.** Computed the way XNU does, with the
  repo's own `tools/gen_mig_names.py` against both trees (xnu-8792.61.2 for iOS 16,
  xnu-12377.1.9 for iOS 27), every one of the 351 routines both versions share keeps its
  exact message id: `task` 3401 and up, `mach_vm` 4800 and up, `thread_act`, `mach_port`,
  `mach_host` and the rest alike, subsystem bases and ordinals. What differs is only which
  routines exist: iOS 27 adds 11 (`mach_vm_range_create` at 4825, the
  `mach_vm_deferred_reclamation_buffer_*` family, `task_register_hardened_exception_handler`,
  `mach_memory_entry_get_page_counts`, `io_connect_map_shared_memory` and three more), and
  iOS 16 has 4 that 27 renamed away (`mach_vm_deferred_reclamation_buffer_init`,
  `_synchronize`, `_update_reclaimable_bytes`, `vm_allocate_cpm`). BSD syscall numbers are
  stable the same way: `tools/gen_trap_names.py` against the iOS 16 tree leaves every id in
  place and only drops six names iOS 16 does not have (`crossarch_trap`, `oslog_coproc`,
  `oslog_coproc_reg`, `funmount`, `panic_with_data`, `objc_bp_assist_cfg_np`). So the port
  needs no per-firmware translation: `kernel/gen/mig_names.inc` and
  `kernel/gen/trap_names.inc` are simply generated from the iOS 16 XNU, and the one place the
  kernel dispatched on a routine iOS 16 lacks, `mach_vm_range_create`, now carries the number
  4825 with a comment instead of the generated name. (An earlier note here claimed 55 of 58
  `task` ids and 14 of 28 `mach_vm` ids moved; that came from diffing the .defs text, not the
  ids, and is wrong.)
- **Guest binaries** (`guest/audio`, `guest/dns`, `guest/installer`, `tests/guest`) build
  on `macos-15-intel` using the runner's iOS SDK and a 16.0 deployment target (arm64 macOS was
  asked for first and never handed out a machine, so nothing here depends on it). The guest workflow
  verifies minos 16.0 in each Mach-O. Runtime compatibility still needs the boot tests. The two
  the boot needs (`hello`, `iosurf`) are cached in `boot-ios16.yml` under a key hashed from their
  sources, `scripts/build-guest.sh` and the workflow itself, so an unchanged guest costs no macOS
  job at all; the arm64 `macos-15` pool repeatedly refused to hand out a machine, and every boot
  paid for a build it did not need.
- **The firmware table now carries 16.6.1, and the members differ in kind.** From the 20G81
  IPSW's zip central directory: the archive is 6,767,482,449 bytes (against 27.2.1's
  11,435,790,353), the OS member is `096-57494-082.dmg`, 5,228,526,978 bytes, **stored** (a
  UDIF image, not an AEA, so `image.go` opens it with the DMG path), the cryptex is
  `096-57564-083.dmg`, 1,124,023,445 bytes **deflated** and 2,902,458,368 unpacked, and the
  device tree is 49,789 deflated / 49,769 unpacked. Both deflated members inflate to exactly
  those sizes with the archive's CRCs (checked), and `fwprep registry` on the inflated iOS 16
  device tree writes a 261,844-byte registry. `install.go` has a `firmware` table with both
  versions (chosen by `-version` or by which system image the directory holds), and its local
  IPSW path now inflates a deflated member into a temporary file instead of refusing it, which
  iOS 16's cryptex needs. `FirmwareDownload.java` carries the same table, with the archive and
  unpacked sizes separate, and inflates a member in a stream to a second file: the old code
  held the whole member in a byte array and refused anything over 64 MB, which the 2.9 GB
  cryptex is. The free-space check now counts the unpacked size.
- **Dynamic region:** `kernel/loader.cpp` emits dyld-1042's v0 header (magic, filesystem ID,
  object ID) for the iOS 16 cache, retaining v3 for the newer cache. The addresses and
  sizes are the cache header's own. The manual `Boot smoke test (iOS 16)` workflow builds
  the ARM64 Android kernel, downloads the IPSW product on an ARM64 Linux runner, and
  attempts a minimal iOS libSystem program. It does not establish a SpringBoard or device boot.

## The display's first real failure: the IOSurface version

backboardd's own log (routed to the boot log with `IDROID_GUEST_STDERR`) says, right after it
opens IOSurfaceRoot:

```
IOSurface.framework versus IOSurface.kext version mismatch
IOSurface creation failed. IOSurface open failed: 00000000
CAIOSurfaceCreate: failed to allocate IOSurface (size: 1170 x 2532, format: BGRA)
```

So the render server never gets a surface, which is why every swap reports no layer surface.
The check is in libIOSurface's `__iosConnectInitalize` (0x1a58417f0 in the 16.6.1 cache): it calls
the root user client's method 13 with a 24-byte struct out, then reads a `uint16` at **offset
0x16** and requires it to be 1. `kernel/iosurface.cpp` answered method 13 with 40 bytes and put
the version at 0x22, so the check failed and the framework refused every create. Fixed: 24 bytes,
version at 0x16.

## The IOSurface descriptor: why the display stayed black (2026-12-11)

With the version check fixed, surfaces were created and backboardd stopped crashing, but
Core Animation still refused to draw:

```
[WindowServer] CoreAnimation: Software renderer! Simulating crash!
[WindowServer] CoreAnimation: Failed to initialize Metal or OpenGLES contexts!
[OGL] SW renderer invalid destination format
```

The software renderer is not the problem - it prints that line and survives, so no
simulate-crash patch is needed or applied. The problem was the descriptor ikernel writes into
the create/lookup reply. Two independent readings settled its layout:

- libIOSurface's `__ioSurfaceClientCreateWithLockResult` (0x1a583ead4) reads the plane count at
  **reply+0x38** and copies the first `0x68 + 0x80*planes` bytes to `client+0x68`, so the
  descriptor's offsets are the reply's, and plane records start at **0x68**, not 0xBC.
- A guest test (`tests/guest/iosurf.c`) makes a surface with distinctive values and asks the
  framework's own getters what it has. With the iOS 27 offsets it read back: width 0x09224000
  (our alloc size), height 0, bytesPerRow 0x1111 (our width), format 0x4480 (our 4384-byte
  stride), id 1 - i.e. everything eight bytes out. With the offsets below it reads back
  width 4369, height 8738, stride 17536, format 'BGRA', which is what it made.

iOS 16's descriptor, as the reply must carry it:

| Offset | Field |
| --- | --- |
| 0x18 | surface id (u32) |
| 0x20 | width (u32) |
| 0x24 | height (u32) |
| 0x28 | bytes per row (u32) |
| 0x2c | bytes per element (u32) |
| 0x30 | pixel format (u32, e.g. 'BGRA') |
| 0x38 | plane count (u32) |
| 0x68 + 0x80*i | plane records |

Core Animation had been reading the frame buffer's row stride as its pixel format, which no
renderer accepts. With the descriptor at these offsets the boot draws Apple's logo on the
panel.

## Where the boot stands, and the SpringBoard-side plan

As of 2026-12-11 the guest system starts on CI with 48 processes, notify is proven end to end,
and the display works: backboardd creates the frame buffer surface, Core Animation's software
renderer draws into it, and the panel link captures Apple's logo, white on black, centred on
1170x2532. SpringBoard never posts `finishedstartup`, so the Home Screen is still not reached.

What it does *not* look like is a blocked call: it sends 1506 messages and receives 1499, every
request it makes is answered, and a 25-minute window with almost no logging ends in the same
state as a 5-minute one. So SpringBoard is waiting for an event, not for a reply.

Where SpringBoard actually stops, as the boot log shows it: its last received message comes
from mediaserverd (pid 44), it answers it, and then it sits in `mach_msg2_trap` with its receive
count frozen at 1462 and its last eight kernel calls all the same MIG routine
(`mach_port_is_connection_for_service`). So it is waiting for a message that never comes, and
the process it was last talking to is the one that keeps dying.

mediaserverd's crash is now named exactly, from the frame chain at the `brk`: `FigPreloadShaders`
-> `+[PTDisparityPostProcessing prewarmForMediaserverd]` -> `LKTFlowGPU _setupPipelines` ->
`-[MTLComputePipelineDescriptorInternal setComputeFunction:]` -> Metal assert -> abort, because
there is no Metal device and the pipeline's function is nil. A cache patch returns at once from
the three `prewarmForMediaserverd` methods; nothing on this device has a camera. Confirmed by the
boot after it: one `mediaserverd` for the whole window, where every earlier boot had six.

With that fixed, SpringBoard's receive count rose from 1462 to 1558 - it is taking messages
again - and the gate moved to `bluetoothd`, which aborted four or five times a boot: mostly at
`Configuration error: failed to fetch our own audit token` (libxpc, from
`xpc_connection_handle_disconnect_event`), once in a CoreFoundation run-loop assert.

That one is fixed too. The kernel's `task_info` `TASK_AUDIT_TOKEN` failed for a task port it no
longer knew - a peer that had ended - and libxpc asserts rather than tolerate it. It now answers
for the calling process. The boot after it: one `bluetoothd`, zero aborts, no `guest fault` or
`guest breakpoint` lines at all, 49 processes.

Where it stands now: SpringBoard still stops. Its last exchanges are with `bluetoothd`, its
receive count creeps to 1557 and stops, its last kernel call is again
`mach_port_is_connection_for_service`, and it sits in `mach_msg2_trap`. Its CPU time is flat at
14 ticks for the whole window, so it is waiting, not spinning. `bluetoothd` is not fixed either,
and the boot that first logged guest exits showed why: it and `BlueTool` quit in pairs, 19 times
in one 12-minute window, both with exit status 1.

What it turned out to be doing: SpringBoard's last messages are FrontBoard's display
configuration (FBSDisplayConfiguration, FBSDisplayIdentity, FBSDisplayMode, FBSDisplayLayout,
with deviceName, currentMode, width, height, refreshRate, preferredScale, safeOverscanRatio,
connectionType, backlightLevel, orientation and a bsxpc header). They go to a port whose receiver
is `bluetoothd`, which looked like a misdelivery; the loader log says it is not one. That port's
receive right arrives in `bluetoothd`'s own task with no hand-off line before it, so `bluetoothd`
allocated it itself, and SpringBoard is simply one of the programs told about a new display
configuration: the same message goes to `mediaserverd`, `aggregated`, `notifyd` and one
`bluetoothd` per start, 21 sends in one boot. "SpringBoard's last message goes to bluetoothd" is
an artifact of `bluetoothd` being the process that restarts most often.

A port id is still reused once its port is gone, and `copyin()` in `kernel/ipc.cpp` now checks the
entry's port generation before handing an id out, so a send right to a service that ended cannot
deliver to whatever takes that id next.

The next question is which port it is waiting on. Its last receive was on port 0x3503 with options
0x403100202, but that is not where it is stuck: the log shows that receive returning
`MACH_RCV_TOO_LARGE` and being retried. A process's "last receive" belongs to whichever thread
called most recently, so the boot sample now also keeps, per process, every thread blocked in a
receive with the port or set each one waits on, and prints them for SpringBoard.

If audio turns out not to be the gate, the SpringBoard-side work is, cheapest first:

1. **What it registered for and never got.** Log every notify registration (process, name,
   token) and every post, then diff: a name SpringBoard subscribed to that nothing ever posts
   is the event it waits for. One small kernel patch, one short run.
2. **Name the function it stopped in.** Take the caller frames of SpringBoard's last few hundred
   traps (the `trap,caller` log already does this) and symbolize them against the iOS 16 shared
   cache. The first attempt landed in LaunchServices app enumeration and Control Center module
   metadata, which is ordinary startup work; the symbolizer needs its image-name lookup fixed to
   go further into SpringBoard's own frames.
3. **The scene handshake.** Log every message between SpringBoard and runningboardd/backboardd
   with its id and payload strings. If no scene-create message ever reaches SpringBoard, the gap
   is on runningboardd's side and the same instrumentation moves there.
4. **logd's store.** SpringBoard's info-level log lives in the guest's
   `/private/var/db/diagnostics`; upload that directory as an artifact, or run the guest's own
   `/usr/bin/log show` as a second guest program, and read the startup narrative directly. This
   is the only route that shows the log levels the stderr trick cannot.
5. **Independent of SpringBoard:** a guest test program that opens IOMobileFramebufferShim,
   creates an IOSurface, sets it as a layer and swaps. If the panel then shows it, the display
   path works end to end and the remaining question is only why SpringBoard does not use it.

Note for the phone: the boot currently reports a 1170x2532 display rather than the target device's
720x1600 panel, so the device description needs the real geometry before a device boot is
meaningful.

## Whether a silent program is silent, or only unheard (2026-12-11)

Every reading of "SpringBoard says nothing" rested on `IDROID_GUEST_STDERR`, which replaces a named
program's fd 1 and fd 2 with the boot log at exec. That was an intention, not a proven fact, and if
it were wrong then every silent-program conclusion drawn so far was worthless. So the kernel now
proves it at each such exec: it prints the device and inode fd 2 resolves to beside the log fd's
own, writes one line through the guest's fd 2, and reports what that write returned. `idroid-installd`
writes a line of its own to fd 2 at startup as well, so one boot shows both a real guest program's
write arriving by that path and the identity check for every routed program.

Two things the same boot settled:

- **The exits were invisible until `--log load`.** Runs before it logged no guest exit at all, so a
  daemon that restarted twenty times looked like one daemon. With it on, one boot shows `bluetoothd`
  and `BlueTool` exiting in pairs, 19 times, both with status 1: launchd starts `bluetoothd`, it
  spawns `BlueTool`, `BlueTool` exits 1, `bluetoothd` exits 1, launchd starts it again. Neither
  aborts. Both decide to quit, and neither has said why yet.
- **`BlueTool`'s missing hardware.** It asks IOKit for `AppleBCMWLANBusInterfacePCIe` and gets
  nothing, 1,200 times in one boot, which was 2% of the log and no information after the first
  line. The line is now rate-limited per program and pattern (first three, then one in 500, always
  with the running count). The asks arrive about 1.6 times a second, so this was a log problem
  rather than a CPU one.

## A dead kernel looked alive for ten minutes (2026-12-11)

The boot step decided "the guest is still running" with `kill -0 $pid`, which succeeds on a zombie:
a kernel that died at the very start of a boot was indistinguishable from a guest that stalled, and
the step waited out its whole ten-minute window before saying "timed out". It now also asks the
process state and reports the exit status it died with, so a crash names itself. That boot (754dd58)
stopped after 1,500 log lines at SpringBoard's first bootstrap request to launchd, against 62,761
lines for the boot before it, and the panel never came up. It also carried the one new kernel change:
a static mutex and map in the IOKit match path to rate-limit a polling program's log line. That is
reverted here, since it is the only thing between the two boots that touches every guest.

## The boot that reached 49 processes, and why the Bluetooth pair keeps dying (2026-12-11)

Run 48787888069 (ee233b9) went far past the boot before it: 63,263 log lines against 1,500, 49
guest processes, launchd answering SpringBoard, and the panel captured the Apple logo on black
instead of nothing at all. No kernel death, no guest fault, no panic: the step still ended on its
own ten-minute timeout, with SpringBoard parked in a Mach receive on 0x3303 (`mach_msg2_trap rcv
0x3303/0x403100202`) and a call history of eight `mach_port_is_connection_for_service`.

Two things this log settles:

- **launchd answers SpringBoard now.** `sb recv from 1 id 536870912 port 13059` is a reply from
  pid 1, so the previous stall's shape ("the one message to launchd is never answered") is gone.
- **bluetoothd and BlueTool exit status 1 because a socket family is refused outright.** The log
  has `socket domain 1 type 2 protocol 0` (AF_UNIX, SOCK_DGRAM) immediately before
  `ikernel: pid 73 (/usr/sbin/BlueTool) exits, status 0x100`, and `open_socket()` in
  `kernel/bsd_net.cpp` supports only AF_INET, AF_INET6 and two PF_SYSTEM cases, answering
  EAFNOSUPPORT for every other family. So the pair are not crashing; they are told the family
  does not exist, and launchd respawns them. Next: support AF_UNIX sockets (socket, bind and
  connect, with the path resolved under the guest root), which is what these two and the rest of
  the XPC-adjacent set expect.

Diagnostics added with this note: the launchd end of every message to or from it is logged
without naming launchd in `--only` (which would change its environment), a refused socket names
the process that asked, and the boot step prints the process table with its states before it
kills anything.

## launchd never takes a message from its own bootstrap port (2026-12-11)

Run 48790492737 (42f5ddb) logged both ends of every message to or from launchd, and the answer to
"what is SpringBoard waiting for" is a queue that only grows:

- 555 messages were sent to launchd's bootstrap port 664 and launchd took none of them.
- That port's own queue count climbs and never falls: the last lines of the boot are "queue 15"
  through "queue 21", each naming a different process asking launchd for a service and going
  nowhere (MobileGestaltHel, dasd, aggregated, powerd, mediaserverd, lsd).
- launchd does take messages on its other ports ("launchd pid 1 takes id 1073742624 on port 8963
  from pid 32", "... takes id 1073742728 on port 6659 from pid 55"), so its receive path works in
  general; it is the bootstrap port that is never drained.

So the boot stalls on the service lookup every process needs, not on the display and not on a
crash. That boot had shrunk to four host processes by the end (launchd, SpringBoard, backboardd,
bluetoothd) against 49 in the boot before it, its log is 9,169 lines against 63,263, and no panel
frame was captured.

The next change logs which name launchd receives on, whether that name is a port set, and how
many of a set's members are holding a message: a port-set receive is the shape that would leave a
port's queue undrained while launchd sits in a receive.

## launchd waits on the right port and still takes nothing (2026-12-11)

Run 48792923350 (61c4f89) logged every receive launchd makes, and the two ends still disagree:

- Port 665 is launchd's bootstrap port in this boot; the log ties them together with
  "ipc: receive right of port 665 arrives in task 0 (pid 1) as 0x2403 (queued 0)".
- launchd does call receive on that name, 58 times: "ipc launchd: launchd pid 1 receive on name
  0x2403: a port, no timeout".
- It never takes a message from port 665, and there is not one receive error for pid 1 in the
  whole log, so the call neither errors nor returns: it waits.
- Meanwhile the port's queue climbs and the log ends there:
  "ipc launchd: SpringBoard pid 24 sends id 1073742628 to port 665, received by launchd pid 1, queue 32"
  "ipc launchd: timed pid 33 sends id 1073742628 to port 665, received by launchd pid 1, queue 33"
  "ipc launchd: containermanager pid 34 sends id 1073742030 to port 665, received by launchd pid 1, queue 34"
  The message SpringBoard is blocked on is a service lookup: "CPX@|handle|flags|name|com.apple.chronoservices|type|lookup-handle".
- launchd's other receives are all single ports, never a port set: names 0x2103 (port 21),
  0x2403 (port 665), 0x1a03 (port 14), 0x1503 (port 10), 0x1303 (port 8), 0x1803 (port 12).

So the port set theory is dead: launchd waits on the port that holds the messages, the receive
neither errors nor returns, and the queue only grows. The next change prints the port id the name
resolves to, so the log says whether the name launchd waits on is still the port the senders fill.

This boot also got less far than 42f5ddb (6,061 lines against 9,169, four host processes at the
end, no panel frame), so its stalls are not all the same length, but the launchd signature is the
same one.

## Cycle log, night of 2026-12-11 (one change, one boot, each line what it killed)

- d963072, run 48803205363: the kernel exit status finally prints ("ikernel exit status 137
  (pgid 4747, shell pgid 2015)", "ikernel still alive after the kill: no"). Killed the question of
  whether the kernel dies during a boot: it does not, it is alive when the window expires. 77,156
  lines, 49 processes, panel frame captured.
- 5b40847, run 48805771797: asked which ports mach_port_is_connection_for_service is given. The
  logging printed nothing at all, which killed the assumption that the ports arrive as message
  descriptors. 77,296 lines, 49 processes, panel frame captured.
- e5852a1, run 48809058479: read the ports from the body as well. Killed the
  is_connection_for_service lead: SpringBoard asks about two ports it owns itself ("owner pid 24,
  queued 1" and "owner pid 24, queued 0"), once in the whole boot, and the routine is a check
  rather than the thing it waits for. 7.27 MB log, panel frame captured.
- 18557b3, run 48811864663: the receive-entry line now covers SpringBoard as well as launchd (name,
  port or set, owner pid, queue, timeout), which is what should name the port it actually parks in.
- 18557b3, run 48811864663: SpringBoard's own receives are logged. Killed the guess about where it
  parks: every receive it makes is on a port it owns itself, and the one it ends the boot in is
  "ipc wait: SpringBoard pid 24 receive on name 0x3103: known, a port, owner pid 24, queued 0, no
  timeout". 7.28 MB log, panel frame captured, kernel alive and killed by cleanup ("ikernel exit
  status 137 (pgid 4778, shell pgid 1995)").

## State at the pause, 2026-12-11 evening (read this first at the morning restart)

Head: 18557b3cc233c897ae4ee2321311bb008c30ab5e on ios16, working tree clean, nothing unpushed.

Where the port stands: the boot brings up 49 guest processes every time, launchd drains its
bootstrap port (523 takes on port 665 in the last boot, backlog reaching 8 in bursts), bluetoothd
and BlueTool stay alive, and the panel captures a frame: the Apple logo on black, no Home Screen.
The kernel never dies on its own; every run so far ends because the ten-minute window expires and
the step kills it.

The open question, narrowed: SpringBoard's last work in the boot is a mach_msg to launchd
("sb send id 1073742536 to port 664 recv launchd pid 1"), then its reply port 0x3103 returns
MACH_RCV_TOO_LARGE ("ikernel: pid 24 receive on 0x3103: 0x10004004"), then the retry parks on that
port with an empty queue and never returns. So the reply it was waiting for is either too large for
the buffer it passed or gone from the queue between the two calls, and that is the thing to settle.

The next change, one commit: log SpringBoard's takes as well as launchd's (same line, one per
dequeue, message id and sender pid), and log at the TOO_LARGE which message was refused and how big
it was against the buffer offered. That names the request that never gets an answer instead of
leaving it to inference.
- 2026-12-12 morning, first change: SpringBoard's takes are logged as well as launchd's, and a
  receive that does not fit its buffer now names the message, the sender, the size it needs and the
  buffer offered, and says whether it stayed queued or was dropped.
- b4725d5, run 48922919221: named the too-large receives. Killed the "message lost" theory: every
  one of SpringBoard's 30 too-large receives is a launchd reply ("id 536870912 from pid 1 needs 4240
  bytes, buffer 60, kept queued (MACH_RCV_LARGE)") and it takes each one afterwards, 1,558 takes in
  the boot. What is left is the last exchange: SpringBoard sends id 536870912 and then the display
  configuration (id 268435456) to what the log calls bluetoothd pid 108, bluetoothd answers the
  configuration twice, and the log ends with a third configuration sent and no answer.
- next: bluetoothd's takes are logged too, so the next boot says whether bluetoothd ever takes the
  message it is being blamed for not answering.
- 2cfae9b, run 48924413840: bluetoothd's takes are logged. Killed "the message is addressed to the
  wrong task by a stale port": bluetoothd does take SpringBoard's messages (42 takes from pid 24,
  id 536870912) but never the display configuration (0 takes of id 268435456 from pid 24), and the
  same send repeats once per bluetoothd instance: "sb send id 268435456 to port 37509 recv
  bluetoothd pid 102", then 37859/pid 104, 38200/pid 106, 38561/pid 108, 38919/pid 110. Each of
  those ports is created by that instance ("receive right of port 38919 arrives in task 16 (pid
  110)"), so SpringBoard holds only a send right to it, and where that send right came from is the
  next question: launchd's bootstrap answer.
- next: log the send rights launchd hands out, with the port's owner, so the next boot shows whether
  launchd answers SpringBoard's service lookup with a port owned by bluetoothd.
- c6823f4, run 48925916700: launchd's hand-outs logged with the port's owner. Killed the
  "backboardd lookup answered with the wrong service" theory: the backboard lookup is answered
  correctly ("ipc: launchd hands out a send right to port 795 (owner backboardd pid 32)"), and the
  hand-outs to bluetoothd are bluetoothd asking for its own service port. What remains is the churn:
  bluetoothd exits status 1 and is respawned about every 1,400 log lines, and SpringBoard sends its
  display configuration to each new instance's port.
- this change: AF_UNIX sockets are real now. open_socket accepts domain 1 (stream and datagram) and
  bind/connect resolve the guest path under the guest root. This is the socket bluetoothd and
  BlueTool ask for and are refused ("socket domain 1 type 2 protocol 0"), which is why they exit 1
  and why the port churn never stops. getsockname/getpeername on a UNIX socket still report nothing
  (Address::write covers AF_INET and AF_INET6 only), which is the next thing to fix if a program
  needs its own address back.
- 8f11264, run 48928788423: the revert. A/B settled it: without the AF_UNIX change the boot is
  104,432 lines with a panel frame; with it, 6,742 lines and no frame. So the change shortens the
  boot rather than the reverse, and it is re-landed here together with a line per AF_UNIX bind and
  connect ("ipc unix: <comm> pid N binds|connects <host path>: ok|error") so the next boot shows
  what the daemons actually do with the socket that used to be refused.
- 82f697b, runs 48930236605 and 48931633038: the same commit twice. 8,401 lines and no panel
  frame, then 110,533 lines with a frame. That settles the variance question: the same tree produces
  both, so every A/B I ran tonight on single samples was noise, and the AF_UNIX change was never
  implicated. The short boots also have zero "boot:" status dumps in them, where a long boot has 80,
  which means the whole kernel stops logging inside the first fifteen seconds: a frozen boot, not a
  stalled guest. That is the failure mode to chase before anything else.
- this change: a watchdog. If nothing is logged for fifteen seconds, it dumps every process and
  every thread parked in a receive, taking no lock and reading only atomics, so the dump survives
  whatever stopped the log.
- 1b696bc, run 48933768106: the watchdog works. This boot was a long one (99,956 lines, panel
  frame captured) and the watchdog still fired: "ikernel: watchdog: no log line for 15s: the boot is
  frozen, not quiet", then a dump of every process. launchd had taken 12,365 messages and was parked
  ("pid 1 launchd thread 6629 blocked receiving on 0x80301f03"), SpringBoard had taken 1,512 and its
  last MIG was 3240 (mach_port_is_connection_for_service), and so was that of configd, powerd,
  WirelessRadioMan and most of the rest: they all call it and then park.
- this change: the watchdog dump now names, for every blocked port, the pid that owns its receive
  right and how many messages are queued, read without the lock. A frozen boot then shows whether
  the port everything waits on belongs to a process that is itself parked.
- 83dc74d, run 48935221900: no watchdog line at all, so that boot never froze: 116,672 lines and
  a panel frame, and it still ended with SpringBoard parked. So there are two distinct endgames: a
  frozen kernel (watchdog) and a live kernel with SpringBoard waiting. In this one bluetoothd does
  take the display configuration (20 takes of id 268435456 from pid 24), and SpringBoard's last act
  is still a display configuration to the newest bluetoothd instance, unanswered.
- this change: launchd's hand-outs now name the client that received the right as well as the port's
  owner, so the next boot says whether the port SpringBoard gets for its window-server connection is
  owned by backboardd or by a Bluetooth daemon.
- ca4fd37, run 48936619320: launchd's hand-outs named their client. Within that one boot: 14
  hand-outs went to SpringBoard, owned by launchd (7), SpringBoard itself (2), backboardd (2),
  MobileGestaltHelper, distnoted and containermanager (1 each), and none by a Bluetooth daemon. So
  launchd is not the one pointing SpringBoard at bluetoothd, and the port SpringBoard sends its
  display configuration to came from somewhere else. That boot also froze (6 watchdog dumps), so it
  is one sample of a variable system and none of this is settled by it alone.
- this change: a carried receive right now names the receiving program and the port's owner, so one
  boot can say how SpringBoard came to hold a port whose owner is a Bluetooth daemon.
- 01b0140, run 48938010210: within that boot, every bluetoothd instance hands SpringBoard a
  receive right to a port it created ("carries receive right of port 42202 (owner ? pid -1) to
  SpringBoard pid 25"), and SpringBoard's display configuration goes to a port that same instance
  created ("receive right of port 42201 arrives in task 16 (pid 224)"). So SpringBoard is answering
  a Bluetooth daemon, not a window server, and that is a peer connection, not a wrong lookup.
  AF_UNIX is live in this build and works ("ipc unix: profiled pid 63 connects
  <root>/private/var/run/lockdown.sock: No such file or directory"), and bluetoothd still exits
  status 1, 19 times, saying nothing of its own.
- this change: a process that exits with a failure status prints the last eight kernel calls it made
  and its last syscall, from the ring the status dump already keeps, so the churn has a cause in the
  log instead of an absence.
- 532cdcf, run 48939403652: within that boot (113,783 lines, no watchdog line, so it did not
  freeze). bluetoothd exits after 115 kernel calls whose last eight are all
  mach_port_get_context_from_user, clock_get_time, host_get_clock_service and
  mach_port_is_connection_for_service, so its own work is not in the ring. BlueTool exits after 152
  calls whose last eight are all io_service_get_matching_service_bin <- host_get_io_main: it dies
  polling IOKit. backboardd asks IOKit for "marconi-bt" -> 0 and "bluetooth" -> 1 in the same boot.
  SpringBoard has 12 parked threads and blk 0 (none blocked in a receive), its last eight kernel
  calls are all mach_port_is_connection_for_service (72 such calls over the boot, both ports it
  asks about its own), and its last peer exchange is a bluetoothd instance handing it a receive
  right ("receive right of port 41551 arrives in task 3 (pid 24) as 0x61303") while SpringBoard
  sends its display configuration back to that instance. The boot's last line is BlueTool's
  AppleBCMWLANBusInterfacePCIe -> 0, which is the deliberate drop(tree, "wlan") in
  tools/fwprep/registry.go, so that line is expected and is not a lead.
- this change: an IOKit match that finds nothing names the nodes nearby, up to six whose names
  contain the asked-for name or are contained by it, each with its parent, plus the total node
  count. That tells a transport the registry never got from one filed under another parent, which
  is the marconi-bt question.
- 7795078, run 48940916822: the registry holds 336 nodes and nothing near the Bluetooth transport
  ("near: none of 336" for marconi-bt), so that node is absent outright, not filed elsewhere. That
  is the deliberate drop(tree, "wlan") at work: with no Wi-Fi chip emulated there is no combo
  transport to publish, and BlueTool and bluetoothd churn is a consequence of that decision, not a
  porting gap to close. That boot froze early (6,755 lines, 10 watchdog dumps, SpringBoard at 31
  receives), so it says nothing about the Home Screen. Across the two boots, the guest notify
  self-test separates notifyd from SpringBoard: in run 48939403652 the whole chain ran ("test:
  registering", "test: registered", "test: posted", "test: delivered") and the marker still never
  fired, so notifyd delivers and SpringBoard never posts com.apple.springboard.finishedstartup;
  in 48940916822 it stopped at "test: registering" because that boot was frozen.
- this change: the parked-thread list for SpringBoard leads with the main thread (marked !), shows
  sixteen threads instead of twelve, and for a thread parked on a futex that belongs to a port
  prints that port's owner and queued count. The twelve-thread list had hidden the main thread
  behind worker threads in every boot so far, and only one thread ever carried a port tag
  (port5119.seq), so which port SpringBoard's main thread waits on was not in the log.
- 28f73c0, run 48942834289: that boot froze in its first fifteen seconds, so the status dump never
  ran at all (not one "boot: waits" line in 17,140 lines, with 10 watchdog dumps), and the new
  thread detail was not exercised. SpringBoard was pid 23 at 110 receives when the log stopped, and
  the boot's last line is lsd taking a receive right ("receive right of port 12341 arrives in task
  26 (pid 48) as 0x5d03 (queued 0)"). Two of the last three boots have frozen like this, and a
  frozen boot also stops the status dump from printing, so the freeze now hides the very dump that
  would answer the SpringBoard question.
- this change: the watchdog dump prints ikernel's own threads, up to twenty-five parked ones, with
  the name, the host state, the syscall and the address each waits on, and for a futex that belongs
  to a port the port id, its owner and its queued count. A freeze is one of the kernel's own
  threads holding a lock that another waits for, and these lines name the pair.
- 35d8e12, run 48944857594: the own-thread lines print, but they name the wrong process and the
  deadlock pair is still not visible, because /proc/<tid>/comm carries the host thread's name and
  our guest threads carry the name of whoever created them. Quoted from that boot's first dump:
    ikernel: watchdog: own thread 4713 ikernel:S:98@0xff807c6d4010
    ikernel: watchdog: own thread 4907 launchd:S:98@port1497.seq(owner -1 queued 0)
    ikernel: watchdog: own threads parked 11 (why: no log line for 15s: the boot is frozen, not quiet)
  Two of the eleven (4713 and 4721) wait on the same address, and none of the eleven is named
  SpringBoard although the guest had fifty processes. That boot froze as well (19,507 lines, 10
  watchdog dumps, no status dump at all), and its SpringBoard main thread had reached only
  "mach_msg2_trap" when logging stopped.
- this change: an unfair-lock wait and an unfair-lock wake inside SpringBoard are logged with the
  calling thread's id, the address, the lock word, the owner thread id decoded from the word
  (value >> 2, the tid thread_selfid returns here), and every wake with how many waiters it woke.
  Four boots end SpringBoard's main thread in ulock_wait on 0x1dda0de98 with different lock words,
  and one boot with these lines says whether the holder is a live thread of the process or one that
  left the lock behind, and whether any wake ever reaches that address.
- ae9c58d, run 48946989845: the lock lines answered it, and the answer moved the question. That boot
  ran 93,531 lines with 15 status dumps and only 6 watchdog dumps, so it did not freeze early.
  SpringBoard's main thread waited once, and nothing ever woke it:
    ulock wait pid 24 tid 5281 addr 0x1dda0de98 value 0x1d02 owner 1856 type 2 timeout 0 ns
  That is the only line in the whole boot naming 0x1dda0de98 apart from status dumps: no "ulock
  wake" for it ever arrives, and there is no "done" line for that wait. Every wait that did finish
  returned "left 0". Traced across the boot: 67 waits, 66 wakes, 9 completions, lock words 0x1002,
  0x2602, 0x1d02, 0x6502, 0x6802, and completions whose word moved to 0x2603 and 0x1d03. Read
  against Apple's own source (xnu-12377.121.6, bsd/sys/ulock.h and bsd/kern/sys_ulock.c), the word
  is a mach port name with the low two bits as flags: ulock_owner_value_to_port_name(value) is
  ipc_entry_name_mask(value), i.e. value | 0x3, and ulock_wait resolves that name in the calling
  task to the owner thread (ulock_resolve_owner -> port_name_to_thread) and answers EOWNERDEAD, or
  ESRCH when the name is dead, instead of waiting when it cannot. So 0x1d02 is name 0x1d03 with the
  lock bit clear and the waiters bit set, and our wait blocked on it where XNU would have resolved
  the owner first.
- this change: the traced wait logs the name XNU would resolve (value | 0x3), whether that name is
  known in the task, its owner pid, whether it is a port set and how many messages are queued on
  it, so one boot says whether SpringBoard's lock word names a live thread of its own process or a
  name that no longer means one. The pid-keyed waiters table is held back for its own commit: the
  collision is real (the table is keyed by address only, so two processes that map the same image
  count each other's waiters), but every completed wait in this boot returned left 0, so it is not
  what this lock is waiting on.
- 1ca7579, run 48949287132: the traced wait named the owner, and "known" does not separate a live
  thread port from anything else:
    ulock wait pid 26 tid 4778 addr 0x1dda0de98 value 0x2602 owner name 0x2603 known 1 owner pid -1 set 0 queued 0 type 2 timeout 0 ns
  Every lock word in that boot resolved the same way (0x1003, 0x2603, 0x6603, 0x6703, 0x6803,
  0x3403: known, owner pid -1, not a set, nothing queued), and owner pid -1 is what a thread port
  looks like here, because a thread's receive right is the kernel's and the task holds only a send
  right. That boot froze (51,571 lines, no status dump). Apple's source settles the rule
  (bsd/kern/sys_ulock.c, sys_ulock_wait2): with set_owner, the kernel resolves the name out of the
  lock word and returns EOWNERDEAD only when it "wasn't actually a thread port", and deliberately
  does not bail on MACH_PORT_DEAD ("to avoid blowing up the no-tsd pthread lock").
- this change: do_ulock_wait resolves the name in the lock word for UL_UNFAIR_LOCK and answers
  EOWNERDEAD when that name is a live port that is not a thread's, or no name at all; a dead name
  and a live thread port block as before, as XNU does. The traced wait line carries the state, so
  the next boot says which case SpringBoard's lock word is in.
- a807984, sample 1 of 2, run 48951187295: froze (35,185 lines, no status dump). 36 of 36 traced
  unfair-lock waits were "thread port state 0" (a live thread's port), zero EOWNERDEAD lines, and
  there is no wait at 0x1dda0de98 at all: SpringBoard never reached the lock in that boot.
- a807984, sample 2 of 2, run 48953274721: froze as well (60,084 lines, no status dump), and this
  one did reach the lock:
    ulock wait pid 23 tid 4860 addr 0x1dda0de98 value 0x3102 owner name 0x3103 known 1 owner pid -1 set 0 queued 0 thread port state 0 type 2 timeout 0 ns
  State 0 is a live thread's port, so the lock word names a thread of SpringBoard that still exists,
  and XNU would block there too. 82 of 82 traced waits in the boot were state 0 and there is not one
  EOWNERDEAD line. So EOWNERDEAD is not what this lock needs: the holder is alive and never
  releases, and the fix stays only because it corrects a real divergence from XNU (a word naming a
  non-thread port must not sleep). SpringBoard's main thread again ends at
  "ulock_wait(0x1000002, 0x1dda0de98, 0x3102, 0)" and finishedstartup never appears.
- this change: the frozen dump lists each guest process's parked threads, read from
  /proc/<host_pid>/task, main thread first, up to six, with the syscall, the address, and for a
  futex that belongs to a port the port, its owner and its queued count. The dump read
  /proc/self/task before, which holds only the caller's own threads: every guest process is its own
  host process, so it listed launchd's threads under launchd's name and never showed SpringBoard's,
  and a frozen boot could not say which guest thread was parked where.
- 44f2d5a, run 48955094296: froze at 12,017 lines, and the dump is readable for the first time.
    ikernel: watchdog: pid 24 SpringBoard task 3 host 4613 exited 0 wait 0x1a03 recvs 35 mig 3405
    ikernel: watchdog: pid 24 SpringBoard thread 4613!:S:98@port873.seq(owner 24 queued 0)
    ikernel: watchdog: pid 24 SpringBoard thread 4613 blocked receiving on 0x1a03: known, owner pid 1, queued 1
  So the main thread, marked !, waits on port 873, a port SpringBoard itself owns, with nothing
  queued on it. Across the whole first dump, 29 processes and their threads pile onto a handful of
  addresses: 26 threads on 0x74de4c, 25 on 0xff663c2d4014, 23 on 0x3, 20 on 0xff65eb201010. 0x74de4c
  is a fixed address in the shared arena (shm.h: the arena is mapped before fork and inherited at
  the same address in every guest process), so that pile is one shared lock with a queue on it, not
  per-process waits.
- b30879c, this change: the dump names the two shared locks by address, the IPC lock and the process
  table's, and prints the owner thread id held in the lock word (shm::Lock's word is the owner's
  tid), so a frozen boot says who holds the lock everyone is queued on instead of only who is
  queued.
- b30879c, run 48957153480: froze at 13,227 lines, and the dump named the locks everyone queues on.
    ikernel: watchdog: pid 1 launchd thread 5043!:S:98@ipc lock(owner tid 2147488763)
    ikernel: watchdog: pid 23 SpringBoard thread 5089!:S:98@process table lock(owner tid 2147488707)
  Nineteen threads in that dump queue on the IPC lock (word 2147488763 = FUTEX_WAITERS | tid 5115) and
  four on the process table's (word 2147488707 = FUTEX_WAITERS | tid 5059). Neither 5115 nor 5059
  appears anywhere in the dump as a parked thread, so the holder is not one of the threads waiting.
- this change: every lock line now says what that owner id is now: gone, or alive with the comm and
  thread group of whoever holds the id. shm::Lock's own recovery takes the lock when a 100 ms wait
  times out and thread_alive(owner) is false (shm.cpp), so two readings are left and this line
  separates them: an owner that is gone means the recovery is not firing, and an owner id alive under
  a different program means the id was reused after the holder died, which thread_alive cannot tell
  from a live holder.
- 048c546, run 48959347446: froze at 69,674 lines, and the owners are alive, both in launchd:
    ikernel: watchdog: pid 25 configd thread 4853:S:98@ipc lock(word 0x80001364, owner tid 4964 alive as launchd in tgid 4761)
    ikernel: watchdog: pid 1 launchd thread 4764:S:98@process table lock(word 0x800012a7, owner tid 4775 alive as launchd in tgid 4761)
  So neither lock is a stale word: two live launchd threads hold the ipc lock and the process table
  lock and never let go, and every other process in the boot sits behind one of them. Neither owner
  id is in launchd's six listed threads (the dump caps a process at six), and a third address,
  0x74de4c, has its own queue (thread 4772 of launchd waits there), which is the arena's own lock.
- this change: a lock line now carries what its owner is doing at that moment: alive or gone, its
  comm and thread group, its host state, and the syscall it is in, with a futex address named as the
  ipc lock, the process table lock, the arena lock or a port's futex. A holder that is itself parked
  on another shared lock is the edge of the deadlock, and this is the line where the cycle can be
  read instead of guessed. The arena lock is named in the parked-thread lines too.
- b89413d, run 48961364292: the cycle is in the log, and it is a lock order, not a mystery. Quoted
  from the first dump (word 0x8000130d is the process table lock with the waiters bit, 0x80001bb9
  the IPC lock):
    pid 1 launchd thread 4868:S:98@process table lock(word 0x8000130d, owner tid 4877 alive as launchd in tgid 4863 (S, parked on the ipc lock))
    pid 26 powerd thread 4995:S:98@ipc lock(word 0x80001bb9, owner tid 7097 alive as launchd in tgid 4863 (S, parked on the process table lock))
  A launchd thread holds the process table's lock and waits for the IPC lock; another launchd thread
  holds the IPC lock and waits for the process table's. Everything else in the boot queues behind
  one of those two. That boot did not freeze in its first fifteen seconds either: 109,324 lines and
  only 7 watchdog lines, so the deadlock happens later in a boot that got further.
- this change (the fix): the IPC side no longer takes the process table's lock. Every proc::info_of_pid
  call in ipc.cpp (16 of them) was for a comm name in a log line, and each one took the table's lock
  while the caller held the IPC lock, which is the ipc -> process-table edge of the cycle.
  proc::info_of_pid_nolock reads the same fields without that lock, so the edge is gone and the
  remaining direction (a process table holder waiting for the IPC lock) can always be satisfied.
- 94938ae, samples 1 and 2 (runs 48963808549 and 48965971424): both boots ran without a freeze.
  116,398 and 117,253 lines, "watchdog: no log line" count 0 in each, 40 status dumps each, where
  every recent boot froze inside its first fifteen seconds. The cycle itself cannot be shown absent
  (no dump means no lock lines), but the boot now runs its whole ten-minute window with every
  process alive. SpringBoard is unchanged in both, and identical to before the fix:
    boot: waits ... 24:SpringBoard w 0 r 1557 m mach_port_is_connection_for_service ... th 4967!:S:98@0x1dda0de98 th 4988:S:98@0x74de4c ... th 5072:S:98@port3206.seq(owner 24 queued 0) ... blk 0
  Main thread on 0x1dda0de98, a second thread on 0x74de4c, a third on its own port with nothing
  queued, finishedstartup never posted, and its own log still stops at the same five lines.
- this change: a thread port carries its thread's id in its data slot (kobject_port(kThread, ...) at
  every creation site), thread_port_state hands that id back, and the traced unfair-lock wait prints
  what the owner thread is doing at that moment, read from /proc. The lock word is a port name, so
  this is what turns "held by a live thread" into "held by thread N, which is parked on X".
- 951dcca, run 48968466735: no freeze again (117,509 lines, watchdog count 0, 40 status dumps) and
  the lock's holder is the thread that is waiting on it:
    ulock wait pid 24 tid 4592 addr 0x1dda0de98 value 0x3002 owner name 0x3003 ... thread port state 0 owner owner tid 4592 alive as SpringBoard in tgid 4592 (R, in syscall 63) type 2 timeout 0 ns
  The port in the word resolves to thread 4592, which is the caller. It is the only event on that
  address in the whole boot: one wait, no wake, no completion, and the same shape in every boot
  (0x1d03, 0x2603, 0x3103, 0x3003 all resolved to the waiting thread's own port).
- this change (the fix): Apple's ulock_resolve_owner resolves the owner with
  PORT_INTRANS_THREAD_NOT_CURRENT_THREAD, so a thread that waits on a lock whose word names itself
  is answered EOWNERDEAD rather than sleeping; that is the only recovery a non-recursive lock has
  from its own thread holding it. do_ulock_wait now does the same: if the owner the word names is
  the calling thread, it returns EOWNERDEAD instead of parking.
- d4cb09d, sample 2 of 2, run 48972839206: the boot died. "ikernel died before the guest reported
  Home Screen readiness (status 133)", 1,329 log lines, no status dump, no SpringBoard line at all,
  so the 34 startup lines and the main-CADisplay failure did not repeat because SpringBoard never
  got that far. The last lines of that boot:
    ikernel: pid 22 send id 0x40000388 to 0x1903: invalid dest (dead name, was port 14)
    ikernel: pid 22 (xpcproxy) exits status 0x4200 after 8 kernel calls, last first: host_get_special_port_from_user <- task_set_special_port_from_user <- mach_ports_lookup <- ? <- semaphore_create
  Status 133 is 128 + SIGTRAP, so the kernel process itself was killed by a trap about fifty seconds
  in. So the two samples of this commit disagree: one ran its whole window and got SpringBoard
  further than ever, the other died early.
- this change: the thread-port tid moves out of Port::kobj_data into a side table. kobj_data is
  handed to MIG as a request's kobj_data for every kobject port (ipc.cpp, the kdata path), so a tid
  there would change what thread routines receive; that is a risk this commit removes without
  losing the naming. Whether it is what trapped in sample 2 is not established, and the next boot
  is the test.
- d4cb09d, samples 1 and 2 side by side: the death is a race on identical code, and it is our bug.
  The dying boots carry a crash report that names it (run 48972839206, and again on e075acb in run
  48973662950):
    ikernel: guest breakpoint (brk) (/sbin/launchd pid 1): signal 5 code 1 pc 0x1e6dd4244 lr 0x1e6dcf02c
    frame  0 0x1954b5858 ... frame 14 0x1e6e65b7c
    libsystem_platform.dylib's message: BUG IN CLIENT OF LIBPLATFORM: os_unfair_lock is corrupt, or owner thread exited without unlocking
  So launchd does not die at random: libplatform resolved an owner out of a lock word, found that
  thread's port dead, and aborted launchd on purpose. A thread port that dies under a live thread,
  or a thread that exits holding a lock, is on our side of the line.
  The measurement that separates the boot that lived from the two that died: in 48970930776 port 14
  dies at line 6,638 with 259 send rights and xpcproxy never exits (zero "xpcproxy) exits status",
  it execs into its service); in 48972839206 and 48973662950 port 14 dies at lines 1,321 and 1,311
  with 9 and 10 send rights, about thirty lines after xpcproxy starts, and xpcproxy then sends to
  that dead name and exits 0x4200 before launchd's brk. The failed send is a symptom of the early
  port death, not its cause.
- e075acb, this change: kobject_destroy logs a thread port's death with the tid it belonged to,
  whether that thread is STILL RUNNING or gone at that moment, and the port's send-right count, so
  the next boot names the thread whose port dies under a lock instead of leaving libplatform's
  sentence as the only evidence.
- Revert of d4cb09d, on top of 28c7273: the self-owner branch is gone, e075acb and the thread-port
  death probe stay. The reason it is a revert and not a tune, from Apple's own user space
  (apple-oss-distributions/libplatform, src/os/lock.c): _os_unfair_lock_lock_slow treats EOWNERDEAD
  from __ulock_wait2 as corruption and calls _os_unfair_lock_corruption_abort(current) (case
  EOWNERDEAD, lock.c:594), which prints "os_unfair_lock is corrupt, or owner thread exited without
  unlocking" whenever the value is in 0x200..0x40000 (lock.c:511). So on Apple a non-robust
  os_unfair_lock can never survive an EOWNERDEAD return: the client aborts. libplatform also checks
  OS_ULOCK_IS_OWNER before it ever waits (lock.c:580, _os_unfair_lock_recursive_abort), so a lock
  whose word names the calling thread never reaches the kernel on a real device.
  Run record, for the timeline: 48970930776 and 48972839206 are both head=d4cb09d, and
  48973662950 is head=e075acb. The same commit lived once and died twice.
- c72d285, sample 1 of 2, run 48975098936 (the reverted tree): ran its whole window. 116,735 lines,
  0 watchdog lines, "Timed out waiting for the guest to report Home Screen readiness" and "ikernel
  exit status 137" (the step's own kill), no "os_unfair_lock is corrupt" line, no crash report.
  Against the two deaths: port 14 never dies here at all (no line in 116,735), xpcproxy starts at
  line 1,082 and never exits (zero "xpcproxy) exits status"), and launchd's abort is absent.
  SpringBoard back to its five lines, so the 34-line run did not repeat.
- The probe earned its place: 98 "kills thread port" lines, 97 of them naming a thread that is
  STILL RUNNING, e.g.
    ikernel: pid 1 (launchd) kills thread port 5 (name 4099) of tid 4766, that thread is STILL RUNNING, 1 send rights
  which is exactly the state libplatform cannot survive: it resolves a lock word's owner to a
  thread port, finds it dead, and aborts.
- this change: the kill line now also carries who made the port and in which slot generation, plus
  the thread group that tid lives in now, and says which of three things it is: "this thread's own
  port", "a REUSED tid (that tid is another process's thread now)", or "a recycled slot (stale
  entry)". No fix in this commit, only the discriminator.
- 7510f39, run 48979650761: the discriminator ran, and its verdict is wrong. 117,108 lines, no
  "os_unfair_lock is corrupt" line, no crash, "Timed out waiting..." and "ikernel exit status 137"
  at the window's end, SpringBoard back to five lines, 95 kill lines - and all 95 said "a REUSED
  tid". They cannot all be that, and the line shows why:
    pid 3 (fsck_apfs) kills thread port 59 (name 7939) of tid 5332 made by pid 3 in slot gen 1 (now gen 1, tid now in tgid 5332): a REUSED tid ...
  "made by pid 3" is a GUEST pid (proc::self_pid) and "tgid 5332" is a HOST pid from /proc, so the
  two were never comparable: the verdict compared 3 with 5332 and called every port reused.
- this change: the creating process is recorded as its host pid (getpid), the number /proc
  reports, so the three verdicts mean what they say. No fix yet: the fault is still unknown,
  because the instrument that was to name it was measuring two different things.
- 7034f7e, run 48981496607: real verdicts at last, and they point somewhere unexpected. 116,459
  lines, no corrupt-lock abort, SpringBoard five lines, 95 kill lines:
    94 "this thread's own port", 1 "a REUSED tid"
    ikernel: pid 3 (fsck_apfs) kills thread port 59 (name 7939) of tid 5725 made in host pid 5725, slot gen 1 (now gen 1, tid now in host tgid 5725): this thread's own port, thread is STILL RUNNING, 1 send rights
    ikernel: pid 47 (mediaserverd) kills thread port 24655 (name 488451) of tid 6328 made in host pid 5943 ... a REUSED tid ..., thread is gone
  So the common case is a process killing a thread port whose thread is still running, in its own
  process, which is what a thread tearing its own port down on the way out looks like from here -
  but the line cannot yet tell that apart from a thread killing another thread's port, which is the
  fault that matters.
- this change: the kill line carries the killing thread's id and says whether it is "the port's own
  thread" or "ANOTHER THREAD". Without that the 94 same-process kills cannot be separated into
  ordinary teardown and a cross-thread kill under a live thread.
- c526447, run 48982868733: the fork is settled. 117,562 lines, no corrupt-lock abort, SpringBoard
  five lines, 97 kill lines: 82 "killer is ANOTHER THREAD", 15 "killer is the port's own thread".
    ikernel: pid 3 (fsck_apfs) thread 4578 kills thread port 60 (name 8195) of tid 4576 made in host pid 4576, slot gen 1 (now gen 1, tid now in host tgid 4576): this thread's own port, killer is ANOTHER THREAD, thread is STILL RUNNING, 1 send rights
    ikernel: pid 38 (fseventsd) thread 4673 kills thread port 1301 (name 10755) of tid 4618 made in host pid 4618 ... killer is ANOTHER THREAD, thread is STILL RUNNING
  So the fault is the one that matters: a live thread's port is killed by a different thread, which
  is exactly the state libplatform cannot survive, because it turns a live thread into a dead lock
  owner.
- this change (the fix): kobject_destroy leaves a thread port alone when the thread it belongs to is
  still running and the killer is not that thread. The port then dies with its thread, on that
  thread's own bsdthread_terminate, or with the task. The kill line says so when it declines:
  ": NOT killed, its thread still runs".
- 556ae5b, samples 1 and 2, runs 48985330696 and 48986699892 (the fix): both boots ran their whole
  window and neither shows the fault the probe was built for. 114,222 and 118,056 lines, no
  "os_unfair_lock is corrupt" line, port 14 never dies, xpcproxy never exits, SpringBoard five
  lines, and the mechanism moved: 56 kill lines with 39 declined in the first, 96 with 80 declined
  in the second, against 82 cross-thread kills before the fix. What it does not do is separate the
  fix from the revert, because the two boots of c72d285 were also clean on all three markers.
- 556ae5b also moved the question. SpringBoard's main thread does not stop after its five log
  lines: it keeps calling the kernel for another 34,000 lines and its last call is ulock_wait on
  0x1dda0de98 (log line 49795). The owner in that word is not the main thread, which is what
  earlier boots were read as saying:
    ulock wait pid 23 tid 4667 addr 0x1dda0de98 value 0x2602 owner name 0x2603 known 1 owner pid -1
    ... thread port state 0 owner owner tid 4692 alive as SpringBoard in tgid 4667 (S, parked on
    0xb400ffa08a60be7c) type 2 timeout 0 ns
  tid 4692 is a libdispatch worker whose own last call was workq_kernreturn, so it is idle. Either
  that worker went to sleep holding an unfair lock, or name 0x2603 is a recycled port name and the
  owner it resolves to is the wrong thread. thread_port_state() returns the port's recorded tid
  with no generation check (ipc.cpp:2508), so the second cannot be ruled out.
- this change (instrument): kobject_port logs every thread port SpringBoard creates, with its name,
  its tid and its slot generation, next to the kill line that already logs its death. A name that
  appears twice then names two threads on the record, and the recycled-name question above is
  answered by grep instead of by argument. No fix in this commit.
- 3a763b9, run 48989152172 (the ledger): the ledger answered it, and not where the four kernel gaps
  pointed. 116,546 lines, no corrupt-lock line, "port 14 dies" zero times, xpcproxy never exits,
  SpringBoard five lines, 95 kill lines with 79 declined. Ten thread ports created, and every
  owner attribution the log makes agrees with the ledger (0x1d03 made for 4903 and resolving to
  4903, 0x2603 for 4927, 0x7203 for 5192), so name-to-thread resolution is sound. Name 0x2603 was
  created once, so no recycling there.
- The park moved to the front: SpringBoard's main thread stops in ulock_wait on 0x1dda0de98 with a
  word that names ITSELF, and there is no "done" line for it:
    [4903] > ulock_wait(0x1000002, 0x1dda0de98, 0x6802, 0)
    ulock wait pid 24 tid 4903 addr 0x1dda0de98 value 0x6802 owner name 0x6803 known 1 ...
      owner tid 4903 alive as SpringBoard in tgid 4903 (R, in syscall 63) type 2
  The ledger says 0x6803 was created for tid 4903, which is the thread that is waiting.
- That raised the question of why libplatform did not catch it: it aborts before it waits when the
  word names itself (libplatform src/os/lock.c:575, OS_ULOCK_IS_OWNER at 435-441, and the comment
  there assumes every thread port value is one stable number). It did not catch it because a thread
  here has SEVERAL thread ports: the ledger lists seven for tid 4903 (0x1003, 0x1d03, 0x6803,
  0x6e03, 0x6f03, 0x7003, 0x7103). mach.cpp:127 reused the cached name only while that name still
  held a reference and made a new port otherwise, so the name cached as "self" and the name written
  into the lock word diverge. XNU never does this: thread_self_trap returns a send right for the
  thread's one self port every time (osfmk/kern/ipc_tt.c:1302, retrieve_thread_self_fast at 1235).
- this change (the fix): a thread port is a fixed kernel object, so its name survives the guest
  releasing its last send right for it, and thread_self_trap keeps returning the same name for the
  same thread. The ledger stays, so the fix is visible in it: a tid should appear once, not seven
  times. If the guest really is taking a lock recursively, the park should become libplatform's
  named abort ("Trying to recursively lock an os_unfair_lock") instead of a silent stop, and that
  abort is the next thing to read rather than a failure of this change.
- d9e7a80, run 48991888371, sample 1 of 2: no change, and the instrument is what was wrong. 11
  thread ports, still several under one tid, so the fix's premise was never established: the tid on
  a ledger line is the tid of the thread that MADE the port, and for a spawned guest thread that is
  the one calling pthread_create (threads.cpp:50), not the new thread. "Seven thread ports for one
  thread" was a misreading of my own line, and the split-identity reading of the park goes with it.
  The park is not self-owned in this boot either:
    ulock wait pid 24 tid 4670 addr 0x1dda0de98 value 0x3002 owner name 0x3003 ... owner tid 4776
      alive as SpringBoard in tgid 4670 (S, parked on 0xb400ffebf2a08a1c) type 2
  0x3003 is the port the ledger made for tid 4776, a different thread, and that thread is itself
  parked. Markers: 118,095 lines, no corrupt-lock line, "port 14 dies" zero, xpcproxy never exits,
  SpringBoard five lines, 95 kill lines with 79 declined. No recursive-lock abort either, so the
  louder failure this change predicted did not happen and that theory is dead.
- Two boots in a row now stop the same way: the main thread waits for a lock held by another
  SpringBoard thread which is itself parked (4692 in one boot, 4776 in the other). "The owner is
  asleep" is not an answer; the owner's own park is.
- this change (instrument): the ulock line carries one level of the chain - the address the owner
  is parked on, the word at that address, the thread that word names - and a spawned thread claims
  its thread port when it starts, so the ledger's tid names the thread the port belongs to instead
  of the one that created it. No fix in this commit.
- bd8e5a1, run 48996098258: the instrument worked and the shape changed. 116,603 lines, no
  corrupt-lock line, "port 14 dies" zero, xpcproxy never exits, SpringBoard five lines, 94 kill
  lines. The claimed-tid lines are there and they differ from the creator's:
    thread port 1237 name 0x1d03 tid 4849 gen 1 claimed by its thread
    thread port 1430 name 0x2603 tid 4911 gen 1 claimed by its thread
- The kill lines changed with them, and this is the correction that matters most: 94 kill lines,
  every one "killer is the port's own thread", ZERO "killer is ANOTHER THREAD", and zero declined.
  With the owner recorded correctly there is no cross-thread thread-port kill left to explain, so
  the 82-of-97 reading that 556ae5b was built on was the same creator-tid artifact, and that fix's
  decline branch never fires. It stays in (it is correct and harmless) but it was aimed at a ghost.
- The park, at line 40319, with the holder's park named for the first time:
    [4816] > ulock_wait(0x1000002, 0x1dda0de98, 0x2602, 0)
    ulock wait pid 24 tid 4816 addr 0x1dda0de98 value 0x2602 owner name 0x2603 ... owner tid 4911
      alive as SpringBoard in tgid 4816 (S, parked on port 5965's seq futex) type 2
  The main thread waits for a lock held by tid 4911, and tid 4911 is blocked RECEIVING on port 5965,
  which SpringBoard itself holds and nothing has written to (owner 24, queued 0). Not a lock cycle:
  a lock held across a receive that never completes. tid 5130 waits on a second lock with the same
  holder (line 9632, 0x1dda6ee88).
- this change (instrument): when the holder of a lock is parked on a port's arrival futex instead of
  on another lock, the chain says so - port id, owner pid, queued count - because "the holder is
  blocked receiving" and "the holder is waiting for another lock" are different questions. No fix.
- 5bbb23a, run 48999082933: the chain instrument works and it reproduced bd8e5a1 exactly, so the
  reading now has two samples. 117,556 lines, no corrupt-lock line, "port 14 dies" zero, xpcproxy
  never exits, SpringBoard five lines, 99 kill lines.
    ulock wait pid 26 tid 4791 addr 0x1dda0de98 value 0x2602 owner name 0x2603 ... owner tid 4885
      alive as SpringBoard in tgid 4791 (S, parked on port 3602's seq futex) type 2 ...;
      owner parked receiving on port 3602.seq (owner pid 26 queued 0)
  The main thread waits for a lock whose holder is blocked receiving on a port SpringBoard owns with
  nothing queued. Two more instances in the same boot (line 34717, holder receiving on port 822;
  line 38052, holder receiving on port 15738), so several threads hold locks across blocking
  receives at once.
- The same blocking call stalls both boots, which is what makes it a finding rather than a sample:
    sb send id 1073741824 to port 10766 recv ? pid -1 task -1 CPX@|root|bplist17|
      -getServerStoreBlockingWithCompletionHandler:||...|replysig|...|sequence      (bd8e5a1, 17657)
    sb send id 1073741824 to port 10791 recv ? pid -1 task -1 CPX@|root|bplist17|
      -getServerStoreBlockingWithCompletionHandler:||...|replysig|...|sequence      (5bbb23a, 17664)
  In both, the destination reads "recv ? pid -1 task -1" because the receive right is still in
  transit to lsd, and in both the right arrives at lsd with the message already queued (17670,
  "as 0xb503 (queued 1)"). In both, nothing ever sends to SpringBoard's reply port, so the call
  never returns and the calling thread holds a lock while it waits.
- What is still unknown: whether lsd takes that message. The take line only prints for launchd,
  SpringBoard and bluetoothd by name, so its absence for lsd was never evidence either way.
- this change (instrument): a message that arrives on a port with no receiver is logged with its
  queue depth and send rights, and lsd joins the list of processes whose takes are logged. One boot
  then says whether the message is stuck on the port or was taken and never answered. No fix.
- 760c723, run 49063288037: the take logging paid off and then caught itself. 137,832 lines (up from
  ~117,000 because lsd's takes are now in the log), no corrupt-lock line, "port 14 dies" zero,
  xpcproxy never exits, SpringBoard five lines.
  - The no-receiver line fired 4,570 times across 4,433 ports, almost always at depth 1 (4,460 at 1,
    68 at 2, then a tail to 8). Our message is the ordinary case:
      ikernel: port 10237 has no receiver: msg id 0x40000000 from pid 24 queued, 1 now queued, 2 send rights
  - lsd took the endpoint message and the right arrived with the call already queued:
      ipc: receive right of port 10237 arrives in task 31 (pid 53) as 0xac03 (queued 1)
      ipc take: lsd pid 53 takes id 1999646836 on name 0x8303 from pid 24
    and no take on 0xac03 appears. But that absence is not yet evidence, because of the next line.
- The instrument's own blind spot: the take line printed the name the receiver passed, and when that
  name is a PORT SET it names the set, not the port the message came off. So a take through a set
  reads as no take at all, and "lsd never drained it" cannot be asserted from it. The receive right
  of the blocking call did reach lsd, the message was queued on it, and lsd kept working afterwards.
- Also worth recording: the requested change was "make lsd receive on the port the message is queued
  on". That is not a kernel decision to make - lsd is Apple's binary and chooses its own receive
  target - so what went in instead is the corrected instrument, which is the only thing that can
  answer the question as asked.
- this change (instrument): the take line prints the port id the message actually came off, and says
  when the receive name was a port set. No fix.
- this change (workflow only, no boot behaviour): the boot job now compresses the full
  $RUNNER_TEMP/ios16-launchd.log and uploads it as an artifact named
  ios16-bootlog-<commit sha>-run-<run id>, printing the raw size, the line count and the compressed
  size in the step log. Nothing about the run changes: the same command line, the same window, the
  same early-exit conditions. One thing to keep in view: ikernel is still started with
  "--only SpringBoard", which is a filter inside the kernel, so the file is everything the kernel
  emitted under those flags and not everything it could emit. Dropping that flag would change the
  boot (more lines, more time in the log path) and is a separate decision.
- be639b8, run 49065651248: the build fix worked, the boot ran, and the artifact is real - the
  compressed whole log is 722,217 bytes for 138,126 lines, named for the commit and the run.
  Markers: no corrupt-lock line, "port 14 dies" zero, xpcproxy never exits, SpringBoard five lines.
  - Counts, not absences: 36,298 take lines, every one carrying the member port, 0 taken through a
    port set. 4,734 no-receiver messages across 4,589 distinct ports.
  - Port 10839, the port the blocking getServerStoreBlockingWithCompletionHandler call was queued
    on, appears in no take line at all and in no park line either ("port10839" zero times in the
    log). lsd took the endpoint and never read the port.
  - The test that mattered: of the 4,589 ports that received with no receiver, 321 were later taken
    off by their new owner. So installing a receive right over a port that already holds a message
    works, and it works 321 times in one boot. The fix that was queued for this boot - wake the
    receiver when a right installs - is therefore not needed, and it was not dispatched. XNU agrees:
    ipc_right.c installs the right and hands back a name; the messages never left the port's own
    queue, so the next receive finds them.
- this change (instrument): lsd joins the processes whose receives are logged by name and whose
  too-large refusals are logged, and a receive that finds nothing now says so with the queue depth,
  the send rights and the options. One boot then separates "lsd never asks for that port" from "lsd
  asks and our kernel refuses it". No behaviour change.
- 5844bb0, run 49067119704: the fork is answered and it is the third world. 145,347 lines, no
  corrupt-lock line, "port 14 dies" zero, xpcproxy never exits, SpringBoard five lines.
  - The blocking call went to port 10329, which lsd holds as name 0xb203. The right was installed
    four lines BEFORE the send this time, so the destination read "recv lsd pid 49" and the
    in-transit window played no part.
  - lsd never receives on it: no take on port 10329, no "ipc too large" for it, no "ipc nothing"
    for it, and 0xb203 appears in 30 lines in the whole boot, none of them a receive by lsd.
  - lsd's own receives are all elsewhere: 97 found-nothing lines on 0x2c03 (87), 0x2a03 (9) and
    0x2803 (1), and 4,074 too-large refusals, all on other names. So lsd is receiving happily and
    simply never reads the port the endpoint arrived on.
- That moves the question to set membership: if lsd's receives are all on a small number of names,
  the endpoint port has to join a set (or be named) that lsd waits on, and it does not appear to.
- this change (instrument, bounded at 4,000 lines): every pset join, move and leave is logged with
  the set, the member port, both owning pids and the member's queue depth at that moment, and a set
  scan that finds a message logs the membership it examined and the port it chose. No behaviour
  change.
- f18e1ca (process, not port): two build failures in a row from the same class of mistake - a
  member access written on a reference as if it were a pointer - both discovered only in CI, because
  this box is x86_64 and the kernel is aarch64-only: the compiler stopped inside signals.h on
  mcontext_t fields that exist only there, before reaching a line of our own code. scripts/
  syntax-check.sh stubs the aarch64 ucontext layout only (same offsets, so the kernel's own
  static_asserts still hold), leaves every other header real, and runs g++ -fsyntax-only over the
  eight sources this port changes: ipc, mig, mach, bsd, proc, threads, shm and iokit. Proven by
  putting the broken line back: it fails with the same error CI gave, at the same line, in 2.4
  seconds. signals.cpp, loader.cpp and path.cpp are outside it (HWCAP_PACA and headers this box
  lacks), which is stated in the script rather than hidden.
- c9aa770, run 49070239091: the set question is answered and the answer is "not a set". The
  blocking call used port 10650, no pset join, move or leave names it, only three pset lines in the
  boot involve lsd at all, and none of the 1,645 set scans examined it. It did not need to: lsd
  received on it directly and took the message.
    18130: ipc: receive right of port 10650 arrives in task 32 (pid 54) as 0xa903 (queued 1)
    18139: ipc take: lsd pid 54 takes id 1073741824 on name 0xa903 from pid 24 (port 10650)
  So "lsd never reads the port" was true in two boots and false in this one, which makes the
  delivery path sound and the variance the thing to explain. The stall moved with it: the main
  thread now waits on a lock held by tid 5313, blocked receiving on port 9860 (line 49778), and
  SpringBoard is still five lines. Markers: 148,193 lines, corrupt-lock 0, port 14 dies 0,
  xpcproxy 0 exits.
- this change (instrument): lsd's sends are logged like SpringBoard's, with the destination port,
  its owning pid and the readable strings; a port that a stalled thread is waiting on is watched,
  every message to it is logged, and the count is printed with the status line every 15 seconds
  even while it stays zero; and lsd's own stderr and stdout are captured into the boot log
  (IDROID_GUEST_STDERR gains lsd). Also: the syntax check's ucontext stub now pulls in <signal.h>,
  because main.cpp needs siginfo_t and the real header used to provide it. No behaviour change to
  the emulator.
- 6bb9fba, run 49072133488: did not build. The parse check passed and the LINK failed:
    ld.lld: error: undefined symbol: idroid::ipc::watch_port(unsigned int)
    ld.lld: error: undefined symbol: idroid::ipc::watch_report()
  Both were declared in ipc.h and defined inside ipc.cpp's anonymous namespace: valid C++, internal
  linkage, unreachable from bsd.cpp and main.cpp. The state and the counting stay internal and two
  thin wrappers at file scope export them.
- The check grows a second half because of it: scripts/ci/check-exports.py reads every declaration
  in kernel/*.h and requires a definition outside an anonymous namespace somewhere in kernel/. It
  is a text check because objects cannot be built on this box (several sources carry inline aarch64
  assembly), and it is proven the same way as the first half: putting the definition back inside the
  namespace makes it fail with exactly the two symbols the linker named, and it reports nothing on
  the fixed tree (250 header declarations, all reachable).
- this change: the export fix above, plus lsd's sends logged like SpringBoard's, a watched port whose
  message count is printed with the status line every 15 seconds even while it stays zero, and lsd's
  own stderr and stdout captured into the boot log (IDROID_GUEST_STDERR gains lsd).
- The build now runs here too, and it is the first gate before a push. NDK 29.0.14206865
  (android-ndk-r29, 783,549,481 bytes to download, 2.4 GB unpacked) plus ninja from pip, which this
  image lacks. scripts/local-build.sh runs the kernel job's own configuration - arm64-v8a,
  android-33, RelWithDebInfo, Ninja, the same toolchain file - and prints the NDK revision, the
  binary size and the seconds it took. On this box, one CPU and 1 GB of RAM: configure about a
  second, build 18 seconds, and the result is a 9,308,384-byte aarch64 static executable with debug
  info, which is the same shape as the artifact the kernel job uploads.
- The gate from here: scripts/local-build.sh, then scripts/syntax-check.sh (parse and export
  checks), then push. A push to ios16 starts no boot, so a broken commit now costs nothing but the
  minute the two checks take.
- The watch counter reported nothing in 82cb662 while the registration line printed three times, and
  the same status loop printed its neighbours forty times. The report path now prints every slot,
  empty ones included, and the registration line carries the count at registration, so the next log
  cannot be silent about it. Checked by construction: the same code compiled on the host, with the
  writer on one thread and the report on another, prints the counts (5 after five sends) and the
  empty slots, which leaves only the kernel environment as a difference.
- lsd's first 600 BSD calls are traced as "lsd call N: name(args)" and its own per-call line stops
  there, so the log says whether it is stuck in one call, looping, or never asked to do anything,
  without burying the rest of the boot. The workflow's --only list now names lsd as well.
- A publish notification is the only shape in our IOKit that can wait for good: the registry is
  fixed at 336 nodes, so an IOServiceFirstPublish or IOServicePublish iterator for a service nothing
  publishes never produces anything, while a plain match returns a null port and completes. The
  notification line now names the process that asked ("IOKit notification ... -> 0 (pid 26
  SpringBoard)"), because the service alone cannot say who is parked on one.
- The platform expert was in the generated registry all along - node D27AP, class AppleARMPE, with
  IOPlatformUUID 6B0E3C9A-1D27-4F2A-9C11-D27A00000001 - but its conformance chain went AppleARMPE,
  IOPlatformExpert, IOService, and never named IOPlatformExpertDevice. Clients match on that name:
  three processes in the 82cb662 boot asked for IOProviderClass IOPlatformExpertDevice and got
  nothing. The chain now names it, which is what a real device tree carries, rather than adding a
  node that was already there.
- The watch lines carry the slot's address now, in the registration and in the report. A boot whose
  registration prints while every slot reports empty is a state split, and the two addresses settle
  it without another guess.
- lsd's syscall trace starts at its first take rather than at exec. The bounded trace in 9ba45f0 ran
  from log line 6,771 to 10,197 while the first take was at line 21,039, so it covered startup and
  missed the window the question was about.
- The status dump prints the global IPC lock's owner next to SpringBoard. SpringBoard's main thread's
  last MIG routine is mach_port_is_connection_for_service, whose only blocking step is that lock, so
  the owner names what it waits behind instead of leaving it as an inference.
- Path resolution falls back to the provider property when the child walk cannot find a
  component: the resource services are published with IOProviderClass IOResources but do not hang
  under that node here, so "IOService:/IOResources/AppleKeyStore" walked to nothing and logged -1
  forty-two times in one boot while the class match for the same service worked. The fallback is
  in from_path, not in the registry, because the path clients use is the true one and the tree
  layout is not what they are asking about.
- Guest frames are on: the boot passes "caller" in --log, which is what log_frames needs to print
  the trapping thread's guest stack. That is the instrument that names what SpringBoard's main
  thread waits on instead of inferring it from a port name.
- The provider fallback needed a second case: the first component of a client path has the root
  as its parent, and the services hang under the platform node, so "IOResources" could not be
  walked at all and "IOService:/IOResources/AppleKeyStore" still returned -1 in 73b4bdd. At the
  root the component is now resolved by name, which is enough because there is one such node.
- Guest frames needed both flags: log_frames runs only when the trap and caller detail bits are on,
  and the boot passed caller without trap, so 73b4bdd printed no frames. --log now names both.
- Both watch lines carry the pid with the address now. Same address reported empty from another
  pid is a fork; the same pid and the same address is a slot that was cleared. How I will know it
  printed: the three registration lines and the eight-per-dump empty lines already print, and this
  only adds a field to each, so a missing field means the binary is stale, not the code.
- The boot symbolizes its own frames now. log_frames prints addresses only, and the shared cache
  it would resolve them against is already on the runner because the boot unpacks the firmware, so
  a step after the log is compressed resolves each unique frame address against it and writes
  ios16-frames.txt next to the log. It cannot fail the boot (continue-on-error, and every command
  guarded), it prints an address it cannot resolve as it came, and it keeps the cache index out of
  the log by living in its own file. How I will know it printed: the file always exists and its
  first lines are the cache path and the number of addresses, so an empty artifact means the step
  did not run, not that there were no frames.
- The watch slots live in the shared Ipc arena now, not in the kernel's .bss. The pid lines proved
  why: registration printed pid 4881 while the report printed pid 4836 at the same address, because
  a guest fork host-forks the kernel (proc.cpp calls ::fork()) and every static in the kernel is a
  copy after that. The other statics in ipc.cpp are per-process on purpose - the timer list, the
  logging counters - and the lsd trace flag is set and read inside the one process it traces.
- The frames need no ipsw after all: scripts/sym-cache.py reads the cache's own image table
  (dyld_cache_image_text_info) and answers with image and offset, which is comparable across boots.
  Proven locally before a boot depends on it - "python3 scripts/sym-cache.py --selftest" builds a
  cache with two images and checks both resolve, and that run already caught a bug in the first
  version of that test.

## 2026-12-13: the boot works, the display is proven, and the renderer is the last piece

This is the state to read first. Four runs, one question each, and the display stopped being the
suspect.

**The kqueue deadlock is fixed and SpringBoard really starts.** usermanagerd used to exhaust its
event queues and LaunchServices waited on it forever. With that fixed, the boot no longer contains
a single `LAUNCH_SERVICES_CLIENTS_ARE_WAITING`, processes cycle normally, and SpringBoard posts
`finishedstartup` and keeps working after it: FrontBoard bootstrap services, the icon cache,
`SBTransientOverlayDismissToAppsWorkspaceTransaction`, notification icon sizing. The startup marker
is real. Peak event queues now read 21 to 31 out of 4096 across runs.

**The display path works end to end.** backboardd (pid 32) opens `IOMobileFramebufferShim`, answers
selectors 8 (1170x2532) and 28 (460 ppi), and presents swaps to the panel link: eleven in the last
run. Per-present pixel snapshots and a panel-history watcher prove the panel link receives what the
guest presents.

**The guest draws real content.** PosterBoard (pid 85) created surfaces 22, 23 and 24 at 1170x2532
and rendered a full blue wallpaper gradient into surface 24. CollectionsPoster (pid 91) created
sixteen surfaces. So nothing here is "the guest cannot draw".

**What the display actually shows, and why.** The front surface never leaves backboardd's own two
buffers, 1 and 2, and every swap names exactly one layer, slot 0, which is always one of those two.
Surface 24 is never named. Surface 1 holds the logo and then changes to a completely black frame.
So our scanout is faithful and the guest never asks for the wallpaper layer.

**The root cause is a patch the iOS 27 build has and the 16 build does not.**
`tools/fwprep/cache.go` patches iOS 27 twice: `CA::WindowServer::AccelServer::renderer()` becomes a
jump to `Server::sw_renderer()`, and `CAMetalContextCreate` returns NULL. For 16.6.1 only the second
patch exists; the comment says the renderer patch has no counterpart yet because 16 has no
`AccelServer` symbol and `CA::WindowServer::Server::renderer()` at 0x1887e42ec is already
`mov x0, #0; ret`. The consequence is that the window server asks for a renderer, gets nothing, and
a null renderer clears its destination and draws nothing. That is surface 1 going from the logo to
black, and it is why nothing complains: there is nothing to fail.

The log agrees. In the last boot the whole guest produced seven lines mentioning CoreAnimation,
WindowServer, CAMetal, OpenGLES or renderer, and none of them is a renderer error. There is no
`Software renderer! Simulating crash!` line in these runs; the README's older claim that Core
Animation fell back to software on its own was true of an earlier boot and is not true now. The only
renderer-shaped line in the boot is SpringBoard's `Failed to get Metal device for GPU rendering`.

**The next step, and it is cheap.** `scripts/ca-scan.py` reads QuartzCore out of the unpacked cache,
prints every string mentioning a renderer, and finds the code that references
`Software renderer!` / `Failed to initialize Metal or OpenGLES contexts!` by decoding ADRP+ADD pairs,
with each candidate's address. If 16 has a preference key that selects the software renderer, its
name is a string in that binary and it appears in the same list, which would make the fix a
preference rather than a patch. If it does not, the fix is the same shape as the iOS 27 patch: one
entry in `codePatches` pointing 16's window server at the software renderer it already carries.

Two things not to do. Do not hand PosterBoard's surface to the display to make the screen look
right: the guest is not asking for that layer, and it would hide the real bug. And do not claim a
Home Screen from a changed pixel hash; the frames get looked at.

## 2026-12-14: on the phone, and the compositor's missing half

The port runs on the phone it was written for (v0.0.2, `v0.0.2-ios16-gpu`), so the graphics question
moved from CI to hardware.

**What the device showed.** The app installs and boots: `ikernel` starts the guest, the GPU's host
takes the device's own driver and listens, and the guest's Metal work reaches the translator and
compiles. No frame reaches the panel link. `mediaserverd` aborted 13 times in that boot, and the
guest restarted itself: black, then Apple's logo.

**The compositor: 16 is patched by design, and the kernel did not put it back.**
`tools/fwprep/cache.go` patches iOS 16.6.1 at `0x18865C6F8` — `CAMetalContextCreate`, found by name
in the cache's `.symbols` — to `mov x0, #0; ret`, so the guest is handed no Metal context. In the
raw 16.6.1 cache that address is `pacibsp; stp x20, x19, [sp, #-0x20]!; stp x29, x30, [sp, #0x10]`,
and the function is called from six places inside QuartzCore: a real function being suppressed, not
a stub. `kernel/loader.cpp` puts `fwprep`'s words back when a GPU host is present, but its table held
iOS 27's addresses only, so on 16 the patch stayed: a GPU host, a working translator, and a guest
with no Metal context.

**The fix.** `restore_metal_compositor()` now carries a second table for 16.6.1 — two words at
`0x18865C6F8` and `0x18865C6FC` — and restores whichever table matches, logging which cache it found
and how many words it put back. Its state is one of three: patched (words put back), intact (the
cache already carries the originals) or unknown (neither table matched). The words were read out of
the raw cache, not guessed: `0x18865C6F8` is `0xD503237F` (`pacibsp`), `0x18865C6FC` is `0xA9BE4FF4`
(`stp x20, x19, [sp, #-0x20]!`).

**The guard.** Where the state is unknown — no GPU host at all, or a cache the kernel does not
recognise — every guest program's environment now carries `CA_DISABLE_ASYNCHRONOUS=1`
(`kernel/proc.cpp`), unless `--guest-env` already names it. Upstream passes the same for its CPU
path, because asynchronous rendering on a CPU compositor aborts backboardd when the user goes Home.
The app's CPU path (no GPU host) also passes `--refresh` now, which only the host path did before.

**The camera prewarms are applied, and they are not what aborts.** `codePatches` returns three
`prewarmForMediaserverd` methods in `Portrait.framework` at once
(`0x1C2D40A44`, `0x1C2D3FCD0`, `0x1C2D72348`). Checked against the raw 16.6.1 cache: all three
addresses fall inside `Portrait`'s mapping in `dyld_shared_cache_arm64e.21`, and each carries a
function prologue (`pacibsp; sub sp, sp, ...`), so each patch has a word to replace and none is
skipped. The pipelines in the device log are somebody else's: `H13FastPostDemosaicProc::
postDemosaicProcStage_dotFix` is a string inside
`/System/Library/VideoProcessors/NRFV3.bundle/NRFV3`, and `fragmentTransformYUV` appears nowhere in
the cache at all, so it comes from a Metal library on the root filesystem. Both are video
processing, built at runtime by a bundle the camera prewarms do not touch. That is the next patch
site to find, and it is not one of the three already there.

**What is still unproven.** Restoring the Metal context gives the window server something to ask
for; whether 16's `renderer()` then returns a real renderer is another question, and the address
`fwprep` names as `CA::WindowServer::Server::renderer()` (`0x1887E42EC`) is already `mov x0, #0;
ret` in the shipped cache. Second candidate, read from the code and not seen on the phone: the app's
display shim sent its display state as protocol version 0 (`app/jni/display.c`, `send_showing`),
while the host requires version 1 (`gpu/host/display_out.hpp`, `compatible = p.c == kDisplayVersion`),
which set `showing_` false and dropped every frame. `send_showing` now sends `kDisplayVersion` (1)
and declares release-fence support: `on_complete` forwards a timed-out release fence on the `IDRL`
packet instead of acknowledging the frame as already safe. Whether that alone brings a picture is
still unproven on the phone, and the `renderer()` question above remains.

**Capturing the next one.** `files/ikernel.log` is truncated at every boot and `files/gpu-host.log`
is deleted at every launch, so a guest restart leaves no trace in either. **Settings → Share logs**
packs both, `ikernel.args`, `ikernel.run`, `gpu-host.args`, the firmware preparation's logs, the
app's logcat and the guest's crash reports (`root/private/var/mobile/Library/Logs/CrashReporter`,
`root/private/var/root/Library/Logs/CrashReporter`, 30 newest each, 1 MB tails) into one ZIP.
Export right after the screen goes black, not after the next boot.
