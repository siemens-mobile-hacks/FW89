# FW89 architecture

How FW89 is put together: its layers, boards, flash and memory maps, start-up and subsystems. The
reasons for the design rules are in [decisions.md](decisions.md) (cited as D1, D2, …), the hardware
facts in [hw/](hw/README.md).

## 1. Goals and constraints

- **Hardware.** FW89 runs on Siemens phones with PMB887x chips in place of the stock firmware,
  behind the stock bootcore. The supported phones are in [../README.md](../README.md). All have an
  ARM926EJ-S core; RAM is 16 MiB on the SGOLD2 phones and 8 MiB on the x65 (SGOLD) phones.
- **Kernel.** NuttX underneath, but replaceable without touching anything above `os/` (D4).
- **Language and license.** C17; FW89's own code is MIT (D5, D6). The images as a whole are not:
  they link the GPL-2.0-only Java VM and the AGPL-3.0 telephony stack
  ([../THIRD_PARTY.md](../THIRD_PARTY.md)). No Siemens code or data in the repository.
- **Testing.** Developed and accepted in pmb887x-emu, then tried on phones.

## 2. Layers

```
apps/        the applications, built in or as packages               -> sdk/include/fw89 + POSIX
ui/          LVGL port, app manager, theme, widgets, screens          -> platform API, lib, LVGL, sdk
sdk/src/     the SDK's calls that need no UI (settings, files, TLS)   -> lib, service headers, platform API
services/    audiod, mediad, powerd, storaged, telephony, javad, …    -> platform API, lib, codecs
lib/         bus, settings store, safefile, text and code pages, tags, paths, elfload, appstore -> POSIX only
platform/    display, input, DSP manager, power, flash map, GSM L1, SIM, glue -> hal API, hal/os.h
hal/         register-level drivers (OS-agnostic)                    -> bsp register headers, hal/os.h
os/nuttx/    NuttX custom chip "pmb887x", custom board, adapters    -> NuttX, hal, platform
os/bare/     hal/os.h for bare-metal tests                           -> hal
os/updater/  writes a firmware update after FW89 ends (updates.md)    -> os/bare, hal, platform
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
| `sdk/src` | POSIX, `lib/`, service headers (`services/*/include`), `platform/include/` (the RTC's state, for the TLS client's dates), `sdk/` (no UI), Mbed TLS and miniz (`fw89_inflate`) |
| `apps/` | `sdk/include/fw89/*.h` and POSIX only |

**Where early boot code lives:** `head.S`, the watchdog service, and the clock, EBU and SDRAM
setup touch registers, so they live in `hal/src/boot/`. Both `os/bare` and the NuttX chip use
them. `os/bare/` holds only the bare-metal main, its linker script and its `hal/os.h`
implementation with its exception vectors; it reaches the VIC through `hal/vic.h`.

**What the rules guarantee:**
- Only `os/` touches NuttX, and only `hal/` and the chip port touch registers.
- Replacing NuttX means rewriting `os/` and providing the POSIX subset the upper layers use:
  pthreads, mqueues, files, clocks.

**How the rules are enforced:**
- `scripts/lint.py`, run by `scripts/check.sh`, looks for forbidden includes
  ([testing.md](testing.md#lint-rules)).
- Each CMake target gets only its allowed include paths, and the build runs
  `tools/check_includes.py` in front of the compiler for every FW89 target, so a forbidden include
  fails the build, not only the lint.
- `hal/` also builds in `os/bare` and, like `platform/`, in host tests, so a stray NuttX include
  fails there. In the firmware both are compiled inside the NuttX build by the chip's `Make.defs`,
  where only the lint guards their includes.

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
  scripts/                         check.sh (lint, builds, host and emulator tests), setup, worktrees
  boards/                          FW89's board overlays (<phone>.toml) and images.toml
  hal/include/hal/  hal/regs/  hal/src/<block>/  hal/src/boot/
  platform/  os/nuttx/{arch/pmb887x,boards/pmb887x,adapters,patches,siegsm}/  os/bare/
  lib/  services/  ui/  apps/  sdk/{include/fw89,src}/
  dsp/                             FW89's own DSP code (decoders, SBC encoder)
  assets/                          fonts, icons, strings, TLS roots, … with their licenses
  tools/                           fw89.py (build front end), kit.py, boardgen/, fw89img/ (TypeScript),
                                   emu/, fonts/, i18n/, java/, licenses/, …
  test/host/  test/hal/  test/ui/  test/emu/<board>/goldens/
  doc/                             the documentation (doc/README.md is its index)
  third_party/                     git submodules and vendored sources (THIRD_PARTY.md)
```

## 3. Boards

- **Source of truth:** the bsp's board TOMLs, in the hwdb submodule (D7). They describe the CPU,
  pins, LCD, PMIC, RAM, key matrix and ADC dividers.
- **FW89 overlays:** `boards/*.toml` add only what FW89 needs:
  - the flash map (section 4);
  - the expected hardware ID;
  - the panel and backlight driver;
  - the DSP personality and the accepted startup-stream hashes;
  - audio routes;
  - key roles (which key is softkey left, play/pause, volume, …).
- **Images** (`boards/images.toml`, D84): one flash image serves the phones of one screen size.

  | Image | Header ID | Phones |
  |---|---|---|
  | `sgold2-240x320` | `240x320` | EL71, E71 |
  | `sgold2-132x176` | `132x176` | S75, S68 |

  The SGOLD phones (S66, S65 and their relatives) have an image of their own, `sgold-132x176`, which
  `tools/fw89.py` builds ([sgold-port.md](sgold-port.md)).
- **boardgen** (`tools/boardgen`, Python):
  - resolves `extends` and merges the bsp TOML with the overlay;
  - emits, per image, C tables and a const descriptor per board (`struct fw89_board`: keymap and
    roles, panel, PMIC revision, ADC channels, card, DSP, flash map, detection facts), the GPIO
    names of every board, a NuttX defconfig fragment and `flashmap.json` per board;
  - refuses an image whose boards differ in what is fixed at compile time: CPU, RAM size, panel
    size (the UI's density), backlight, PMIC and its address, flash base and size, the fw and
    apps regions, and a GPIO name's pin;
  - is tested against the bsp's own generated `board_*.h`.
- **The board at run time:** `fw89_board()` returns the descriptor the start picked
  (`hal/src/board/board_detect.c`, section 5); code that differs per phone asks it
  (`fw89_board_is(FW89_PHONE_S75)`, `fw89_board()->panel`, `fw89_board_has_gpio(pin)`), from
  `hal/` upward. `FW89_IMAGE_HAS_<PHONE>` only leaves out the code of phones the image doesn't
  carry. Services see the board through `platform/board.h` (name, image, model, the detection).
- **The bsp and hwdb submodules are read-only to FW89.** The bsp's committed `lib/gen` headers are
  used as they are, and `gen_headers.pl` is never run inside it.

## 4. Flash image

### Image layout

FW89 is linked at **0xA0080000** on the SGOLD2 phones, the stock firmware's slot, and runs in place
(XIP) from NOR; the SGOLD layouts are in [hw/sgold-flash.md](hw/sgold-flash.md).
The header carries both entry forms seen in stock firmware: the EL71 jumps through the pointer at
0x38, while the S75's stock pointer leads to a trampoline at 0x00.

| Offset | Contents |
|---|---|
| 0x00 | `ldr pc, [pc, #-4]`, then the word 0xA0080110 (FW89's entry; 0xA0080100 in RAM-boot images) |
| 0x08–0x37 | 0xFF |
| 0x38 | 0xA0080000 (the bootcore jumps through this; it leads to the trampoline at 0x00) |
| 0x3C | `"CJKT"` (the bootcore's only check) |
| 0x40 | FW89 header: magic, header version, firmware version and git id, board id (the image's id for a shared image), expected hardware ID (0 for a shared image), image size, SHA-256 of the image, the flash map (region id, start, size, flags, map version). Byte layout: [../tools/fw89img/README.md](../tools/fw89img/README.md#image-layout-0x000xff) |
| 0x100 | the bootcore's service header: 0x534C0200, the boot-key hook, 0xFFFFFFFF (D95); a second copy at 0xFE00 in SGOLD2 images |
| 0x110 | `head.S` entry, ARM state (RAM-boot images: 0x100) |

### EL71 flash map

The [E71](hw/board-e71.md) uses this same map.

One ST M58PR512LE with eight read-while-write partitions of 8 MiB
([hw/nor-flash.md](hw/nor-flash.md) facts 1, 6; verified in the emulator). fw is partition 0, the
apps area partitions 1 and 2 in one run, and the data region starts at partition 3.

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A007FFFF | kept; EELITE readable for calibration |
| fw | A0080000–A07FFFFF | FW89's image, partition 0 (7.5 MiB) |
| apps | A0800000–A0FFFFFF | apps_low: partition 1, the first part of the apps area (installed packages) |
| apps | A1000000–A17FFFFF | apps: partition 2, the rest of the apps area |
| data | A1800000–A3F3FFFF | `/data`: the phone's own file system, sieffs: everything up to EEFULL (old firmware tail, TEGIC, the FFS regions, the empty unnamed region). The stock FFS volumes in it are mounted in place, read-write |
| EEFULL | A3F40000–A3FBFFFF | kept; readable for calibration |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log in the stock's format (A halves), shared with the stock (D101, siesexit) |

### S75 flash map

Two 32 MiB Intel chips with 128 KiB blocks. Chip 1 (A0000000) has sixteen read-while-write
partitions of 2 MiB: fw lies in partitions 0–3, the apps area in partitions 4–7, and the data
region starts at partition 8. Chip 2 is at A2000000 (CS2) and declares no partitions: the data
region's tail and EEFULL share it ([hw/nor-flash.md](hw/nor-flash.md) facts 2, 3, 6, 7; verified in
the emulator).

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A005FFFF | kept; EELITE readable for calibration |
| spare | A0060000–A007FFFF | FW89's (stock UNUSED, empty). It shares the first bank with the code, so it suits only rarely written records; FW89 leaves it erased |
| fw | A0080000–A07FFFFF | FW89's image, partitions 0–3 (7.5 MiB) |
| apps | A0800000–A0FFFFFF | apps_low: the apps area; partitions 4–7 are writable at run time with a release image |
| data | A1000000–A3F9FFFF | `/data`: the phone's own file system, sieffs: everything up to EEFULL (old firmware tail, the FFS regions, the empty unnamed region). The stock FFS volumes in it are mounted in place, read-write, and leave the first 8 MiB unused |
| EEFULL | A3FA0000–A3FDFFFF | kept; readable for calibration |
| EXIT | A3FE0000–A3FFFFFF | crash and turn-off log in the stock's format (contiguous), shared with the stock (D101, siesexit) |

### S68 flash map

The S68 is an ELKA phone like the EL71: the same ST M58PR512LE, bootcore and kept regions
([hw/board-s68.md](hw/board-s68.md) facts 1–3). Its stock FFS partitions lie in
the data region in another order (FFS_2 at A1C00000, FFS_0 at A21C0000, FFS_1 at A3C80000).

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A007FFFF | kept; EELITE readable for calibration |
| fw | A0080000–A07FFFFF | FW89's image, partition 0 (7.5 MiB) |
| apps | A0800000–A0FFFFFF | apps_low: the apps area, partition 1; writable at run time while the image fits partition 0 |
| data | A1000000–A3F3FFFF | `/data`: sieffs, as on the EL71; the stock layout leaves the first 8 MiB unused |
| EEFULL | A3F40000–A3FBFFFF | kept; readable for calibration |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log in the stock's format (A halves), shared with the stock (D101, siesexit) |

### Flash map rules

- **FW89's own layout (D8).** The stock partition table doesn't define FW89's regions (the stock
  FFS volumes inside the data region are mounted in place). Only the kept regions
  (BCORE, EELITE, EEFULL) are fixed; everything else is laid out here.
- **Same slots on the phones of one image:** fw and apps sit at the same addresses, so most of the
  image layout is shared. Only the data region's end and block size differ.
- **Code and data never share a bank.** The fw banks are never programmed while FW89 runs (only
  the crash writer touches EXIT, which lies outside them). Writing `/data` therefore
  never stalls code fetches ([hw/nor-flash.md](hw/nor-flash.md) facts 7, 15).
- **Calibration is read once.** EEFULL shares a bank with the end of the data region, so the
  calibration FW89 needs from EELITE and EEFULL is read at boot and kept in RAM.
- **The data region's erase block follows the board:** 256 KiB on the EL71, 128 KiB on the S75.
- **The map is frozen per board** (its version is `map_version` in the board file, 5 on the SGOLD2
  phones). Changing it requires a migration step, or `/data` is lost. A phone flashed with map 4 or
  earlier has no such step: it is reflashed with the core and the apps file together, or the kit's
  `_Full_` file.

### The apps area

- **The area (D43, D111)** is the apps regions together, one run from fw's end, in whole
  read-while-write partitions and within ARM `BL` reach (32 MiB) of the fw region, so installed ARM
  code calls the firmware directly; boardgen and fw89img refuse a map that breaks the reach. Most
  apps and some large libraries (FFmpeg, the Java VM, CJK glyphs, dictionaries) are packages there
  and not in the image (`FW89_PACKAGED` in `CMakeLists.txt`, D131); RAM-boot payloads have no apps
  area and carry them inside. The image must fit the fw region, except where the board file allows
  it to run on (`[flash] image_into_apps`, EL71 and E71): the apps area then starts at the erase
  block after the image's end.
- The flasher preinstalls packages ([the kit](development.md#the-hardware-kit)); on the phone only
  the installer writes the area. On the SGOLD it is the stock firmware space FW89 doesn't use, per
  stock layout ([hw/sgold-flash.md](hw/sgold-flash.md) fact 8; boardgen's `SGOLD_APPS`).
  `apps_area_spans()` (`platform/apps_area.h`, `os/nuttx/boards/pmb887x/src/fw89_apps_area.c`) gives
  the spans at run time; a RAM boot has none.
- **The store (D114–D116)** is `lib/appstore` over the apps area: page-aligned records with commit
  words, each a module linked in place (direct calls into the core and its libraries, every
  relocation kept for moving and relinking), or a bundle's files. `apps_area_pieces()` cuts the
  spans at read-while-write partitions: a piece whose partition holds nothing else is written at
  run time, the rest only by the flasher (`fw89_apps_flash.c`). `sdk/src/store.c` mounts it when the
  UI starts (relinking after a core update), serves `/app` (`fw89_appfs.c`) and runs installed
  modules with their variables and hot code mapped at fixed addresses (0x9F000000–0x9FFFFFFF,
  `platform/memprot.h`). Only FW89's own apps reach it (`fw89/system/store.h`, not exported).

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
- data banks: uncached, because the file system caches in RAM and CFI status reads must not be
  cached.
- Peripherals and DSP shared RAM: strongly ordered.

Code runs from flash because copying all of it to RAM would cost about a third of 16 MiB and doesn't
fit the 8 MiB phones. Only the code that the profiles show hot during playback and Java is copied
(`.sdram_text`, D83).

**Reads of `/data` without the lock.** Every program and erase of the data region, and the EXIT
erase (`fw89_data_hold()`), runs under the MTD lock in `fw89_data.c`, and `g_seq` is odd meanwhile.
A read copies from the uncached data banks without the lock when `g_seq` is even, no NOR operation
is in progress (`hal_cfi_busy()`) and `g_seq` is unchanged after the copy, and reads under the lock
otherwise. On ARMv5 a NuttX mutex is software atomics through veneers, and a mount makes many small
reads. The crash writer masks interrupts for each operation and leaves every partition in read-array
mode, so it needs no count. `fw89_sgold_storage.c` does the same on the S66 with `bus_lock` (which
also covers every pool switch) and `bus_seq`: its writable mount verifies every read and checks the
whole tree, about 200k reads, and may write (its repairs after a cut of power,
[hw/sgold-ffs.md](hw/sgold-ffs.md)).

**S66 code space** is tight: the image runs in place from A0840000 to A0E00000, before the first
data bank. On SGOLD images sieffs's mount and object layers (`sieffs_api.c`, `sieffs_object.c`)
build as Thumb (board `Make.defs`), 9 KiB smaller with no change in mount time. The scan, the SGOLD
tree check and the VFS glue stay ARM. None of their callees returns with `mov pc, lr`, which does
not interwork.

### Building an image

`tools/fw89.py build` generates the board tables (boardgen), builds NuttX with Make (kernel, chip,
board, hal, platform, os adapters, sieffs, vfat) in a copy of the submodule and exports it, builds
the rest (lib, services, ui, apps, LVGL, codecs, generated fonts and strings) with CMake against the
export, and makes the image from the ELF (`fw89img mkimage`). The steps are in
[development.md](development.md#what-build-does).

### Making a flash for the emulator

`tools/fw89img/fw89img build-flash --board el71 --base $FW89_FULLFLASH_EL71 --image fw89-el71.img
--out build/el71/flash.bin` (what `tools/fw89.py flash` runs):
1. Check that the base fits the board: flash size, bootcore version, and that each kept region
   in `boards/<phone>.toml` holds data (a blank kept region means a wrong board or a damaged dump).
   Abort on any mismatch. The stock partition table is not consulted (D8).
2. Check another phone of a shared image the same way (`--also`).
3. Write the image, the apps area (erased, with the preinstalled packages) and the data region
   (erased, or a data image: `--data-image`). FW89 formats an empty data region at its first boot.
4. Verify that the kept regions (BCORE, EELITE, EEFULL) are byte-identical to the base.
   Refuse to write the output otherwise.
5. Put the emulator's `.esn` sidecar next to the output: the base's own, or the one cached for
   the base's hash.

The image carries the DSP startup stream, audio script and other stock data it uses (D124); nothing
of it goes into the flash outside the image. **For real phones,** the same regions are written from
the kit's files ([install.md](install.md)), which never contain the bootcore.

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
   - set the PLL ([hw/clocks.md](hw/clocks.md));
   - set the EBU timings for the flash;
   - then initialise SDRAM.

   No EBU or SDRAM change ever runs from NOR or SDRAM.
5. **Enter the OS:**
   - install the vectors, build the page table, enable the MMU and caches;
   - copy `.data`, zero `.bss`;
   - start NuttX (`nx_start`).
6. **Interrupts and timers:**
   - The Infineon VIC feeds `arm_decodeirq`.
   - FIQ has a stack of its own and only logs. NuttX's ARM9 code starts every thread with FIQ
     masked, so anything on FIQ needs its own design.
   - GPTU0 raises the tick interrupt, measured against STM at start; NuttX's ticks follow STM,
     the clock source ([hw/timers.md](hw/timers.md) fact 11). USART0 is the console.
7. **Vectors and SVC:** the SVC handler is NuttX's own; there is no foreign-SWI hook (D17).
   The chip owns the head and the vector table. Vectors are high (0xFFFF0000), one 4 KiB SRAM
   page; VA 0 stays unmapped so NULL dereferences fault.
8. **Board init:**
   - I2C and the PMIC ID;
   - a watchdog thread with a liveness check, so a hung service resets the phone;
   - keypad, panel and backlight, RTC;
   - MTD and sieffs, MMCI and vfat (on phones with a card slot); in the UI's builds the panel
     comes up on a thread of its own while the storage mounts (`pmb887x_board.c`): its power-up
     is mostly waits (about 0.7 s on the S66's LR38826), so the boot image follows the mounts at
     once. The UI's theme is in `/data/fw89var/settings`, so the image itself waits for the mount.
     `sgold: <volume> mount took N ms, at T ms` and `display: first frame at T ms` (from reset)
     time it;
   - DSP boot;
   - finally `fw89_main` (`services/init`), which starts the services and the UI.

## 6. Subsystems

### Display

- **Driver chain:** `hal/dif` (DIF v2 on an 8-bit bus, pixels by PL080 DMA in packets,
  asynchronous with completion callbacks) → panel interface (probe, init, window, write, address
  mode, sleep) in `platform/display`. Panels: JBT6K71 (EL71, mounted 180°: x is mirrored) and
  SSD1286 (S75, behind the W2182, which an S75 board step powers, resets and puts in bypass), and
  the variants other phones carry (`platform/display/*.c`). Facts and init sequences:
  [hw/display.md](hw/display.md).
- **API:** LVGL's flush callback calls `display_flush_async()` from
  `platform/include/platform/display.h` directly; there is no NuttX LCD device. A
  full-screen update takes about 15 ms in the emulator on the EL71 and the S75.
- **Rendering:** LVGL renders partial areas into SRAM buffers. After a D-cache clean, DMA copies
  them into the panel's own memory; there is no full framebuffer.
- **Canvases** for apps and Java are SDRAM surfaces.
- **Backlight** goes through the PMIC (`hal/light`): five levels, the boost converter enabled
  with it.

### Input

- `hal/keypad` sets the matrix up from the board tables. The controller scans and debounces,
  and interrupts on changes; there is no hardware repeat ([hw/keypad.md](hw/keypad.md)).
- END arrives through the PMIC on KP_IN0. The EL71 slider is two GPIOs on SCU external
  interrupts (`hal/gpio`).
- `platform/input` delivers press, release, repeat (after 500 ms, then every 150 ms), long-press
  (700 ms) and slider events with timestamps. The repeat and long-press timing is software. On
  NuttX they come from `/dev/keys`, which keeps a queue per open file.
- **Roles.** The UI maps keys to roles: softkeys left/centre/right, navigation, END, app switcher,
  music, play/pause, camera, volume. They are set in `boards/<board>.toml` `[keys]`; code uses
  roles, never key names. Game actions are mapped per board for apps.
- **END (D20):** a press goes to the idle screen and leaves the app running; held, it goes back one
  screen. On the idle screen a press opens the END menu (switch off, restart, GSM on/off) and
  holding it turns the screen off ([ui/README.md](ui/README.md)).
- END is ignored until its first release after power-on.

### Storage

How the volumes are chosen, written and repaired is in [storage.md](storage.md).

- **NOR:** `hal/cfi` (Intel/ST command set 0001 and the AMD set of the Spansion parts: buffered
  program, block erase, suspend and resume, read-while-write per bank or partition) → a NuttX MTD
  partition from the flash map → sieffs at `/data`.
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
  read-write; the NOR driver programs and erases only those volumes' blocks (D38).
- `/rom` is the image's own read-only files (ROMFS, `fw89_rom.c`): FW89's MIDP 2.0 classes.
  `/app` is the installed packages' files.
- Caches (thumbnails, library index) are single pack files; files on `/data` are replaced, never
  rewritten in place (D28, `lib/safefile`).
- **Card:** `hal/mmci` plus the SD protocol in `platform/sd` → block device `/dev/mmcsd0` → vfat
  with long names at `/card`, mounted and unmounted by storaged. The card is found by probing it at
  boot and on every card-detect edge (D25; [hw/mmci.md](hw/mmci.md)). Phones without a slot, such as
  the S68, keep media in `/data`, and the UI must not assume a card.
- **USB:** on SGOLD2, powerd signals cable changes to storaged, whose worker offers the card and
  FAT16 views of the internal volumes as mass storage and publishes its state on the bus for
  `apps/usb` ([usb.md](usb.md)).
- **Paths:** POSIX only, `/data` and `/card`; no drive letters (D17).

### DSP and audio

**DSP manager** (`platform/dsp`) owns:
- the DSP: reset, the boot protocol and the three command pipes, with per-pipe queues and
  completion interrupts;
- the startup stream the image carries, extracted from the user's fullflash and checked against
  the board's hashes at build time (`tools/dsp_bundle.py`), checked again by mask-ROM ID and hash
  before the boot; the phone's flash is never read for it, in flash images and RAM boot alike (D12);
- FW89's own DSP code: WRITE_PROG after the stream's BRANCH (D23) and run-time overlays the same
  way, plus routes for user-extension command IDs 53–66 written last. This code is FW89's (MIT),
  built into the image as read-only data next to the bundled stock stream.

**Pipe use:** pipe 0 is GSM layer 1's, pipe 1 carries configuration, pipe 2 carries PCM.

**Audio routing** (D85): the phone's stock audio-routing script decides the DSP's
processing graph and the PMIC's paths and gains, as on the stock firmware
([hw/audio-scripts.md](hw/audio-scripts.md)).
- *Interpreter* (`platform/audio/route_script.c`, MIT, written from that page): walks the
  script's decision tree for one request and executes its commands through callbacks. Plain C,
  bounds-checked, so the host tests run it against `tools/audio_scripts.py` (the oracle).
- *Requests* (`platform/dsp/routing.c`, `platform/audio_route.h`): the script is the image's own
  copy, bundled from the fullflash and hash-checked at build time (D124). The PCM player (`pcm.c`)
  and the synth (`midi.c`) are among its users: open is "on" or "e12", a volume step "e14", close
  "e13" or "off". The players keep only what the stock players send themselves: the PCM buffer
  protocol with its start and stop DCONF_PCMA, the synth's waves and frames.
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

**audiod** ([audiod.md](audiod.md), [audiod-decoders.md](audiod-decoders.md)):
- *Decoder registry:* one backend per format, ranked **FW89 DSP decoder > ARM decoder** (D11). A
  format gets a DSP backend as soon as one passes its tests: FLAC (D55), MP3 (D108) and AAC-LC
  (D122) have one, automatic wherever the DSP takes FW89 code.
- *ARM decoders:*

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
- *Audio focus:* one player plus system beeps; a call has priority.

### Power

**powerd** ([powerd.md](powerd.md)) handles:
- the boot reason, from the PMIC; charger present at power-on → charge-only mode;
- power-off: from the END menu, or at a critically low battery → sync files → DSP `PW_DOWN` → LCD
  off → PMIC off;
- the battery gauge, read from the ADC battery channel with the board's divider and EELITE
  calibration (read only), through a voltage curve with smoothing;
- the low-battery warning and shutdown;
- the backlight timeout and brightness, and the keypad lock;
- the CPU clock's governor and sleep ([sleep.md](sleep.md), [power-wakeups.md](power-wakeups.md)).

**Charging** on real phones is safety-critical: conservative limits, temperature check, and owner
review before any hardware test. In the emulator, charging is mostly unmodelled and is checked by
PMIC traces.

### Time and settings

- The RTC driver feeds `CLOCK_REALTIME`.
- **lib/settings** is a typed key-value store with namespaces. Each namespace is one small file
  under `/data/fw89var/settings`, replaced through lib/safefile so that a power cut leaves the old
  values or the new ones (D28), and changes are notified on the bus (`BUS_TOPIC_SETTINGS`).

### Network

- **NuttX's IPv4 stack** (TCP, UDP, the loopback device, `/dev/net/tun`, a RAM routing table, the
  DNS client) is selected by `os/nuttx/boards/pmb887x/configs/common/net.defconfig`, which the
  `fw89*` defconfig fragments include; `nsh` and `bare` don't.
- **GPRS** reaches it through a TUN device: `os/nuttx/siegsm/osmo_tun.c` is osmocom-bb's
  `osmo_tundev`/`osmo_netdev` over that device and the socket ioctls; a PDP context is a TUN
  interface with the default route through it. Bluetooth PAN has one of its own
  ([pan-ssh.md](pan-ssh.md)).
- **The browser** (`apps/browser`, [browser.md](browser.md)) uses it for `http` and `https`.
  `services/init` has the console's `net status` and the loopback test server (`httpd`,
  with `--tls` in debug builds) the tests load a page from.
- **TLS** is the SDK's (`fw89_tls_*` in `sdk/src/tls.c`) on Mbed TLS, built from
  `third_party/tls` with FW89's configuration (D59): a client that verifies a
  server's chain against the root bundle of `assets/tls/cacert.pem` (compiled in as DER by
  `tools/tls/gen_roots.py`), the host name and the clock (`platform/rtc.h` says whether the RTC
  was set). Its random numbers are NuttX's entropy pool (`CONFIG_CRYPTO_RANDOM_POOL`, seeded by
  the board) through `/dev/urandom`; there is no hardware RNG on the chip that FW89 knows of.

### Messaging

- **lib/bus:** each service owns a POSIX message queue.
- **Messages:** small (≤64 bytes) and fixed-format. They carry IDs and paths, never pointers into
  another service's memory.
- **Patterns:** request/reply, plus publish/subscribe topics (`lib/bus/include/bus/types.h`:
  battery, playback, settings, storage, media, telephony, Java).
- **UI loop:** the UI thread drains its queue between LVGL timer runs.

### UI

- **Toolkit:** LVGL v9, RGB565, on one thread. The design is in [ui/README.md](ui/README.md).
- **App manager** (`ui/appmgr`): the table of built-in and packaged apps and the app lifecycle.
  - **Several apps run at once (D20).** Each running app keeps its own screen stack. Going to
    the idle screen or switching apps pauses an app without closing it.
  - **The switcher** lists the running apps with their current screens; you switch to one or
    close it. A limit on running apps (from the memory budget) closes the least recently used.
  - A system-modal layer for alerts, charging, low battery, keypad lock and calls.
- **Chrome:** a status bar and a softkey bar.
- **Theme:** generated from the design tokens (`doc/ui/tokens.json`), with two density classes:
  compact (132x176) and regular (240x320).
- **i18n:** string catalogs compiled to C tables; English and Russian.
- **Text input:** multi-tap and an own predictive input (D139;
  [ui/README.md](ui/README.md#predictive-text-t9)).

### Fonts and text

- **Regular density:** Noto fonts (OFL), subset with `lv_font_conv`. Latin, Greek,
  Cyrillic, Hebrew and Arabic (with LVGL's shaping and BiDi) at 4 bpp; CJK, kana and Hangul at
  2 bpp as a fallback for tags and file names.
- **Compact density:** pixel fonts at their native size, 1 bpp, and pixel-art icons (D35): Ark
  Pixel, Fusion Pixel 12 for CJK, misc-fixed and Unifont for Hebrew and Arabic.
- Rarely used scripts are left out. The CJK glyphs are a package of the installed images; RAM-boot
  payloads go without them.

### Media

**mediad** ([mediad.md](mediad.md)):
- reads tags: ID3v1 and v2.2–2.4 (Latin-1, UTF-16 with and without BOM, UTF-8, plus a "legacy
  encoding" setting for cp1251), MP4 `ilst`, Vorbis comments, FLAC PICTURE;
- extracts cover art (JPEG via libjpeg-turbo with scaled decode, PNG via lodepng) and keeps
  thumbnails, stored as RGB565, in one pack file;
- maintains the library index (one binary file), the play queue, repeat and shuffle, and
  background-playback state.

The idle-screen widget, the side keys and the headset button send commands over the bus.

### SDK and app model

- **Apps compile only against `sdk/include/fw89`** and POSIX; [../sdk/README.md](../sdk/README.md)
  lists the headers and the rules. It covers the app lifecycle, UI helpers, input, surfaces,
  timers, status events, settings, files, media, video, telephony, Java, the network and more.
- **Split:** `ui/` implements the UI calls (it owns the UI thread); `sdk/src` the rest, on `lib/`.
- **Versioned:** `FW89_API_VERSION` (`fw89/version.h`), and each public structure has a version of
  its own.
- **Packages** ([apps-store.md](apps-store.md)) are ELF modules (`.pkg89`) installed into the apps
  area, or run from a file. The firmware's exports are `sdk/exports-firmware.txt` and
  `sdk/exports-libc.txt`; `sdk/fw89_api_table.h` is the SDK as one function table, generated from
  the headers, and the build checks that it is complete.
- **`lib/elfload`** handles ARM ELF relocations (ABS32, REL32, CALL, JUMP24, THM_CALL, RELATIVE,
  GLOB_DAT, JUMP_SLOT) with an I-cache sync.
- **An app's console command** (`struct fw89_app_def.command`): in debug builds
  `fw89 <id> ARGS...` reaches the app on the UI thread, started if need be.

### Telephony, Java and Bluetooth

| Feature | Where |
|---|---|
| Telephony | GSM layer 1 and the Osmocom stack are in `third_party/siegsm`, FW89's port in `platform/gsm` and `os/nuttx/siegsm`, the service in `services/telephony` ([gsm.md](gsm.md), [gsm.md](gsm.md)) |
| Java | phoneME's CLDC 1.1 VM (`third_party/j2me`), its host javad (`services/java`) and FW89's own MIDP 2.0 (`services/java/midp`); the SDK's `fw89/java.h` runs programs and MIDlets for the Java app ([java.md](java.md)) |
| Bluetooth | `services/bluetooth` over USART1 ([bluetooth.md](bluetooth.md)) |

## 7. Room for what comes later

What is planned or missing is in [roadmap.md](roadmap.md).

## 8. Memory budgets

RAM is budgeted for the 8 MiB phones: about 1.5 MiB for the kernel, drivers and services, 1.5 MiB
for the UI (LVGL's heap, screens), 1 MiB for audio (PCM ring, read-ahead, decoder state), which
leaves at least 3 MiB for apps. The image must fit the fw region (7.5 MiB on SGOLD2). `fw89 free`
and `fw89 heap` show what a phone really has ([debug-console.md](debug-console.md)).

## 9. Testing

`scripts/check.sh` runs lint, the builds, the host tests (ctest: libraries, services' logic, codecs
against golden decodes, UI screens rendered by LVGL off-screen) and the emulator tests (boot,
scripted key flows with screenshot comparison, WAV capture checks). A tier is skipped, and reported
as skipped, when its prerequisites are missing; the emulator tier and the builds need the user's own
fullflashes. HAL drivers have bare-metal tests of their own. Debug builds read test settings (a
fixed clock, no animations) and report the current screen on the serial console, so screenshots and
assertions are repeatable. All of it is described in [testing.md](testing.md).
