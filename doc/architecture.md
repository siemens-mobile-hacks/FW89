# FW89 architecture

How FW89 is put together. The reasons are in [decisions.md](decisions.md) (cited as D1, D2, …),
the facts in [research/](research/). Anything marked **(verify)** is an assumption that a roadmap
task has to confirm.

## 1. Goals and constraints

- **Hardware.** Runs on PMB887x phones in place of the stock firmware, behind the stock
  bootcore (D3).
  - Version 1: EL71 (ELKA family, 240x320) and S75 (x75 family, 132x176), both with a card slot
    (D2). Phones without a slot, such as the S68, come later.
  - All later targets have an ARM926EJ-S core.
  - RAM is 16 MiB on the SGOLD2 phones and 8 MiB on the x65 phones, so the design stays within
    8 MiB where it can.
- **Kernel.** NuttX underneath, but replaceable without touching anything above `os/` (D4).
- **Language and license.** C17 and MIT (D5, D6). No Siemens code or data in the repo (D1, D14).
- **Testing.** Developed and accepted in pmb887x-emu (D3, D13).

## 2. Layers

```
apps/        idle, menu, player, files, settings, about, charge      -> sdk/include/fw89 + POSIX
ui/          LVGL port, app manager, theme, widgets, screens          -> platform API, lib, LVGL, sdk
sdk/src/     the SDK's calls that need no UI (settings, files, TLS)   -> lib, service headers, platform API
services/    audiod, mediad, powerd, settingsd, timed, storaged      -> platform API, lib, codecs
lib/         bus, settings store, safefile, text and code pages, tags, paths, elfload, appstore -> POSIX only
platform/    display, input, DSP manager, power, flash map, GSM L1, SIM, glue -> hal API, hal/os.h
hal/         register-level drivers (OS-agnostic)                    -> bsp register headers, hal/os.h
os/nuttx/    NuttX custom chip "pmb887x", custom board, adapters    -> NuttX, hal, platform
os/bare/     hal/os.h for bare-metal tests                           -> hal
```

