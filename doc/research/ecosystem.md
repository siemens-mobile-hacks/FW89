# Related projects, formats and prior art

## The bsp (pmb887x-dev)

`/workspace/pmb887x-emu/bsp` is the emulator's submodule and the newer copy. `/workspace/pmb887x-dev`
is older and lacks several drivers. The bsp is C, MIT licensed and built with CMake and
arm-none-eabi-gcc with newlib-nano.

| Part | Path | Use for FW89 |
|---|---|---|
| Board configs | `lib/data/board/*.toml` (30+ phones; `extends` includes) | Source of pins, LCD, PMIC, RAM, keymap, ADC dividers. FW89's boardgen reads them. |
| Register data | `lib/data/pmb8875.cfg`, `pmb8876.cfg`, `modules/`, `peripheral/`, `dsp/`, `cfi/` | Generated into `lib/gen/*.h` by `tools/gen_headers.pl` |
| Drivers | `lib/` (cpu clocks, irq, usart, i2c v1/v2, wdt incl. the PMIC watchdog GPIO, dmac stub, CFI flash, printf) | Thin, ~3.5k lines; reference only |
| Startup | `lib/init/start.S`, `reset_handler.c`, `header.S`, `relocate.S`; linker scripts `lib/ld/{intram,extram,flash,tcm}.ld` | Pattern for head.S and the image header |
| Unit tests | `unit/` (stm, dmac, eeprom parser, dsp-lle-*, dsp audio, lcd, dif-v2, mmci, keypad, pmic-d1094xx, rtc, usart, gptu, vic, cfi-intel, ebu, cgu, …), run with `unit/run.sh` on hardware or `/workspace/pmb887x-emu/tools/unit.py` in the emulator | **Hardware-validated reference** for every FW89 driver |
| Clock/EBU switch | `loaders/flasher89/src/clocks.c` | SRAM-resident PLL and EBU sequence |
| DSP tools | `tools/dsp/extract_dsp_firmware.pl`, `unit/dsp/DspAsm.pm` | Startup-stream extraction, DSP assembler candidate |
| Host tools | `boot.sh`, `host/` (TypeScript), `loaders/` | Serial boot of test programs |

The bsp's README asks for no AI-written contributions. FW89 sends nothing upstream; the owner
forwards anything useful (decision D7).

## Projects in /workspace

| Project | Language, license | What it offers FW89 |
|---|---|---|
| node-sie-ffs | TypeScript, MIT | Partition discovery in a fullflash (`src/fullflash/partitions.ts`), the FFS format |
| libffshit, ffnightman | C++, MIT | Siemens FFS reader and writer (FW89 uses its own sieffs, D67) |
| node-sie-serial | TypeScript, MIT | BFC, AT, BSL, DWD, OBEX protocols. A reference if FW89 later offers a PC link. |
| sieflasher, web-tools | TypeScript, MIT | Flashing and patching. The path to put FW89 on a real phone later. |
| sieobex | TypeScript, MIT | OBEX file client (FlexMem protocol spec: `/workspace/reference/doc/siemens-obex-protocol.md`) |
| bts-emulator, gsmrelay | Python/Docker | GSM network for the emulator, for future telephony tests |
| es89 | Python | Tools and docs for the stock resource formats, `tools/emu.py` |
| 7cmOS (`git.fasoley.net/fasoley-dev/7cmOS`) | C, Python, MIT | A fork of FW89 for the Nokia 6300 4G on Android's kernel and radio layer; nothing in it for FW89 ([7cmos-review.md](7cmos-review.md)) |
| sie-pit-extract | Python | Stock picture table format |
| ghidra-load | Python | Ghidra setup; `downloads/swilib-types-ELKA.h`, `cpu-EL71.txt` |
| reference/, TgSorted/ | various | Community docs, leaked manuals and sources. Reference only, never code. |

## Stock formats (FW89 doesn't need them for v1)

