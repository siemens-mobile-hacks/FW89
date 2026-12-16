# Non-core apps and libraries out of the image: /rom, the apps partition, loaders and OTA

*Research for the owner's goal (2026-12-15): move non-core applications and large libraries
(FFmpeg, the document readers, the Java VM, other apps) out of the monolithic image, but only
if performance doesn't suffer much; the 8 MiB apps partition is to be their home, and updates
are eventually to be installed by users over the Internet (OTA). Measured on main ec63f831 in a
scratch worktree (removed afterwards); nothing committed. Builds on
[S9.1](../spikes/S9.1-app-load-speed.md) (load from files), [S9.2](../spikes/S9.2-xip-apps.md)
(XIP apps, prototype branch `fw89-xipapps`), [D43](../decisions.md#d43-installed-apps-run-in-place-from-flash-not-in-v1-s92),
D68 (/rom), D83 (`.sdram_text`), D89 (demand paging).*

## Summary

- **Recommendation: installed packages, run in place (XIP) from the apps partition.** This is
  option (b2) below, S9.2's design (D43) with a versioned import table and a package format
  for OTA. Code runs from cached NOR like built-in code (measured: the same speed as the fw
  region, 0–6 % slower than SDRAM). Opening an app costs less than 1 ms. Code takes no RAM.
  Each app or library can be installed, updated and removed on its own. The core can be
  updated while the apps partition stays, as long as the import table's major version is
  unchanged.
- **Don't use ROMFS for the apps partition.** ROMFS is a read-only image that is built and
  written whole. It is fine for data that comes with the core (MIDP, as today), but it can't
  hold per-app packages. Its only advantage, a direct pointer through `mmap`, is also what
  the package store gives.
- **Don't load into RAM (NuttX `CONFIG_ELF`, modlib or dlopen) as the main mechanism.** The
  load costs about 17 ms per MiB copied in the model, plus relocation. NuttX's loader as it is
  costs about 0.5 s for a 546 KB module (S9.1). RAM is spent per open app: FFmpeg would need
  1.6 MB on top of its `.bss`. It does work today on this port and remains the fallback for
  code on `/data` or the card.
- **Core and non-core:** see [What is core](#what-is-core). Moving out FFmpeg, the Java VM
  with MIDP, the readers, Mbed TLS users and the apps would take about **4.5 MB of the 7.4 MB
  image** out of the fw region. The core then fits easily in the fw region twice, or leaves
  room for an updater.
- **OTA:** the core is staged on `/data` or the card and verified (signature with Mbed TLS).
  It is written by an updater that runs **XIP from the apps partition**, which is a different
  read-while-write partition from the fw region on every board. A small boot stage at
  A0080000, which OTA never rewrites, falls back to that updater if the core's SHA-256 is bad.
  The stock bootcore and the PC flasher remain the last resort. See [OTA](#ota-update-architecture).
- **First step:** package format, installer and import table, with `apps/documents` (10 KB,
  the PDF reader) as the first package. Then `libfw89_readers` (228 KB). FFmpeg comes last,
  with a "hot" part copied to SDRAM as D83 does today. See [Plan](#plan).

## 1. Current state

### Linking

- **One NuttX flat build.** The generated config has `CONFIG_BUILD_FLAT=y`,
  `CONFIG_ARCH_ARM926EJS=y` and `CONFIG_ARCH_USE_MMU=y`. NuttX is built with Make and exported.
  CMake then links everything into one ELF (`build/<b>/fw89-<b>.elf`), and `mkimage` flattens
  it to `fw89-<b>.img` at **0xA0080000**.
- **No loader is configured** in the shipped config: no `CONFIG_ELF`, `CONFIG_LIBC_DLFCN`,
  `CONFIG_MODULE` or NXFLAT. The `CONFIG_BINFMT_ELF_RELOCATABLE=y` line is just a default.
  S9.1's `--elfapps` config (`CONFIG_LIBC_DLFCN` plus a 170-name symbol table) lived only on
  its branch.
- **Instruction set:** Thumb by default (`cmake/arm-none-eabi.cmake`: `-mthumb
  -ffunction-sections`). Targets in `FW89_ARM_CODE` are built with `-marm`. Codecs use `-O2`,
  the rest `-Os`.
- **Layering:** apps see only `sdk/include/fw89` and POSIX. The SDK is already generated as a
  function table (`sdk/fw89_api_table.h`, 221 entries), which D16 intended for loadable apps.

### Memory, MMU and cache

From `doc/architecture.md` §4:

- **Flash:** `.text`, `.rodata` and assets run XIP from NOR. The **fw banks and the apps
  region are mapped cacheable and read only**. Data banks are uncached.
- **Hot code in SDRAM:** `.sdram_text` holds the hot code of video, sound and Java (about
  1 MB). It is copied to SDRAM at boot on flash images (D83).
- **SRAM:** `.ramfunc`, the page table and the draw buffers. ITCM holds 8 KiB of hot code.
- **SDRAM:** 16 MiB on every SGOLD2 board (`CONFIG_RAM_SIZE=16777216`); 8 MiB on x65.
- **Idle heap on a debug flash boot** (D83): EL71 12,064,488 bytes, S75 11,884,520. The E71's
  telephony summaries show about 12.9 MB.
- **Caches:** the ARM926 has 16 KiB of I-cache and 16 KiB of D-cache, with 32-byte lines.

### /rom today (D68)

- `tools/romfs.py` makes a ROMFS image of `build/midp20/midp20.jar` (578 KiB). File data is
  16-byte aligned, padded to 512-byte sectors. It is linked into the image as `.rodata`
  (`fw89_rom` … `fw89_rom_end`, `services/init/CMakeLists.txt`).
- `os/nuttx/boards/pmb887x/src/fw89_rom.c` registers a RAM disk over those bytes
  (`romdisk_register`) and mounts it as `romfs` on `/rom`. Nothing is copied.
- **XIP access exists already.** NuttX's romfs has `romfs_mmap` and `FIOC_XIPBASE`. With a RAM
  disk, `rm_xipbase` is set, so POSIX `mmap(PROT_READ, MAP_SHARED)` of a `/rom` file returns a
  pointer straight into flash. Measured: `/rom/midp20.jar` maps to 0xA0474A90 in 27 µs (model).
  ROMFS files are contiguous, so a file on a ROMFS that sits in mapped NOR could be executed in
  place, but only if its code was linked or relocated for that address.

### Sizes (EL71/E71 release image `sgold2-240x320`, 7,765,428 bytes, from the link map)

| Candidate | Code | Read-only data | `.data` | `.bss` | In `.sdram_text` now |
|---|---|---|---|---|---|
| FFmpeg (`libfw89_ffmpeg`) | 1,346 KB | 238 KB | 2 KB | **730 KB** | ≈ 540 KB |
| Java VM (`libjvm` + `ROMImage.o` + `libfw89_javad` + `java_core`) | 615 KB | 157 KB | 13 KB | 26 KB | ≈ 80 KB |
| MIDP classes (`/rom`, `rom_data.S`) | – | 592 KB | – | – | – |
| Readers (`libfw89_readers`: libarchive, bzip2, zstd, zlib…) | 188 KB | 40 KB | 3 KB | – | – |
| Mbed TLS | 176 KB | 25 KB | – | 1 KB | – |
| Audio codecs (pvaac, opus, tremor, amrnb/wb, drflac, pvmp3, speexdsp) | 392 KB | 168 KB | – | – | ≈ 330 KB |
| JPEG, picture, lodepng | 146 KB | 18 KB | – | – | – |
| About's licence texts | 2 KB | 79 KB | – | – | – |
| Each app (`libfw89_app_*`) | 0.5–13 KB | ≤ 1.2 KB | – | ≤ 1 KB | – |
| UI assets | – | 1,219 KB | – | – | – |
| GSM stack (`libl23_*`, `libosmo_*`) | ≈ 510 KB | ≈ 510 KB | ≈ 18 KB | ≈ 18 KB | – |

The "PDF viewer" is FW89's own text-mode reader (`apps/documents/pdf.c`, **10 KB**). There is no
MuPDF. The applications themselves are small. The weight is in the libraries.

### The apps partition on each board

| Board | Apps region | Read-while-write partition | fw region's partitions |
|---|---|---|---|
| EL71 (ST M58PR512LE) | A1000000–A17FFFFF | partition 2 (of 8 × 8 MiB) | 0–1 |
| S68 (same chip) | A1000000–A17FFFFF | partition 2 | 0–1 |
| E71 (same map; the owner's prototype has Intel 0089:887E) | A1000000–A17FFFFF | assumed 2; **verify the 887E's partition list with the probe** | 0–1 |
| S75 (Intel 0089:880D; the owner's is Spansion WS256N) | A1000000–A17FFFFF | chip-1 partitions 8–11 of 2 MiB (Spansion: die-0 banks 8–11) | 0–7 |

- **Read-while-write is the same on every board.** The apps region is whole RWW partitions of
  its own ([nor-flash.md](../hw/nor-flash.md) facts 6, 7, 28, 31). `/data`'s programs and
  erases never stall code in it, and programming the apps partition never stalls code in the
  fw region. It is cacheable and within `BL` reach (boardgen and fw89img check that).
- **Today:** `platform/flashmap` refuses to write it, build-flash erases it, and
  `tools/stock_resources.py` knows region id 21 (`apps`) but writes nothing there.

## 2. NuttX's options on this port

| Option | Works on ARM926, flat build? | Execute in place? | Fits FW89's layering? | Notes |
|---|---|---|---|---|
| `CONFIG_ELF` + binfmt (`exec`) | Yes (S9.1 used libelf) | No: text and data are copied to the heap | Poorly: a separate *task* with its own `main`, while FW89 apps are callback tables on the UI thread | Needs a symbol table (`CONFIG_EXECFUNCS_HAVE_SYMTAB`) |
| `CONFIG_MODULE` / `insmod` | Yes | No | No: kernel modules, for drivers | – |
| `CONFIG_LIBC_DLFCN` (`dlopen`, modlib) | **Yes: S9.1 ran hello, uidemo and the 546 KB player module** | No: one copy per `dlopen` and no sharing between processes (there is only one address space anyway) | Yes, if the symbol table is the SDK table | Slow as it is: reads symbols 16 bytes at a time (465 ms of relocation for 546 KB from `/data`); missing `R_ARM_REL32`; no cache sync. S9.1 patched both with `--wrap` |
| NXFLAT from ROMFS | **No:** builds after three tool fixes, then prints garbage (S9.2) | Yes | No: data is reached through r10, and calls from the firmware into the app ("callbacks") must be avoided, while FW89 apps are nothing but callbacks; no C++; `ldnxflat` needs GNU libbfd (GPL) | – |
| PIC ELF + GOT from ROMFS | **No:** crashes at start, NuttX bug (S9.2) | Yes | No: `--fixed-r9` firmware-wide | – |
| XIPFS | Compiles, nothing loads from it | – | – | 4,200 lines of new code |
| romfs `mmap` / `FIOC_XIPBASE` | **Yes: measured here** | Gives a pointer only | Yes (`mmap` is POSIX) | Code must already be linked or relocated for that address |

Conclusions:

- The only NuttX loader that works here (dlopen or ELF) loads into RAM.
- Execute in place on this port means FW89 relocating the code for its flash address itself:
  at build time (prelinked) or at install time (S9.2).
- Whatever is chosen, `os/` stays the only user of NuttX headers. Apps import only the SDK
  table and libc, as now.

## 3. Measurements

### Method

- **Scratch command** `fw89 rom-bench`, built into the EL71 debug image in a temporary worktree.
  The emulator was pmb887x-emu with the EL71v45 base (`FW89_EMU_FULLFLASH_EL71`). Timing is by
  the phone's STM (`hal_time_us`).
- **Copy:** `mmap` of `/rom/midp20.jar` (592,124 bytes), then `memcpy` to the heap. Also
  `read()` in 64 KiB chunks, and SDRAM-to-SDRAM `memcpy` for comparison.
- **Run:** two kernels, each compiled three times (ARM `-O2`, Thumb `-O2`, ARM `-O2 -fPIC`):
  - **codec:** 32 different 8×8 integer IDCTs with a 1 KiB clamp table, 23–25 KB of code, more
    than the 16 KiB I-cache, 20,000 blocks.
  - **loop:** a register-only loop, 2 M iterations.
- **Placements:** each kernel ran in place in the fw region (cached NOR) and copied to a
  32-byte-aligned heap block in SDRAM (with a cache sync).

### Results

Two emulator modes: `default` counts ARM9E cycles only; `memory` (`PMB887X_MEMORY_TIMING=1`)
adds the bsp-fitted NOR/SDRAM line costs and the I-cache model. Times in µs.

| Test | default | memory |
|---|---|---|
| `mmap` of a /rom file | 2 | 27 |
| 592 KB `memcpy` from /rom (flash) to SDRAM | 2,314 (≈ 250 MB/s, meaningless) | **17,003 (34 MB/s)** |
| 592 KB `read()` through romfs | 2,509 | 18,065 (32 MB/s) |
| 592 KB SDRAM to SDRAM `memcpy` | 2,348 | 17,049 (34 MB/s) |
| Codec kernel, ARM, in flash | 180,262 | **346,731** |
| Codec kernel, ARM, copied to SDRAM (copy 24 KB: 208 / 1,115) | 180,148 | **327,087 (−5.7 %)** |
| Codec kernel, Thumb, in flash | 326,757 | 453,881 (+31 % against ARM) |
| Codec kernel, Thumb, in SDRAM | 326,759 | 454,008 |
| Codec kernel, ARM `-fPIC`, in flash | 180,264 | 349,919 (+0.9 %) |
| Loop, ARM, flash and SDRAM | 115,456 / 115,448 | 115,698 / 115,632 |
| Loop, Thumb | 173,175 | 173,438 (+50 %) |
| Loop, ARM `-fPIC` | 115,448 | 115,548 |

Repeating the ARM flash run at the end gave the same result within 0.3 %. All checksums
matched.

### What the numbers say, and how far to trust them

- **Copy speed.** The model makes copying from cached NOR as fast as copying within SDRAM
  (about 34 MB/s, bound by the SDRAM writes). That gives **about 30 ms per MiB** for the copy
  part of any load into RAM. On the phone, NOR burst reads may be slower: the S75's NOR runs at
  half the clock (S9.1). Plan for 15–35 MB/s until measured.
- **Code in SDRAM against code in NOR.** Code larger than the I-cache runs about 6 % faster
  from SDRAM in the model, which charges a NOR line only about 1.3 times an SDRAM line (D83).
  This agrees with D83's 5–15 % for video and S9.1's −2 % to −15 % for the decoders. Code that
  fits in the cache shows no difference. The phone's gap may be larger. **Execute in place
  from the apps partition costs what execute in place from the fw region costs today**: the
  same chip, the same MMU attributes.
- **Thumb against ARM.** ARM is 31–50 % faster for compute kernels, and the model counts this
  exactly (it is instruction cycles, not memory). Any codec or VM that moves into a package
  must keep its `-marm` (`FW89_ARM_CODE`).
- **PIC and GOT.** Under 1 % here, because the kernel reaches its one global table once per
  block. Code that reaches globals in inner loops (FFmpeg's tables, the VM's globals) pays
  one more load per access; on ARMv5 expect a few per cent. The recommended design relocates
  absolutely and needs no PIC.
- **What the emulator can't tell** (measure on hardware):
  - NOR burst read speed from the apps partition: a `memcpy` of a large file and a CRC over
    the partition.
  - The real NOR/SDRAM line cost ratio: run the same codec kernel from the fw region, the
    apps partition and SDRAM.
  - Program and erase times for an install: the emulator finishes flash operations
    instantly (emu-gap of 2026-12-06).
  - Whether the cache is really on for the apps region.

### Estimates for the real candidates (EL71; the S75 is up to 2× slower on NOR)

| Candidate | Code + rodata | Load into RAM: copy at 34 MB/s (15 MB/s) | + relocation (≈ 1 µs/reloc, own loader) | Heap while loaded | XIP from apps partition: open, RAM |
|---|---|---|---|---|---|
| FFmpeg | 1.58 MB | 47 ms (105 ms) | +20–60 ms (≈ 20–60 k relocs, estimate) | 1.6 MB + 0.73 MB `.bss` + 2 KB | < 1 ms; `.data` + `.bss` only (`.bss` is static today, so XIP gives **0.73 MB back at idle**) |
| Java VM + ROMImage | 0.77 MB | 23 ms (51 ms) | +10–30 ms | 0.8 MB + 39 KB | < 1 ms; 39 KB |
| Readers | 0.23 MB | 7 ms (15 ms) | +5 ms | 0.23 MB | < 1 ms; 3 KB |
| Documents app | 10 KB | < 1 ms | < 1 ms | 10 KB | < 1 ms; 0 |
| With NuttX's dlopen as it is (S9.1 measured) | – | – | **≈ 0.85 s per MB** | – | – |

Of the ~12 MB of free heap, FFmpeg loaded into RAM would take about 13 % while a video plays. Java's MIDlet heap needs
3–6 MiB plus 1.5 MiB (D68), so RAM loading would push a MIDlet's heap down a step.

## 4. The options for the apps partition

| | (a) ROMFS in apps, ELF copied to RAM | (b1) ROMFS in apps, prelinked XIP via `mmap` | **(b2) Package store in apps, relocated at install, XIP** | (c) Fixed-address overlay, linked with the core | (d) `dlopen` modules from `/data`, card or apps | (e) Status quo |
|---|---|---|---|---|---|---|
| Start latency | 2–100 ms + relocs (FFmpeg ~70–160 ms) | < 1 ms | < 1 ms (S9.2: +0.2–0.7 ms) | 0 | 0.5–1 s/MB as is; ~60–110 ms/300 KB with a better reader (S9.1) | 0 |
| Runtime speed | SDRAM: 0–6 % faster than XIP | Same as built-in | Same as built-in (S9.2: +1–6 %, model noise); hot part optional to SDRAM | Same as built-in | As (a) | Built-in |
| RAM | All code and data per open app | `.data` + `.bss` | `.data` + `.bss` in 4 KiB pages + 1 KiB page table | `.data` + `.bss` (static, or paged per app) | As (a) | All `.bss` static today (FFmpeg 730 KB) |
| Flash | Image + padding | Image | Packages, append-only; compaction needs spare | Exactly the code | `/data` or card space | fw region |
| Update | Whole partition | Whole partition, **and in lock-step with the core** | **Per app**; core updates keep packages if the import ABI's major is unchanged | Whole partition, in lock-step with every core build | Per file | Whole image |
| Robustness | Image header with version and hash; mount refuses a mismatch | As (a), plus addresses of the core | Per-package commit word, `fw_abi` check, stale packages shown as such | Any core build invalidates it; needs a build id check | Symbol lookup fails cleanly | Nothing new |
| Effort | Small: romfs.py + ELF loader with a fast reader + MMU mapping | Medium: host prelinker | Largest: S9.2's prototype (≈ 700 + 130 lines) made a product: format, installer, compaction, import table, package signing | Small for the build, large for the update tooling | Small (S9.1 has it) | None |
| Per-app install / OTA | No | No | **Yes, natural** | No | Yes, but slow and RAM-hungry | No |

Notes on each:

- **(a) and (b1): ROMFS is immutable.** One app's update rewrites the 8 MiB partition: EL71 32
  erase blocks of 256 KiB, S75 64 of 128 KiB, a few seconds on the phone. Power loss in the
  middle loses every app. (b1) also ties the apps image to the core build, unless imports go
  through the table, and then it is (b2) without per-app install.
- **(b2): S9.2's design, already accepted in principle by D43.** What it needs, beyond the
  prototype:
  - **Imports through the SDK function table** (`fw89_api_table.h`, append-only, major and
    minor version), not by address, so packages survive core updates. The libc and compiler
    helpers that apps use go into the table, or are linked into the package.
  - **Libraries as packages.** FFmpeg and the VM export their own tables, which apps and
    services import. Services (`mediad`, `javad`) find a library package through a
    platform-level resolver (`platform/apps`), because services can't depend on `ui/`.
  - **Hot sections.** A package may carry a `.sdram_text` part that is copied to SDRAM when it
    is first used, then kept: D83's gain, paid only while the library is in use. This answers
    the owner's request for swapping hot code in and out (D83 amendment).
- **(c): the cheapest to build.** One link with two output regions, a jump table at the
  partition's start. But every core build changes the addresses the apps image calls, so an OTA
  must always ship both, and per-app updates are impossible. Unless the apps call through a
  stable table, which is (b2) prelinked on the host.
- **(d)** remains useful only for apps that live on `/data` or the card and are run rarely, or
  for third-party apps before they're installed. It is not a home for FFmpeg.

### How the region would be described

- **`boards/*.toml`:** no change to the map. The `apps` region stays `kind = "apps"`, 8 MiB,
  id 0x15.
- **Package store layout:** a store header in the region's first erase block (magic, format
  version, `fw_abi` major, sequence), then append-only entries:
  - header: name, version, sequence, state word, commit word;
  - code and rodata (relocated for their address);
  - the `.data` image;
  - sizes of `.bss` and the hot section;
  - export table offset;
  - SHA-256, and the signature of the package (made over the unrelocated package, so the
    installer verifies before relocating).
- **Flasher images** (`tools/stock_resources.py`, `fw89img`):
  - The manifest keeps `apps` as "leave erased", or adds an optional `apps.bin` made by a host
    tool (`fw89img apps-store`) that runs the same installer over a list of packages. The
    first flash then ships with FFmpeg and Java installed.
  - The map hashes in `stock_resources.py` (`MAPS`) don't change, because the map doesn't. Only
    the "what is written" list does.
  - The flasher still never touches BCORE, EELITE or EEFULL. `platform/flashmap` gets a write
    permission for `apps`, used only by the installer.

### What is core

- **Core** (stays in the fw region): NuttX, hal and platform, the services (audiod, mediad,
  powerd, storaged, settingsd, timed, telephony and its GSM stack, bluetooth, obexd), the UI
  with LVGL, fonts and assets, the SDK, libc, the audio codecs needed for ringtones and calls
  (AMR, MP3, MIDI), Mbed TLS (OTA needs it to verify), and the app manager. Also idle, menu,
  settings, files, messages, simmenu and charge. A phone must still call, charge, show
  settings and update itself with an empty or stale apps partition.
- **Non-core** (packages): FFmpeg and the video app; the Java VM, MIDP's classes (from `/rom`)
  and the j2me app; libfw89_readers with documents, viewer and the archive service's
  formats; browser, pictures (and libjpeg/webp/lodepng with them, if the files app's thumbnails can wait for them);
  terminal, uidemo, hello; About's licence texts; the larger audio codecs (AAC, Opus, Vorbis,
  FLAC) as one codec package.
- **Effect:** about 4.5 MB leaves the fw region. The core image drops from 7.4 MB to about
  3 MB, which matters for OTA download size and for the updater layout below.

## 5. OTA: update architecture

### Constraints

- The stock bootcore is never rewritten. It jumps to A0080000.
- The core runs XIP from the fw region (EL71 partitions 0–1, S75 0–7), so it can't rewrite
  that region while running from it.
- The apps partition is a different RWW partition on every board, so code running there can
  program the fw region. The fw region can program it too.
- Downloads come over GPRS or a PC link: slow and expensive. Small packages are better than
  whole images.

### Proposed design

1. **Boot stage, A0080000 to the end of the first erase block** (256 KiB EL71/S68/E71, 128 KiB
   S75). This is the header plus a small selector, never rewritten by OTA, only by the PC
   flasher.
   - It checks the core's header and SHA-256 (already in the header, D-fw89img).
   - If the core is good, it jumps to it.
   - If not, or if a key is held at power-on, it jumps to the **recovery package** in the apps
     partition.
   - The core moves to the next erase block. That is a one-time map and link change.
2. **Recovery/updater package in the apps partition.** It is a small XIP program: flash
   driver, card and `/data` read (sieffs read only), SHA-256 and signature check, and a text
   screen.
   - It runs from the apps partition while it erases and programs the fw region (different RWW
     partition).
   - It is installed and updated like any package. It is kept twice (A/B entries, newest valid
     wins), so it is never the thing being rewritten.
   - Fallback when the apps partition is empty or damaged: the boot stage can RAM-boot the
     updater from `/card/fw89-recovery.img` (the RAM-boot path, D38), or the user uses the PC
     flasher.
3. **Core update.** The running core does the following:
   - downloads `core-<ver>.fw89pkg` into `/data/update/` or `/card` (D28 safefile);
   - verifies its signature (Mbed TLS; ECDSA P-256 or Ed25519, the public key in the boot
     stage and in the core);
   - checks the `fw_abi` against the installed packages and fetches the packages that would
     become stale first;
   - sets an "update pending" record and resets.

   The boot stage then starts the updater. The updater:
   - verifies again;
   - erases and programs the core;
   - verifies the SHA-256;
   - clears the record.

   If power is lost, the boot stage sees a bad core or a pending record and restarts the
   updater, which resumes from the staged file. The staged file is kept until the new core has
   booted once (a "boot confirmed" flag), so a core that crashes at start can be rolled back
   from `/data/update/core-<old>.fw89pkg`, if space allows.
4. **App and library updates.** The running core downloads a package, verifies it, and the
   installer appends it to the store (relocate, program, commit word last; the older entry is
   marked removed). Power-safe by construction (S9.2). An app can't be updated while it is
   open (`-EBUSY`, as in S9.2). Compaction, when the store is full, runs from the updater, or
   moves live entries into the erased spare blocks first.
5. **Download size.**
   - Per-package updates are the main saving: a 10 KB app instead of a 3–7 MB image.
   - A binary delta of the core (bsdiff-style, or a block-level delta against the running
     core) is possible later. The updater applies it while reading the old core from the fw
     region, which works only if it writes to a staging copy first. Keep whole-core updates
     until the size hurts.
   - Packages are relocated on the phone, so their bytes don't depend on the core build:
     there is one package per app version for all boards of a screen size.
6. **Compatibility rules.**
   - Every package records the `fw_abi` major and minimum minor it was built against.
   - The core refuses (lists as "needs update") packages with another major, or with a minor
     above its own.
   - Library packages export versioned tables in the same way.
   - A core that raises the major ships with, or triggers download of, the packages it
     needs. The updater installs them in the same session.
7. **Signatures.** One FW89 signing key. The key and Mbed TLS's verify code are in the core
   and the updater. Packages and cores are signed on the host (`tools/` script). The
   unrelocated payload is what is hashed.

**Why not A/B core slots?** The fw region (15 MB) could hold two 3 MB cores once the non-core
code is out. But each slot needs its own link address, and the boot stage then has to pick
one. The staged file on `/data` or the card plus the updater give the same power-loss safety
without doubling the flash. A/B core slots are the upgrade path if `/data` space for staging
becomes a problem.

## 6. Recommendation

- **Take (b2):** installed, signed packages that run in place from the apps partition, with
  imports through the versioned SDK and library tables. Keep ROMFS for the core's own read-only
  files (MIDP moves into the Java package). Keep NuttX's dlopen (d) only as an optional path
  for unsigned code from `/data` or the card, if ever.
- **Expected impact:**
  - Opening an app: the same as built in (< 1 ms more).
  - Running: the same as built in for XIP code; FFmpeg and the VM keep their hot SDRAM part
    (D83's 5–15 % gain), now only while in use.
  - RAM: more free at idle (FFmpeg's 0.73 MB `.bss` and the ~0.6 MB of non-core
    `.sdram_text` are paid only while used).
  - Flash: the same total, split.
  - Cost:
    - an install or update of FFmpeg is an estimated 2–4 s on the EL71 and up to 10 s on the
      S75 (S9.2's 1.3–5 s for 546 KB, scaled; hardware to confirm);
    - core updates take the updater path above.

## Plan

1. **ABI and package format (host and core, emulator).**
   - Freeze `fw89_api_table.h` as `fw_abi` 1.0, append-only, and add the libc and compiler
     helpers apps import.
   - Write `tools/sdk/mkpkg.py`: `ld -r` module, then a package with exports, `fw_abi` and
     signature.
   - Port S9.2's installer from `fw89-xipapps` into `platform/apps`.
   - Change `platform/flashmap` to allow `apps` writes for the installer only.
2. **First package: `apps/documents`** (10 KB, the PDF reader, few imports).
   - Install it from `/data`, open it, close it, update it, power-cut it in the emulator.
   - Measure open time against built in. Remove the built-in copy only after that.
3. **Hardware measurements with the owner** (RAM boot first, then flash), on the EL71 and the
   owner's S75 (Spansion):
   - NOR read speed from the apps partition (`memcpy` and CRC of 1 MB);
   - `rom-bench`'s codec kernel from the fw region, the apps partition and SDRAM;
   - erase and program time for 1 MB in the apps partition;
   - that the region is cached (time with the region mapped uncached as a control);
   - that `/data` writes during an app's run cost nothing (the `fw89 rww` test with the
     code in apps).
4. **`libfw89_readers`** as the first library package (exports for documents, viewer, archive).
5. **The updater package and the boot stage**, with the emulator power-cut tests (the
   emulator's instant flash operations limit what can be tested there, so the owner does
   the hardware cuts).
6. **FFmpeg, then the Java VM with MIDP**, each with a hot section. Compare video (MVI, Aloe
   Vera) and `java_bench.py` against D83's figures in the memory-timing mode, then on the phone.

## Caveats

- All times are the emulator's, by the phone's clock. The default mode doesn't model memory at
  all. The memory mode uses bsp-fitted EL71 costs and gives the S75 the same costs, although
  the S75's NOR runs at half the clock. Relative results (ARM against Thumb, PIC, copy rate
  against SDRAM) are robust. NOR against SDRAM and all flash program and erase times need the
  phone.
- The relocation count of FFmpeg and the VM is an estimate. `mkpkg.py` will print the real one.
- The E71 prototype's 0089:887E partition list is unverified.