<a id="layers"></a>
| Layer | May include |
|---|---|
| `hal/` | freestanding libc, the bsp's generated register headers (through `hal/regs/pmb887x.h`), `hal/os.h` |
| `platform/` | `hal/include/hal/*.h`, `hal/os.h` |
| `os/nuttx/` | NuttX (`<nuttx/*>`, `<arch/*>`), `hal/`, `platform/` |
| `lib/` | POSIX and other `lib/` only (lint rule `layering-lib`) |
| `services/` | POSIX, `platform/` API, `lib/`, codecs (`audiod` only); `services/java` also the build's copy of phoneME's headers (`FW89_PHONEME/include`, outside the tree's sources) |
| `services/init` | as services, plus `ui/include/` (it starts the UI and passes it the UI's debug commands) and `sdk/include/fw89/` (the debug builds' TLS test server shares the SDK's TLS client: its random source, and the trust it gives the test CA) |
| `ui/` | as services, plus LVGL and `sdk/` (ui/ implements the SDK's UI calls; `sdk/src/sdk_port.h`) |
| `sdk/src` | POSIX, `lib/`, service headers (`services/*/include`), `platform/include/` (the RTC's state, for the TLS client's dates), `sdk/` (no UI), Mbed TLS and lodepng (`fw89_inflate`) |
| `apps/` | `sdk/include/fw89/*.h` and POSIX only |

**Where early boot code lives:** `head.S`, the watchdog service, and the clock, EBU and SDRAM
setup touch registers, so they live in `hal/src/boot/`. Both `os/bare` and the NuttX chip use
them. `os/bare/` holds only the bare-metal main, its linker script and its `hal/os.h`
implementation with its exception vectors; it reaches the VIC through `hal/vic.h`. The register shim `hal/regs/pmb887x.h` (which includes the bsp's generated
headers) is created by T1.3, the first task that needs it.

**What the rules guarantee:**
- Only `os/` touches NuttX, and only `hal/` and the chip port touch registers.
- Replacing NuttX means rewriting `os/` and providing the POSIX subset the upper layers use:
  pthreads, mqueues, files, clocks.

**How the rules are enforced:**
- `scripts/check.sh` greps for forbidden includes.
- Each CMake target gets only its allowed include paths.
- The build runs `tools/check_includes.py` in front of the compiler for every FW89 target, so a
  forbidden include fails the build, not only the lint. Include paths alone can't keep NuttX out
  of the upper layers: NuttX's POSIX headers include `<nuttx/…>` themselves.
- `hal/` and `platform/` also build in a host configuration and in `os/bare`, so a stray NuttX
  include fails the build. (Since T3.2, `platform/` is compiled inside the NuttX build by the
  chip's `Make.defs`, next to `hal/`; there only the lint guards its includes.)

### hal/os.h

The contract between the drivers and whatever OS is underneath. It is implemented by
`os/nuttx/adapters/` and `os/bare/`.
- **Interrupts:** `hal_irq_attach(irq, handler, arg)`, `hal_irq_enable/disable/set_prio`,
  `hal_irq_save/restore`.
- **Time:** `hal_udelay`, `hal_msleep`, `hal_time_us`.
- **Locks:**
  - `hal_mutex_*` and `hal_sem_*`, with opaque fixed-size storage. A `static_assert` checks that
    the OS types fit.
  - `hal_sem_post` is safe in interrupts.
- **Cache and DMA:** `hal_dcache_clean/invalidate(range)`, `hal_dma_alloc`.
- **Diagnostics:** `hal_log(level, fmt, …)`, `hal_panic`.

**Driver style:**
- Drivers are asynchronous with completion callbacks, and blocking helpers wait on a `hal_sem`.
- No driver allocates memory after init.
- Registers are accessed only through the generated headers.

### Repository layout

```
FW89/
  LICENSE README.md AGENTS.md BRIEF.md THIRD_PARTY.md CMakeLists.txt (the firmware userland)
  cmake/arm-none-eabi.cmake        toolchain file of the firmware build
  scripts/check.sh                 lint, builds, host tests, emulator tests (section 9)
  boards/                          FW89 board overlays: el71.toml, s75.toml (+ shared family files)
  hal/include/hal/  hal/regs/  hal/src/<block>/  hal/src/boot/
  platform/  os/nuttx/{arch/pmb887x,boards/pmb887x,adapters}/  os/bare/
  lib/  services/  ui/  apps/  sdk/{include/fw89,src}/  dsp/
  assets/{fonts,icons,strings}/    sources with their licenses
  assets/tls/                      the root certificate bundle and its provenance
  third_party/tls/                 FW89's configuration and build of third_party/mbedtls
  tools/                           fw89.py (build front end), boardgen/, fw89img/ (TypeScript),
                                   emu/, fonts/, i18n/
  test/host/  test/emu/<board>/goldens/
  doc/                             this document, decisions, roadmap, tasks, research, hw,
                                   emu-gaps, spikes, ui/
  third_party/                     git submodules: nuttx, nuttx-apps (bring-up and debug only),
                                   lvgl, sieffs, siegsm, bsp, mbedtls, codecs/*
```

## 3. Boards

- **Source of truth:** the bsp's board TOMLs (D7). They describe the CPU, pins, LCD, PMIC, RAM,
  key matrix and ADC dividers.
- **FW89 overlays:** `boards/*.toml` add only what FW89 needs:
  - the flash map (section 4);
  - the expected hardware ID;
  - the panel and backlight driver;
  - the DSP personality and the accepted startup-stream hashes;
  - audio routes;
  - key roles (which key is softkey left, play/pause, volume, …).
- **Images** (`boards/images.toml`, D84): one flash image serves the phones of one screen size.
  The S75 and S68 share `sgold2-132x176` (header ID `132x176`). The EL71 and E71 share
  `sgold2-240x320` (header ID `240x320`).
- **boardgen** (`tools/boardgen`, Python):
  - resolves `extends` and merges the bsp TOML with the overlay;
  - emits, per image, C tables and a const descriptor per board (`struct fw89_board`: keymap and
    roles, panel, PMIC revision, ADC channels, card, DSP, flash map, detection facts), the GPIO
    names of every board, a NuttX defconfig fragment and `flashmap.json` per board;
  - refuses an image whose boards differ in what is fixed at compile time: CPU, RAM size, panel
    size (the UI's density), backlight, PMIC and its address, flash base and size, the fw, stock,
    crashlog and apps regions, and a GPIO name's pin;
  - is tested against the bsp's own generated `board_*.h`.
- **The board at run time:** `fw89_board()` returns the descriptor the start picked
  (`hal/src/board/board_detect.c`, section 5); code that differs per phone asks it
  (`fw89_board_is(FW89_PHONE_S75)`, `fw89_board()->panel`, `fw89_board_has_gpio(pin)`), from
  `hal/` upward. `FW89_IMAGE_HAS_<PHONE>` only leaves out the code of phones the image doesn't
  carry. Services see the board through `platform/board.h` (name, image, model, the detection).
- **The bsp submodule is read-only to FW89.** Its committed `lib/gen` headers are used as they
  are, and `gen_headers.pl` is never run inside it.

## 4. Flash image

### Image layout

FW89 is linked at **0xA0080000**, the stock firmware's slot, and runs in place (XIP) from NOR.
The header carries both entry forms seen in stock firmware: the EL71 jumps through the pointer at
0x38, while the S75's stock pointer leads to a trampoline at 0x00
([research/flash-and-boot.md](research/flash-and-boot.md)).

| Offset | Contents |
|---|---|
| 0x00 | `ldr pc, [pc, #-4]`, then the word 0xA0080110 (FW89's entry; 0xA0080100 in RAM-boot images) |
| 0x08–0x37 | 0xFF |
| 0x38 | 0xA0080000 (the bootcore jumps through this; it leads to the trampoline at 0x00) |
| 0x3C | `"CJKT"` (the bootcore's only check) |
| 0x40 | FW89 header: magic, header version, firmware version and git id, board id (the image's id for a shared image), expected hardware ID (0 for a shared image), image size, SHA-256 of the image, the flash map (region id, start, size, flags, map version), DSP slot address. Byte layout: [../tools/fw89img/README.md](../tools/fw89img/README.md#image-layout-0x000xff) |
| 0x100 | the bootcore's service header: 0x534C0200, the boot-key hook, 0xFFFFFFFF ([D95](decisions.md#d95-flash-images-answer-the-bootcores-service-hook)); a second copy at 0xFE00 in SGOLD2 images |
| 0x110 | `head.S` entry, ARM state (RAM-boot images: 0x100) |

### EL71 flash map

The [E71](hw/board-e71.md) uses this same map.

One ST M58PR512LE with eight read-while-write partitions of 8 MiB ([hw/nor-flash.md](hw/nor-flash.md)
facts 1, 6; verified in the emulator). fw is partition 0; apps_low, stock and crashlog lie in
partition 1, apps is partition 2, and the data region starts at partition 3.

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A007FFFF | kept; EELITE readable for calibration |
| fw | A0080000–A07FFFFF | FW89 image, partition 0 (D111). Until FFmpeg is a package the 8.0 MiB image runs on into apps_low; the apps area then starts at the erase block after its end |
| apps | A0800000–A0F7FFFF | apps_low: the first span of the apps area, installed packages (D111) |
| stock | A0F80000–A0FBFFFF | Vendor data copied from the user's fullflash at build time (D19): the DSP startup stream (kept for the install tools; the DSP boots from the image's own copy, D12), the audio script, the temperature table, the MIDI bank and any temporary stock routines, behind an index ([layout](../tools/fw89img/README.md#stock-region-layout)). Kept outside the image so it survives updates |
| crashlog | A0FC0000–A0FFFFFF | unused (the crash writer moved to EXIT, D101); images leave it as it is |
| apps | A1000000–A17FFFFF | the apps area's second span, 8 MiB (D43, D111) |
| data | A1800000–A3F3FFFF | `/data`: the phone's own file system, sieffs (D67, D68): everything up to EEFULL (old firmware tail, TEGIC, the FFS regions, the empty unnamed region). The stock FFS volumes in it are mounted in place, read-write (installed images: D93; RAM boot: D38) |
| EEFULL | A3F40000–A3FBFFFF | kept; readable for calibration |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log in the stock's format (A halves), shared with the stock (D101, siesexit) |

### S75 flash map

Two 32 MiB Intel chips with 128 KiB blocks. Chip 1 (A0000000) has sixteen read-while-write
partitions of 2 MiB: fw lies in partitions 0–3, the apps area, stock and crashlog in partitions 4–7,
and the data region starts at partition 8 (flash map 4, D114). Chip 2 is at A2000000 (CS2) and declares no partitions: the data
region's tail and EEFULL share it ([hw/nor-flash.md](hw/nor-flash.md) facts 2, 3, 6, 7; verified in
the emulator).

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A005FFFF | kept; EELITE readable for calibration |
| spare | A0060000–A007FFFF | FW89's (stock UNUSED, empty). It shares the first bank with the code, so it suits only rarely written records; v1 leaves it erased |
| fw | A0080000–A07FFFFF | FW89 image, partitions 0–3 (held to 7.5 MiB, D111) |
| apps | A0800000–A0F7FFFF | apps_low: the apps area (D111, D114); partitions 4–7 are writable at run time (stock and crashlog aren't read, D124) |
| stock | A0F80000–A0FBFFFF | vendor code from the user's fullflash (D19), not read at run time (D124) |
| crashlog | A0FC0000–A0FFFFFF | unused (the crash writer moved to EXIT, D101); images leave it as it is |
| data | A1000000–A3F9FFFF | `/data` (from A1000000 since flash map 4, D114: the second apps range's 8 MiB; an FW89 disk from before grows into it, the stock layout leaves it unused): the phone's own file system, sieffs (D67, D68): everything up to EEFULL (old firmware tail, the FFS regions, the empty unnamed region). The stock FFS volumes in it are mounted in place, read-write (installed images: D93; RAM boot: D38) |
| EEFULL | A3FA0000–A3FDFFFF | kept; readable for calibration |
| EXIT | A3FE0000–A3FFFFFF | crash and turn-off log in the stock's format (contiguous), shared with the stock (D101, siesexit) |

### S68 flash map

The S68 is an ELKA phone like the EL71: the same ST M58PR512LE, bootcore and kept regions
([hw/board-s68.md](hw/board-s68.md) facts 1–3), so the same map. Its stock FFS partitions lie in
the data region in another order (FFS_2 at A1C00000, FFS_0 at A21C0000, FFS_1 at A3C80000).

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A007FFFF | kept; EELITE readable for calibration |
| fw | A0080000–A07FFFFF | FW89 image, partition 0 (held to 7.5 MiB, D111) |
| apps | A0800000–A0F7FFFF | apps_low: the apps area (D111, D114); its partition is writable at run time while the image fits partition 0 (stock and crashlog aren't read, D124) |
| stock | A0F80000–A0FBFFFF | vendor code from the user's fullflash (D19), not read at run time (D124) |
| crashlog | A0FC0000–A0FFFFFF | unused (the crash writer moved to EXIT, D101); images leave it as it is |
| data | A1000000–A3F3FFFF | `/data`: sieffs (D67, D68), as on the EL71; from A1000000 since flash map 4 (D114), an FW89 disk from before grows into it, the stock layout leaves the first 8 MiB unused. The stock FFS volumes in it are mounted in place, read-write (installed images: D93; RAM boot: D38) |
| EEFULL | A3F40000–A3FBFFFF | kept; readable for calibration |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log in the stock's format (A halves), shared with the stock (D101, siesexit) |

**Rules:**
- **FW89's own layout (D8).** The stock partition table doesn't define FW89's regions (the stock
  FFS volumes inside the data region are mounted in place). Only the kept regions
  (BCORE, EELITE, EEFULL) are fixed; everything else is laid out here.
- **Same slots on both phones.** fw, stock, crashlog and apps sit at the same addresses on both
  phones, so most of the image layout is shared. Only the data region's end and block size
  differ.
- **The apps area (D43, D111)** is the apps regions together: apps_low (A0800000–A0F7FFFF, the
  fw region's former second half) and apps (A1000000–A17FFFFF), whole read-while-write partitions
  apart from apps_low's share of partition 1 with stock and crashlog (EL71, S68), within ARM `BL`
  reach (32 MiB) of the fw region, so installed ARM code calls the firmware directly
  ([spikes/S9.2-xip-apps.md](spikes/S9.2-xip-apps.md)); boardgen and fw89img refuse a map that
  breaks the reach. The fw region is 7.5 MiB from map version 3: the S75/S68 image must fit it;
  the EL71/E71 image may run past it (`[flash] image_into_apps`) until FFmpeg is a package, and
  the apps area then starts at the erase block after the image's end. Images and emulator
  flashes leave the area erased unless `fw89.py flash --package` puts packages in; on the phone
  only the installer writes it (D111). The kit writes it as its own file (the apps .bin,
  [kit](development.md#the-hardware-kit)). On the SGOLD the apps area is
  the stock firmware space FW89 doesn't use, per stock layout ([hw/sgold-flash.md](hw/sgold-flash.md)
  fact 8; boardgen's `SGOLD_APPS`). `apps_area_spans()` (`platform/apps_area.h`,
  `os/nuttx/boards/pmb887x/src/fw89_apps_area.c`) gives the spans at run time; a RAM boot has none.
- **The store (D114–D116)** is `lib/appstore` over the apps area: page-aligned records with commit
  words, each a module linked in place (direct calls into the core and its libraries, every
  relocation kept for moving and relinking), or a bundle's files. `apps_area_pieces()` cuts the
  spans at read-while-write partitions: a piece whose partition holds nothing else is written at
  run time, the rest only by the flasher (`fw89_apps_flash.c`). `sdk/src/store.c` mounts it when the
  UI starts (relinking after a core update), serves `/app` (`fw89_appfs.c`) and runs installed
  modules with their variables and hot code mapped at fixed addresses (0x9F000000–0x9FFFFFFF,
  `platform/memprot.h`). Only FW89's own apps reach it (`fw89/system/store.h`, not exported).
- **Code and data never share a bank.** The fw banks are never programmed while FW89 runs (only
  the crash writer touches EXIT, which lies outside them, D101). Writing `/data` therefore
  never stalls code fetches, on both phones ([hw/nor-flash.md](hw/nor-flash.md) facts 7, 15).
- **Calibration is read once.** EEFULL shares a bank with the end of the data region, so the
  calibration FW89 needs from EELITE and EEFULL is read at boot and kept in RAM.
- **The data region's erase block follows the board:** 256 KiB on the EL71, 128 KiB on the S75.
- **The map is frozen per board.** Changing it requires a migration step, or `/data` is lost.

### Memory map at run time

| What | Where |
|---|---|
| `.text`, `.rodata`, fonts, assets | NOR, XIP, cached |
| `.ramfunc` (PLL/EBU switch, SDRAM refresh, flash program/erase, crash writer) | SRAM (96 KiB at 0x80000), copied from flash |
| L1 page table (16 KiB), exception stacks, LVGL draw buffers | SRAM |
| hot interrupt code, `memcpy` | ITCM (8 KiB at 0x01000000) |
| `.sdram_text`, flash images only: video, sound and Java hot code (970 KiB, D83) | SDRAM at 0xA8000000, copied from flash at boot |
| `.data`, `.bss`, NuttX heap (~12 MiB free on a flash boot) | SDRAM, after `.sdram_text` |

**MMU attributes:**
- fw banks and the apps region: cacheable, read-only.
- data banks: uncached, because the file system caches in RAM and CFI status reads must not be cached.
- Peripherals and DSP shared RAM: strongly ordered.

**Rejected:** copying all code to RAM, because it would cost about a third of 16 MiB and does not
fit the 8 MiB phones. Only the code that the profiles show hot during playback and Java is
copied (`.sdram_text`, D83).

**S66 stock FFS reads:** `fw89_sgold_storage.c`'s `bus_lock` covers every program, erase and pool
switch of the stock volumes, and `bus_seq` is odd while anything holds it. A read copies from the
uncached data banks without the lock when `bus_seq` is even before its copy and the same after,
and reads under the lock otherwise. A writable mount verifies every read and checks the whole
tree, about 200k reads for the S66's /data, and on ARMv5 a NuttX mutex is software atomics
through veneers: the lock cost 0.7 s of the 2.3 s mount in the emulator.

**SGOLD2 /data reads:** `fw89_data.c` does the same with its MTD lock. Every program and erase
of the data region, and the EXIT erase (`fw89_data_hold()`), runs under the lock, and `g_seq` is
odd meanwhile. A read copies without the lock when `g_seq` is even, no NOR operation is in
progress (`hal_cfi_busy()`) and `g_seq` is unchanged after the copy. The crash writer masks
interrupts for each operation and leaves every partition in read-array mode, so it needs no
count. Emulator, memory timing on: /data mounts in 143 instead of 173 ms on the EL71, 366
instead of 452 on the S75 and 331 instead of 401 on the S68.

**S66 code space:** the image runs in place from A0840000 to A0E00000, before the first data
bank, and had 112 bytes left at 5f45e4c0. On SGOLD images sieffs's mount and object layers
(`sieffs_api.c`, `sieffs_object.c`) build as Thumb (board `Make.defs`), 9 KiB smaller with no
change in mount time. The scan, the SGOLD tree check and the VFS glue stay ARM. None of their
callees returns with `mov pc, lr`, which does not interwork.

### Building an image

`tools/fw89.py build --board el71 [--debug]` (or `--board sgold2-132x176`, the S75 and S68
image, which `--board s75` and `s68` also build: [development.md](development.md#building-fw89)):
1. boardgen → generated tables, defconfig fragment, `flashmap.json`.
2. NuttX build with **Make** (kernel, chip, board, hal, platform, os adapters, sieffs, vfat)
   in a `git archive` copy of the submodule, then `make export` (S0.1). NuttX's CMake build
   only accepts Cortex cores. `libboard.a` is built before the export (otherwise the export
   leaves it out), and FW89's link step adds the chip's head object, which the export also
   leaves out. NuttX's download steps are pre-provisioned from submodules so builds work
   offline ([spikes/S0.1-nuttx.md](spikes/S0.1-nuttx.md)).
3. CMake builds the rest (lib, services, ui, apps, LVGL, codecs, generated fonts and strings)
   against the export → `build/el71/fw89-el71.elf` → `mkimage` flattens it (as `objcopy -O
   binary` would) and fills in the header → `build/el71/fw89-el71.img`. The build fails if the
   image is larger than the fw region. `--debug` builds into `build/el71-debug/`. Details:
   [development.md](development.md#building-fw89).

### Making a flash for the emulator

`tools/fw89img/fw89img build-flash --board el71 --base $FW89_FULLFLASH_EL71 --image fw89-el71.img
--out build/el71/flash.bin` (TypeScript):
1. Check that the base fits the board: flash size, bootcore version, and that each kept region
   in `boards/el71.toml` holds data (a blank kept region means a wrong board or a damaged dump).
   Abort on any mismatch. The stock partition table is not consulted (D8).
2. Extract the DSP startup stream into the stock region with an index (the install tools check
   it there; the DSP boots from the image's own copy, D12, which `tools/fw89.py build` took from
   the same fullflash): at the board overlay's `[dsp] stream` address,
   else the first chain of records from a PLOAD to P:0000 up to a BRANCH anywhere in the base,
   taken only if its SHA-256 is on the overlay's `stream_sha256` list; refuse when none is. The
   audio script (entry type 4, D85) is found the same way, by address then by hash. Copy any
   stock routines the board lists (D19) too.
3. Write the image and erase the apps and data regions, or write a data image there
   (`--data-image`). FW89 formats an empty data region at its first boot; `tools/fw89.py mkdata`
   (`third_party/sieffs/tools/sieffsimg.c`, built as `build/tools/mksieffs`) makes an image
   pre-loaded with files.
4. Verify that the kept regions (BCORE, EELITE, EEFULL) are byte-identical to the base.
   Refuse to write the output otherwise.
5. Put the emulator's `.esn` sidecar next to the output: the base's own, or the one cached for
   the base's hash ([research/emulator.md](research/emulator.md)).

**For real phones,** the same tool will later produce a region file for the flashers (sieflasher,
web-tools, V_Klay). It never contains the bootcore. The apps region gets no file: the manifest
lists it as "leave erased" (T7.4).

## 5. Boot

1. **`head.S`** (custom, in flash): SVC mode with IRQ and FIQ masked; clean and disable the
   D-cache and MMU; a temporary stack in SRAM; enable ITCM.
2. **Watchdogs:**
   - keep the PMIC watchdog GPIO (`GPIO_PM_WADOG`) toggling inside its window: too early and too
     late both reset the phone;
   - handle the SCU watchdog.
3. **Which phone (D84):** copy `.ramfunc` to SRAM, then, read-only and before any write that
   depends on the phone: `SCU_CHIPID`; the flash dies' IDs and sizes on CS0, CS2 and CS3 (from
   SRAM, each chip select's window saved and restored; CS3 only if CS2 has a die, as the stock
   probes); the HW_DET straps (hardware ID 400 + straps on the SGOLD2); the bootcore's name and
   version in the flash. They must match exactly one descriptor of the image
   (`hal/src/board/board_match.c`, host-tested); otherwise the start prints
   `FW89 <image>: Invalid HW: no board matches|several boards match: <facts>; switching the phone
   off` and switches off through the PMIC watchdog, as the stock stops on "Invalid HW". The banner
   then says `board=<b> hwid=<n>`, the start `board: <b> image=<id>, <facts>`, and `fw89 board`
   repeats it.
4. **Clocks and memory:** from SRAM, with the phone's EBU values:
   - set the PLL (values from `doc/hw/clocks.md`, T0.4);
   - set the EBU timings for the flash;
   - then initialise SDRAM.

   No EBU or SDRAM change ever runs from NOR or SDRAM.
5. **Enter the OS:**
   - install the vectors, build the page table, enable the MMU and caches;
   - copy `.data`, zero `.bss`;
   - start NuttX (`nx_start`).
6. **Interrupts and timers:**
   - The Infineon VIC feeds `arm_decodeirq`.
   - FIQ is reserved for a future GSM layer 1; for now it logs. NuttX's ARM9 code starts every
     thread with FIQ masked, so a layer 1 on FIQ needs its own design (T2.1).
   - GPTU0 raises the tick interrupt, measured against STM at start; NuttX's ticks follow STM,
     the clock source (doc/hw/timers.md fact 11; tickless later). USART0 is the console.
7. **Vectors and SVC:** the SVC handler is NuttX's own (no foreign-SWI hook, D17).
   - The chip owns the head and the vector table. Vectors are high (0xFFFF0000), one 4 KiB SRAM
     page; VA 0 stays unmapped so NULL dereferences fault (S0.1).
8. **Board init:**
   - I2C and the PMIC ID;
   - a watchdog thread with a liveness check, so a hung service resets the phone;
   - keypad, panel and backlight, RTC;
   - MTD and sieffs, MMCI and vfat (on phones with a card slot); in the UI's builds the panel
     comes up on a thread of its own while the storage mounts (`pmb887x_board.c`): its power-up
     is mostly waits (about 0.7 s on the S66's LR38826), so the boot image follows the mounts at
     once. The UI's theme is in `/data/settings`, so the image itself waits for the mount.
     `sgold: <volume> mount took N ms, at T ms` and `display: first frame at T ms` (from reset)
     time it;
   - DSP boot;
   - finally `fw89_main` (`services/init`), which starts the services and the UI.

**Verified first, in this order (T0.4, T1.3, T2.1):**
1. The CPU and peripheral state at the bootcore's jump (gdb on the stock entry).
2. A polled banner.
3. An SDRAM pattern test.
4. The first timer interrupt.
5. NSH and NuttX's `ostest`.

## 6. Subsystems

### Display

- **Driver chain:** `hal/dif` (DIF v2 on an 8-bit bus, pixels by PL080 DMA in packets,
  asynchronous with completion callbacks) → panel interface (probe, init, window, write, address
  mode, sleep) in `platform/display`. Panels: JBT6K71 (EL71, mounted 180°: x is mirrored) and
  SSD1286 (S75, behind the W2182, which an S75 board step powers, resets and puts in bypass).
  Facts and init sequences: [hw/display.md](hw/display.md).
- **API:** LVGL's flush callback calls `display_flush_async()` from
  `platform/include/platform/display.h` directly; there is no NuttX LCD device (D26). A
  full-screen update takes about 15 ms in the emulator on both phones.
- **Rendering:** LVGL renders partial areas into SRAM buffers. After a D-cache clean, DMA copies
  them into the panel's own memory; there is no full framebuffer.
- **Canvases** for apps (and later LCDUI) are SDRAM surfaces.
- **Backlight** goes through the PMIC (`hal/light`): five levels, the boost converter enabled
  with it (D26).

### Input

- `hal/keypad` sets the matrix up from the board tables. The controller scans and debounces,
  and interrupts on changes; there is no hardware repeat ([hw/keypad.md](hw/keypad.md)).
- END arrives through the PMIC on KP_IN0. The EL71 slider is two GPIOs on SCU external
  interrupts (`hal/gpio`).
- `platform/input` delivers press, release, repeat, long-press and slider events with
  timestamps. The repeat and long-press timing is software. On NuttX they come from `/dev/keys`,
  which keeps a queue per open file.
- The UI maps keys to roles: softkeys left/centre/right, navigation, END, app switcher, music,
  play/pause, volume. Game actions are mapped per board for apps.
- **END (D20):** short press goes back one screen; long press goes to the idle screen. On the
  idle screen a short press opens the END menu (switch off, restart, GSM off/on) and a long
  press turns the screen off.
- **App switcher (D20):** key [1,6] on both phones: BROWSER/OPERATOR on the S75, DIRECT LINE on
  the EL71. Roles are mapped to keys in `boards/<board>.toml` `[keys]`; code uses roles, never
  key names.
- END is ignored until its first release after power-on.

### Storage

- **NOR:** `hal/cfi` (Intel/ST command set 0001 on both phones: buffered program, block erase,
  suspend and resume, read-while-write per bank or partition; the EL71's ST M58PR512LE and the
  S75's two Intel chips) → a NuttX MTD partition from the flash map → sieffs at `/data`.
- **sieffs, the phones' own file system (D67, D68):** `third_party/sieffs` behind NuttX's
  `fs/sieffs` (patch 0005). An installed image mounts the stock volumes it recognizes in the data
  region, or one FW89 volume, `FFS_0`, over the whole region, in the phone's block layout (ELKA on
  the EL71, SGOLD2 on the S75), laid out and written as the stock firmware does; only an entirely
  erased region is formatted (D93). The layout keeps to the EL71's
  program regions by itself ([hw/nor-flash.md](hw/nor-flash.md) fact 16). A small file costs its
  bytes and one 32-byte index entry, a folder no block of its own; `statfs` counts 1 KiB blocks.
  Names are up to 126 bytes and fold case (`FW89_NAME_MAX_DATA`).
- **RAM boot** ([ramboot.md](ramboot.md)) mounts the phone's own three partitions where the
  stock firmware keeps them, `/data` (`FFS_0`), `/cache` (`FFS_1`) and `/config` (`FFS_2`),
  read-write; the NOR driver programs and erases only those volumes' blocks (D38, amended
  2026-12-11).
- `/rom` is the image's own read-only files (ROMFS, `fw89_rom.c`): FW89's MIDP 2.0 classes (D68).
- Caches (thumbnails, library index) are single pack files; files on `/data` are replaced, never
  rewritten in place (D28, `lib/safefile`).
- **Card** (both v1 phones): `hal/mmci` plus the SD protocol in `platform/sd` (after the
  validated bsp `unit/mmci/sdcard.c`) → block device `/dev/mmcsd0` → vfat with long names at
  `/card`, mounted and unmounted by storaged. The card is found by probing it at boot and on
  every card-detect edge (D25; [hw/mmci.md](hw/mmci.md)). Phones without a slot keep media in `/data`, and the UI must not assume a card.
- **Paths:** POSIX only, `/data` and `/card`; no drive letters (D17).

### DSP and audio

**DSP manager** (`platform/dsp`) owns:
- the DSP: reset, the boot protocol and the three command pipes, with per-pipe queues and
  completion interrupts;
- the startup stream the image carries, extracted from the user's fullflash and checked against
  the board's hashes at build time (`tools/dsp_bundle.py`), checked again by mask-ROM ID and hash
  before the boot; the phone's flash is never read for it, in flash images and RAM boot alike
  (D12, amended 2026-12-14);
- FW89's own DSP code: WRITE_PROG after the stream's BRANCH (D23) and run-time overlays the
  same way, plus routes for user-extension command IDs 53–66 written last. This code is FW89's (MIT), so it is built into the FW89
  image as read-only data, next to the bundled stock stream.

**Pipe use:** pipe 0 is reserved for a future layer 1, pipe 1 carries configuration, pipe 2
carries PCM.

**Audio routing** (D85, T4.6b): the phone's stock audio-routing script decides the DSP's
processing graph and the PMIC's paths and gains, as on the stock firmware
([doc/hw/audio-scripts.md](hw/audio-scripts.md)).
- *Interpreter* (`platform/audio/route_script.c`, MIT, written from that page): walks the
  script's decision tree for one request and executes its commands through callbacks. Plain C,
  bounds-checked, so the host tests run it against `tools/audio_scripts.py` (the oracle).
- *Requests* (`platform/dsp/routing.c`, `platform/audio_route.h`): the script is the image's own
  copy, bundled from the fullflash and hash-checked at build time (D124). The PCM
  player (`pcm.c`) and the synth (`midi.c`) are its users: open is "on" or "e12", a volume step
  "e14", close "e13" or "off". The players keep only what the stock players send themselves: the
  PCM buffer protocol with its start and stop DCONF_PCMA, the synth's waves and frames.
- *One owner each:* PMIC writes go through `hal_pmic_script_write()` (hal/pmic: the audio block
  only, per-type rules, the RAM-boot allow-list's script flag); DSP commands through the
  manager's pipes.
- *Waits:* open and close sleep through the script's waits, since nothing plays yet or any more.
  A volume step runs in the player's thread with its lock held, so its wait (the S75
  loudspeaker's 200 ms) suspends the request: `audio_route_poll()`, called with every block,
  resumes it when the time is up, and a step that comes meanwhile waits its turn (the latest per
  user).
- *Gains:* the PMIC gain per step that audiod's dB curve needs is an e14 request run without side
  effects, so no table repeats the script.
- `test/emu/audio_route_test.py` compares the emulator's traced PMIC writes and DSP commands with
  the oracle's simulation of the same requests.

**Personalities:** each board names one (`[dsp] personality`): its starting volume step, whether
FW89's own DSP code may load, and the synth's channel count. The command sequences are the
script's.

**audiod:**
- *Decoder registry:* one backend per format, ranked **FW89 DSP decoder > ARM decoder** (D11). A
  format gets a DSP backend as soon as one passes its tests: FLAC (D55), MP3 (D108) and AAC-LC
  (D122) have one, automatic wherever the DSP takes FW89 code.
- *ARM fallback decoders:*

  | Format | Decoder |
  |---|---|
  | MP3, AAC-LC | Helix (D106), with the synthesis as DSP jobs where the DSP takes FW89 code |
  | MPEG-2.5 MP3, HE-AAC, ADIF | AOSP/OpenCORE PacketVideo decoders (Apache-2.0, fixed point) |
  | AMR | opencore-amr |
  | Vorbis | Tremor (low-memory branch) |
  | FLAC | dr_flac |
  | WAV/IMA ADPCM | own code |

- *Container:* an own MP4 demuxer.
- *Output:* a fixed-point resampler to the DSP's 44.1 kHz I2S rate, then 640-word blocks to the
  DSP.
- *Buffering:* a 2 s PCM ring plus compressed read-ahead, so flash or card stalls don't cause
  dropouts.
- *Volume and EQ* run on the DSP (DSET_VOL, job-table biquads).
- *Routing and gain* are the stock script's (above); headset detection uses the accessory lines.
- *Audio focus:* one player plus system beeps. A future call gets priority.

### Power

**powerd** handles:
- the boot reason, from the PMIC; charger present at power-on → charge-only mode;
- power-off: END long press on the idle screen → sync files → DSP `PW_DOWN` → LCD off → PMIC off;
- the battery gauge, read from the ADC battery channel with the board's divider and EELITE
  calibration (read only), through a voltage curve with smoothing;
- the low-battery warning and shutdown;
- the backlight timeout and brightness, and the keypad lock;
- sleep: wait-for-interrupt with a tickless kernel now, deeper clock gating later.

T4.3's implementation, its thresholds and what it leaves out: [powerd.md](powerd.md).

**Charging** on real phones is safety-critical: conservative limits, temperature check, and owner
review before any hardware test. In the emulator, charging is mostly unmodelled and is checked by
PMIC traces.

### Time and settings

- **timed:** the RTC driver feeds `CLOCK_REALTIME`; timed keeps the time zone and, later, alarms.
- **settingsd:** a typed key-value store with namespaces (lib/settings). Each namespace is one
  small file, replaced through lib/safefile so that a power cut leaves the old values or the new
  ones (D28), and changes are notified on the bus. The same store later backs app record
  storage.

### Network

- **NuttX's IPv4 stack** (TCP, UDP, the loopback device, `/dev/net/tun`, a RAM routing table, the
  DNS client) is selected by `os/nuttx/boards/pmb887x/configs/common/net.defconfig`, which the
  `fw89*` defconfig fragments include; `nsh` and `bare` don't ([D57](decisions.md)).
- **The modem app's TUN** (`os/nuttx/siegsm/osmo_tun.c`) is
  osmocom-bb's `osmo_tundev`/`osmo_netdev` over that device and the socket ioctls; a PDP context
  is a TUN interface with the default route through it.
- **The browser** (`apps/browser`, [browser.md](browser.md)) is the first user: URLs, HTML to
  text, an HTTP/1.1 client of its own on POSIX sockets and the SDK's TLS client, for `http` and
  `https`. `services/init` has the console's `net status` and the loopback test server (`httpd`,
  with `--tls` in debug builds) the tests load a page from.
- **TLS** is the SDK's (`fw89_tls_*` in `sdk/src/tls.c`) on Mbed TLS, built from
  `third_party/tls` with FW89's configuration ([D59](decisions.md)): a client that verifies a
  server's chain against the root bundle of `assets/tls/cacert.pem` (compiled in as DER by
  `tools/tls/gen_roots.py`), the host name and the clock (`platform/rtc.h` says whether the RTC
  was set). Its random numbers are NuttX's entropy pool (`CONFIG_CRYPTO_RANDOM_POOL`, seeded by
  the board) through `/dev/urandom`; there is no hardware RNG on the chip that FW89 knows of.

### Messaging

- **lib/bus:** each service owns a POSIX message queue.
- **Messages:** small (≤64 bytes) and fixed-format. They carry IDs and paths, never pointers into
  another service's memory.
- **Patterns:** request/reply, plus publish/subscribe topics (battery, playback state, settings
  changes; in telephony builds the registration, for the status bar).
- **UI loop:** the UI thread drains its queue between LVGL timer runs.

### UI

- **Toolkit:** LVGL v9, RGB565.
- **App manager:** a static app table in v1 (loadable later) and the app lifecycle.
  - **Several apps run at once (D20).** Each running app keeps its own screen stack. Going to
    the idle screen or switching apps pauses an app without closing it.
  - **The switcher** lists the running apps with their current screens; you switch to one or
    close it. A limit on running apps (from the memory budget) closes the least recently used.
  - A system-modal layer for alerts, charging, low battery and keypad lock (and calls later).
- **Chrome:** a status bar and a softkey bar.
- **Theme:** generated from the approved mockups' design tokens (JSON), with two density classes:
  compact (132x176) and regular (240x320). The approved mockup page is the reference (D9; T0.3).
- **Fonts and text:**
  - Regular density (EL71): Noto fonts (OFL), subset with `lv_font_conv`. Latin, Greek,
    Cyrillic, Hebrew and Arabic (with LVGL's shaping and BiDi) at 4 bpp; CJK, kana and Hangul at
    2 bpp as a fallback for tags and file names.
  - Compact density (S75): pixel fonts at their native size, 1 bpp, and pixel-art icons (D35):
    Ark Pixel, Fusion Pixel 12 for CJK, misc-fixed and Unifont for Hebrew and Arabic.
  - Rarely used scripts are left out. Flash cost is measured in T4.2.
- **i18n:** string catalogs compiled to C tables. English first; translations are files.
- **Text input:** multi-tap, with no T9 (proprietary).

### Media

**mediad:**
- reads tags: ID3v1 and v2.2–2.4 (Latin-1, UTF-16 with and without BOM, UTF-8, plus a "legacy
  encoding" setting for cp1251), MP4 `ilst`, Vorbis comments, FLAC PICTURE;
- extracts cover art (JPEG via libjpeg-turbo with scaled decode, PNG via lodepng, both vendored for mediad since `services/` can't include LVGL; thumbnails are stored as RGB565) and keeps
  thumbnails in one pack file;
- maintains the library index (one binary file), the play queue, repeat and shuffle, and
  background-playback state.

The idle-screen widget, the side keys and the headset button send commands over the bus.

### SDK and app model

- **v1 apps compile only against `sdk/include/fw89`** (SDK v0.1, T4.4; `sdk/README.md` lists the
  headers and the calls that wait for a service). It covers the app lifecycle and the app list,
  UI helpers and the panel layout, input (press, release, repeat, game actions), RGB565 surfaces
  shown in a panel, UI-thread timers and the clock, status events (battery, card, playback,
  settings), the app's own settings and the phone's, files on `/data` with safe replacement,
  paths, and sound control. Full-screen surfaces and record storage wait for J2ME.
- **Split:** `ui/` implements the UI calls (it owns the UI thread); `sdk/src` the rest, on `lib/`.
- **Versioned:** `FW89_API_VERSION` (`fw89/version.h`).
- **Later loadable apps** (the next milestone after v1, D16) get the SDK as one function table,
  `sdk/fw89_api_table.h`, generated from the headers; the build checks that it is complete.
- **`lib/elfload`** handles ARM ELF relocations (ABS32, REL32, CALL, JUMP24, THM_CALL, RELATIVE,
  GLOB_DAT, JUMP_SLOT) with an I-cache sync.
- **An app's console command** (SDK 0.6, `struct fw89_app_def.command`, D57): in debug builds
  "fw89 <id> ARGS..." reaches the app on the UI thread, started if need be; the browser's
  `fw89 browser fetch URL` is the first.

## 7. Room for what comes later

| Feature | What v1 already provides |
|---|---|
| Loadable apps / SDK (next) | The SDK boundary, `lib/elfload`, the app manager's app table |
| J2ME via phoneME (D16, D61) | The CLDC 1.1 VM and FW89's own MIDP 2.0 are in every image (phoneME is GPL-2.0-only, so an image is GPL-2.0 as a whole: the owner's decision, D61; every image has every feature, D66; [java.md](java.md)): `services/java` hosts the VM, `services/java/midp` is the MIDP classes with their natives, the SDK's `fw89/java.h` runs CLDC programs and MIDlets, and the Java app shows a program's output or a MIDlet's full-screen frame. Without networking, sound and the Siemens extensions |
| Telephony (after v1, D30, [plan](telephony-plan.md)) | FIQ and ITCM reserved for layer 1; DSP pipe 0 reserved; audio focus with call priority; FW89's own layer 1 in `platform/gsm-l1` and OsmocomBB layer23 + libosmo-gprs in `services/telephony` over the bus, behind a build switch (AGPL-3.0 when enabled) |
| Bluetooth | [EL71 Classic discovery and PAN](bluetooth.md) via USART1 |
| USB | Hardware support remains separate |

## 8. Memory budgets (targets, measured in T7.2)

| Item | Budget |
|---|---|
| Kernel + drivers + services | 1.5 MiB RAM |
| UI (LVGL heap, screens, fonts in RAM) | 1.5 MiB |
| Audio (PCM ring, read-ahead, decoder state) | 1 MiB |
| Free for apps on 8 MiB phones | at least 3 MiB |
| FW89 image | under 15 MiB, so it fits the fw region |

## 9. Testing

**`scripts/check.sh`** runs in tiers. Each tier is skipped, and reported as skipped, when its
prerequisites are missing:
1. Lint: layering, SPDX lines, blob guard (no large binaries, no `user-rom*.inc`, no fullflash
   data).
2. Build the EL71 and S75 images, release and debug.
3. Host tests (ctest): lib, services logic, tags, codecs against golden decodes, UI screens
   rendered by LVGL off-screen.
4. Emulator tests, when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75` name the user's fullflash:
   boot, scripted key flows with screenshot comparison, WAV capture checks.

GitHub Actions can run the same script later. Without the fullflash it runs tiers 1–3 (D18).

**Emulator test support:**
- `tools/emu` drives the emulator. It is based on es89's `emu.py` and adds serial capture,
  `--sdcard`, WAV capture and PNG comparison with masks.
- Debug builds read `/card/fw89-test.cfg` or `/data/fw89var/fw89-test.cfg`: fixed clock, no animations.
  They also offer a serial test console that reports the current screen and the player state, so
  screenshots and assertions are repeatable.

**Bare-metal HAL tests** (`os/bare`, `test/hal/`, T2.3) run in the emulator in the bsp unit
tests' TAP format. The test program is a FW89 image in a copy of the fullflash, like any FW89
build, so it starts through the bootcore and `hal_boot_early()` and tests run on the real board
init; `tools/emu/haltest.py` builds, runs and judges it ([development.md](development.md#hal-tests)).
