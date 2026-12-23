# Related projects and stock formats

Projects and references outside this repository that help when working on FW89. FW89's own
dependencies, with their licences and pins, are in [../THIRD_PARTY.md](../THIRD_PARTY.md). Paths
under `/workspace` are the development machine's.

## Phone tools

| Project | Licence | What it is |
|---|---|---|
| [pmb887x-dev](https://github.com/siemens-mobile-hacks/pmb887x-dev) (the bsp) | MIT | bare-metal drivers, unit tests validated on phones, loaders. FW89 uses it as a submodule and sends nothing upstream (D7) |
| pmb887x-emu | GPL | the emulator ([testing.md](testing.md#emulator-driver), [emu-gaps/README.md](emu-gaps/README.md)) |
| node-sie-ffs, libffshit, ffnightman | MIT | readers and writers of the Siemens file system; FW89 has its own, sieffs (D67) |
| node-sie-serial | MIT | the BFC, AT, BSL, DWD and OBEX protocols |
| sieflasher, web-tools | MIT | flashing and patching over the cable |
| sieobex | MIT | an OBEX file client ([obex.md](obex.md)) |
| es89, sie-pit-extract | – | tools and notes for the stock's fonts, themes and pictures |
| elfloader3-linux | – | part of swilib on Linux; the reference for that ABI |

## Stock formats

FW89 reads the stock file system, the EEPROM blocks and the message store. For the rest:

| Format | Description |
|---|---|
| File system | `/workspace/reference/siemens-ffs.html`; [storage.md](storage.md) |
| EEPROM blocks | `/workspace/reference/papuas111/05-eeprom.md`; sieeeprom's `doc/format.md` |
| Fonts | `/workspace/es89/doc/patches/30_fonts_s68.md`, `es89/tools/fonts.py` |
| Pictures (PIT) | `/workspace/sie-pit-extract/README.md`, `es89/tools/pit.py` |
| Themes (.sdt, a ZIP of settings and PNGs) | `/workspace/es89/doc/files/themes.md` |
| Text | UCS-2 strings with a length (WSHDR); file names are UTF-16LE on SGOLD2 |

## swilib and ElfPack

swilib is the community's table of stock-firmware entry points: up to 1024 slots per model, 894
filled for the E71. Programs call it with `swi` instructions whose immediate is the function number.
It is useful for naming functions in Ghidra: `/workspace/es89/reference/swilib/` (per model),
`/workspace/ghidra-load/downloads/swilib-types-ELKA.h` (types) and
`/workspace/pmb887x-emu/new-doc/siemens_community_docs/sdk_*.md`. FW89 doesn't run Siemens ELFs
(D17).

## Other firmware for these chips

- **siemens-linux** (GitHub, Azq2): a uClinux port to the EL71, loaded over the serial port.
- **OsmocomBB:** an open GSM phone stack, GPLv2 or later, whose layer 1 is for TI Calypso.