FW89 has its own design and its own file system, so none of these is required. They are listed in
case a later feature imports stock data.
- **Fonts:** `/workspace/es89/doc/patches/30_fonts_s68.md`, `es89/tools/fonts.py`.
- **Pictures (PIT):** `/workspace/sie-pit-extract/README.md`, `es89/tools/pit.py`.
- **Themes (.sdt, a ZIP of config and PNGs):** `es89/doc/files/themes.md`.
- **FFS:** `/workspace/reference/siemens-ffs.html`.
- **EEPROM blocks:** `/workspace/reference/papuas111/05-eeprom.md`.
- **Text:** the stock firmware uses UCS-2 strings with a length (WSHDR); file names are UTF-16LE on
  SGOLD2.

## swilib and ElfPack

**swilib** is the community's table of stock-firmware entry points: up to 1024 slots per model,
894 filled for the E71.
- The patch `/workspace/tmp/swilib_v190526.vkp`, the per-model `.vkp` files in
  `/workspace/es89/reference/swilib/`, the types in `ghidra-load/downloads/swilib-types-ELKA.h`,
  and the SDK docs in `/workspace/pmb887x-emu/new-doc/siemens_community_docs/sdk_*.md`.
- It covers files, malloc and libc, GBS messages and timers, CSM, GUI, EEPROM, sockets, Nucleus,
  lights, vibra and battery.
- ELFs call it with `swi` instructions whose immediate is the function number.

**ELFs:** community ELFs are built with arm-none-eabi-gcc (the SDK, github
siemens-mobile-hacks/sdk) or, historically, IAR. ElfPack/ELFLoader loads them.

**elfloader3-linux** (siemens-mobile-hacks) reimplements part of swilib on Linux. It is the
reference for that ABI; FW89 won't run stock Siemens ELFs (decision D17).

## Prior art

- **siemens-linux** (github Azq2/siemens-linux): a uClinux port to the EL71, loaded over serial.
  The source is not in /workspace. Its author considers a GSM stack under Linux on this chip
  unrealistic and suggested an RTOS ("LCD, DMA, timers are all there, port FreeRTOS"; Telegram
  export, 2023-09).
- **OsmocomBB:** an open GSM mobile-station stack, GPLv2+. Its layer 1 is for TI Calypso; layers 2/3
  ("mobile") are portable and talk to layer 1 over L1CTL. It once had a NuttX port (nuttx-bb).
  The candidate for FW89's future telephony (GPLv3 for the binary).
- **phoneME Feature:** Sun's open CLDC HotSpot + MIDP, GPLv2-only, with the javacall porting
  layer. The J2ME candidate (decision D16).
- **Not found:** any other alternative firmware or OS for S-GOLD phones. A 2024 chat rumour that
  someone was writing an own S68 firmware has no code behind it.

## Toolchains

**State of the container (2026-12-06):**
- Installed: `binutils-arm-none-eabi`, `gdb-multiarch`, cmake, ninja, make, Python 3, Node with
  pnpm, Perl.
- Missing: `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi`, clang/lld, Rust.
- The container loses packages now and then, so T0.1 writes an install script.

**NuttX:**
- Builds with arm-none-eabi-gcc; its build needs `kconfiglib` (Python) and `genromfs`.
- It has ARM926EJ-S ports (LPC31xx, DM320) in `arch/arm/src/arm/`.
- A custom chip and board can live outside the NuttX tree (`CONFIG_ARCH_CHIP_CUSTOM`,
  `CONFIG_ARCH_BOARD_CUSTOM`). Spike S0.1 checks this for ARM926.

**Rust:** `armv5te-none-eabi` is a tier-3 target. There are no prebuilt libraries and no
compare-and-swap atomics on ARMv5
([rustc platform support](https://doc.rust-lang.org/rustc/platform-support/armv5te-none-eabi.html)).
Rejected (decision D5).
