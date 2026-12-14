# iDroid iOS 16 port

An unofficial fork of [tiann/iDroid](https://github.com/tiann/iDroid) that runs **iOS 16.6.1**
instead of iOS 27.2.1, on the same arm64 Android phones, with no root, no flashing and no CPU
emulation. Built for one device in particular: an arm64 Android phone with a MediaTek SoC,
a 720x1600 panel, Linux 6.12 and no pointer authentication.

**Work in progress.** This is a fork of tiann/iDroid being ported from iOS 27 to iOS 16. It boots,
SpringBoard starts and posts its startup notification, and the guest draws real content into its own
surfaces - but the screen still shows Apple's logo, because the window server is handed no renderer.
Expect breakage, and expect things to change without notice. Nothing here is ready to use.

---

> # This is a fork. Read this first.
>
> **This repository is a fork of [tiann/iDroid](https://github.com/tiann/iDroid).** It is not the
> upstream project. It is not made by, endorsed by, or affiliated with the upstream authors, and
> nothing here is supported by them. Do not report bugs in this fork to upstream.
>
> **What upstream iDroid does:** it runs an unmodified iOS system natively on an Android phone,
> inside an ordinary app. Upstream targets iOS 27.2.1 for iPhone 14 and boots it to the Home
> Screen with apps, at native speed, on the phone's own arm64 CPU. A small program called
> `ikernel` stands in for Apple's XNU kernel and answers every system call iOS makes; each iOS
> process is a real Linux process inside the app's sandbox. There is no CPU emulation, no
> hypervisor, no root and no flashing, and no Apple software is bundled: the app downloads the
> firmware from Apple's servers on first run.
>
> **What this fork does:** the same thing, with **iOS 16.6.1 (build 20G81) for iPhone 14**. The
> reason is the phone, not a preference. The target device's SoC has LSE atomics and a new enough
> kernel, but no armv8.3 pointer authentication, no JSCVT and no RCpc, so the iOS 27 build is not
> a candidate for it. Everything in iDroid that is tied to the firmware version has been reworked
> for 16: the IPSW unpacker, the dyld shared cache reader, the code patches, the kernel's Mach and
> BSD dispatch tables, the firmware table and the guest binaries.
>
> **It does not reach the Home Screen yet.** The guest system starts, SpringBoard finishes starting
> and posts `finishedstartup`, and the display comes up and is captured - but the screen stays on
> Apple's logo because the window server's renderer resolves to NULL on 16. See [Status](#status).
> Treat this as a research port in progress, not a usable app.

---

## Status

Honest state as of the last boot test:

| Level | State |
| --- | --- |
| Firmware prepared for iOS 16.6.1 | Works. The 6.8 GB IPSW is read by HTTP range, the UDIF system image and the raw APFS cryptex unpack, and the whole split dyld shared cache is rebased in about four seconds. |
| `ikernel` builds and starts the guest | Works on CI (arm64 Linux runner). |
| Guest user space | Works. 48 processes: launchd, SpringBoard, backboardd, runningboardd, usermanagerd, notifyd, lsd and the rest. Notify is proven end to end. |
| Display | **The path works, the picture does not.** backboardd opens the framebuffer shim, answers 1170x2532 and 460 ppi, and presents eleven swaps a boot; the panel link receives what it presents and per-present pixel snapshots prove it. What it presents is backboardd's own buffer holding the Apple logo and then a black frame. The guest itself draws real content: PosterBoard renders a full 1170x2532 wallpaper into surface 24, which the display is never asked to show. Cause: on 16 the window server's `renderer()` resolves to NULL, because the `sw_renderer` patch the iOS 27 build makes has no counterpart in the 16 build yet. A null renderer clears its destination and draws nothing, silently. |
| Home Screen | **Not reached, and the reason is now named.** SpringBoard starts and posts `finishedstartup`, and keeps working after it: FrontBoard bootstrap services, the icon cache, workspace transactions, notification icons. The screen stays on the logo because the window server has no renderer, not because SpringBoard is stuck. The open question is which symbol 16 uses to pick its renderer; `scripts/ca-scan.py` prints the candidates. |
| Audio | **Works as far as the boot needs.** `mediaserverd` used to abort on `FigPreloadShaders` -> `+[PTDisparityPostProcessing prewarmForMediaserverd]` -> `setComputeFunction:` -> a Metal assert, because there is no Metal device; a cache patch returns at once from the three `prewarmForMediaserverd` methods, and the next boot ran one `mediaserverd` for the whole window instead of six. On the phone it still aborts, on a different set of pipelines; see [On the target phone](#on-the-target-phone). |
| Bluetooth | **Fixed.** `bluetoothd` used to abort four or five times a boot on libxpc's `Configuration error: failed to fetch our own audit token`, because `task_info`'s `TASK_AUDIT_TOKEN` failed for a task port the kernel no longer knew. It now answers for the calling process; the next boot ran one `bluetoothd` with zero aborts. |
| Device boot (the target phone) | **Done, and the picture is what is missing.** v0.0.2 installs and boots the guest on the phone: `ikernel` starts it, the GPU's host takes the device's own driver and listens, and the guest's Metal work reaches it and compiles. No frame reaches the panel link, `mediaserverd` aborts repeatedly, and the guest restarts itself. See [On the target phone](#on-the-target-phone). |

The boot test also reports a 1170x2532 display rather than the target device's 720x1600 panel. The
guest boots on the phone with that geometry wrong, so the device description still needs the real
numbers, but nothing now waits on them.

Working notes, including the exact firmware members, cache offsets and the ordered plan for the
SpringBoard-side work, are in [PORTING-IOS16.md](PORTING-IOS16.md).

## On the target phone

The app runs on the phone it was ported for, and the graphics stack gets further than the screen
shows.

**What works.** The app installs, the firmware prepares, `ikernel` starts the guest, and the GPU's
host takes the device's own driver and listens: the guest's Metal work reaches the translator and
pipelines compile. The guest's processes come up as they do on CI.

**What is unproven.** Nothing the guest renders reaches the screen. Two candidates, neither
confirmed on the phone:

- the guest's window server has no Metal context, because `fwprep` patches `CAMetalContextCreate`
  to return NULL on 16.6.1 and the kernel's restore pass knew only iOS 27's addresses (fixed on
  this branch; whether 16's window server then asks for a real renderer is the next question);
- the app's display shim sent its display state as protocol version 0 (`app/jni/display.c`)
  while the host requires version 1 (`gpu/host/display_out.hpp`), which made the host drop every
  frame. `send_showing` now sends version 1; whether the picture then reaches the panel is
  still read from the code, not seen on the phone.

**What is open.** `mediaserverd` aborts a dozen times a boot. The pipeline names in the log,
`fragmentTransformYUV` and `H13FastPostDemosaicProc::postDemosaicProcStage_dotFix`, come from
video processing (`NRFV3.bundle` carries the second), not from the Portrait camera prewarms this
fork patches out, so those three patches cannot stop it. Each abort takes the session down and the
guest restarts itself: black screen, then Apple's logo again. The log exported after a restart holds
only the boot after the death, so the abort has not been caught yet.

### Capturing a failure

Both logs are short-lived on purpose, so take them before touching the app again:

- `files/ikernel.log` is opened for writing at every boot, so it holds the current boot only.
- `files/gpu-host.log` is deleted each time a host is launched.
- The guest's crash reports survive in `root/private/var/mobile/Library/Logs/CrashReporter` and
  `root/private/var/root/Library/Logs/CrashReporter`, 30 newest each.
- **Settings → Share logs** packs the two logs, `ikernel.args`/`ikernel.run`/`gpu-host.args`, the
  firmware preparation's logs, the app's logcat and those crash reports into one ZIP.
- A guest restart is a new log: export right after the screen goes black, not after the next boot.

## What this fork changes from upstream

**Firmware and unpacking**

- iOS 16's OS member is a **UDIF disk image**, where iOS 27's is an **AEA archive**. `tools/fwprep/dmg.go`
  is new: it reads a UDIF image as the disk image it stands for (koly trailer, blkx tables,
  LZFSE/LZVN/zlib/bzip2/raw blocks) and finds the APFS partition by its NXSB superblock, so
  everything above it sees an APFS container as it did with AEA.
- The cryptex and device tree are **deflated inside the IPSW's zip** on 16, where 27's are stored.
  The local-IPSW path and the app's downloader now inflate a member in a stream instead of holding
  it in memory, which the 2.9 GB cryptex needs.
- `install.go` and `FirmwareDownload.java` carry a firmware table with both versions, chosen by
  `-version` or by which system image the directory holds, and the free-space check counts the
  unpacked size.

**The dyld shared cache**

- iOS 16's cache is **split**: a 393 KB main file plus 44 numbered subcaches, three named ones and
  a `.symbols`, 3.3 GB together, each with its mapping table at file offset 0x200.
- Its rebases are **slide info v3**, all of them in `.27.dylddata`, applied at slide 0. On the whole
  mapping that is 12,677,032 rewritten slots, every one a cache address afterwards. iOS 27 uses
  version 5, so the pass now takes whichever version a mapping carries.
- **Code patches are per firmware version**, chosen from the main file's `osVersion` at 0x16c.
  `CAMetalContextCreate` on 16.6.1 is found by symbol in `.symbols` and patched to return NULL at
  `0x18865C6F8`, so the guest is given no Metal context; a full cache prepares with it. **Still
  open:** the redirect from QuartzCore's hardware renderer to the software renderer has no known
  site on 16, because iOS 16 has no `AccelServer` symbol and the address `fwprep` names as
  `CA::WindowServer::Server::renderer()` (`0x1887E42EC`) is already `mov x0, #0; ret` in the cache
  as shipped.
- **The kernel puts those words back where the GPU's host runs.** `restore_metal_compositor()`
  (`kernel/loader.cpp`) restores iOS 27's three words or iOS 16.6.1's two, whichever cache it finds,
  so the window server has a Metal context instead of the CPU path. It logs which cache it found and
  how many words it put back, and keeps that state as patched, intact or unknown. Where the state is
  unknown (a cache it does not recognise, or no `--gpu` host at all), every guest program's
  environment carries `CA_DISABLE_ASYNCHRONOUS=1` (`kernel/proc.cpp`): asynchronous rendering on a
  CPU compositor aborts backboardd when the user goes Home, which is why upstream's CPU path passes
  the same.

**The kernel**

- `kernel/gen/mig_names.inc` and `kernel/gen/trap_names.inc` are regenerated from **xnu-8792.61.2**
  (iOS 16) instead of xnu-12377.1.9 (iOS 27). All 351 Mach routines both versions share keep their
  exact message ids, and every BSD syscall number is unchanged; only which routines exist differs.
- `kernel/loader.cpp` emits dyld-1042's v0 dynamic-region header for the 16 cache, keeping v3 for
  the newer one.
- `kernel/bsd_sysctl.cpp` reports 16.6.1 / 20G81.
- Booting 16 turned up kernel bugs that the 27 boots did not reach, mainly around Mach semaphore
  lifetime: a semaphore name arriving in a message from another process was being destroyed under
  the process waiting on it, which is what kills `mediaserverd`. `kill_port` now leaves semaphore
  ports alone, as Mach does.

**Guest binaries**

- `guest/audio`, `guest/dns`, `guest/installer` and `tests/guest` build against the iOS SDK on a
  macOS runner with a **16.0 deployment target**, and the guest workflow checks `minos 16.0` in each
  Mach-O.

**Not changed:** `ikernel`'s design, the app, the IOKit registry generator, the HID and audio paths,
and the CPU rendering fallback. The port is a firmware and kernel-table change, not a rewrite.

## Requirements

The same shape as upstream, with the target phone in mind.

| Requirement | Details |
| --- | --- |
| Processor | arm64 with LSE atomics. No PAuth needed, which is the point of the port. |
| Kernel | Linux 5.13 or later; 5.10 is enough on a processor without PAuth, which is the target device's case (Linux 6.12). |
| Memory | Upstream asks for 8 GB. The target device has about 5.6 GB plus swap, so memory is the next thing that may not fit. |
| Free storage | 50 GB, less when using a local IPSW file. |
| GPU | Optional. Upstream's notes say Mali and PowerVR are unsupported and iOS draws on the CPU there, which is what the target device's Mali will do. Expect slow. |
| Firmware | iOS 16.6.1 (20G81) for iPhone 14, from Apple's servers. Apple's software under Apple's license; complying with that license is up to you. |

## Building and testing

- **Kernel and guest on CI:** `.github/workflows/boot-ios16.yml` builds `ikernel` for arm64 Linux,
  downloads the iOS 16.6.1 IPSW product on an arm64 runner, and boots the guest for a fixed window,
  uploading the boot log as an artifact. This is the loop the port is developed on. It proves the
  guest system starts; it does not prove a SpringBoard or a device boot. A guest named in
  `IDROID_GUEST_STDERR` has its fd 1 and 2 replaced with that log, and the kernel prints the device
  and inode fd 2 resolves to plus a line written through it, so "this program logged nothing" is a
  fact about the program rather than about the routing.
- **Guest binaries on macOS:** the guest workflow builds them against the iOS SDK and verifies the
  deployment target. The boot workflow caches the two it needs (`hello`, `iosurf`) under a key
  hashed from `tests/guest/hello.c`, `tests/guest/iosurf.c`, `scripts/build-guest.sh` and the
  workflow file, so an unchanged guest skips the macOS build instead of waiting on that pool.
- **APK:** the Android app builds as upstream does. See [docs/building.md](docs/building.md) and
  [docs/development.md](docs/development.md), which are upstream's and still apply.

## Documentation

| Document | Contents |
| --- | --- |
| [PORTING-IOS16.md](PORTING-IOS16.md) | Working notes for this port: firmware members, cache layout, what is done, what is open, the display's history, and what the device boot showed. |
| [docs/architecture.md](docs/architecture.md) | Upstream's system internals: `ikernel`, the shared arena, the IOKit registry, display and audio. |
| [docs/building.md](docs/building.md) | Building from source and deploying from a computer. |
| [docs/development.md](docs/development.md) | Tests, `ikernel` options, remote panel and audio tools, debugging. |
| [KNOWN-ISSUES.md](KNOWN-ISSUES.md) | Upstream's device requirements and known issues. They describe iOS 27; read them for the shape, not for the numbers. |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Licensing rules, DCO sign-off, clean-room policy. |

## Legal

This fork is an independent project. It is **not affiliated with, endorsed by, or supported by
Apple, Google, or the authors of [tiann/iDroid](https://github.com/tiann/iDroid)**. iOS and
iPhone are trademarks of Apple Inc.; Android is a trademark of Google LLC. The name iDroid is used
only to say which project this is a fork of, as upstream's [TRADEMARKS.md](TRADEMARKS.md) allows;
this fork is a changed version and claims no rights in that name or in upstream's icon.

This repository contains no firmware and no code of Apple's. It downloads firmware from Apple's
servers at the user's direction and unpacks it. `kernel/gen/` holds names of system calls and MIG
routines taken from the tables in Apple's open-source XNU; `gpu/bundle/compat/` declares a few calls
and records as those sources give them.

## License

Upstream iDroid is free software under the **GNU General Public License, version 3 or later**
([LICENSE](LICENSE)), copyright the iDroid authors, each commit's author in the git history. This
fork stays under the same license: Copyright (C) 2026 the authors of this fork's commits, plus
upstream's authors for everything inherited from them. Every source file names its license on its
first line (`SPDX-License-Identifier`), and new files in this fork carry
`SPDX-License-Identifier: GPL-3.0-or-later`.

Third-party work keeps its own license: `gpu/patches/` holds changes to `reims-vgpu` and
`metal2vulkan` under GPL-2.0-or-later or LGPL-3.0-or-later, and `tools/fwprep/aea/` is blacktop's
under the MIT license. Contributions are accepted under the license of the files they change, signed
off under the Developer Certificate of Origin, as [CONTRIBUTING.md](CONTRIBUTING.md) describes.
