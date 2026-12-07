# UART boot (boot ROM, bsp preloader)

## Summary

The PMB8876's mask ROM can load a program over USART0 before the flash is used. The bsp's
`boot.sh` uses it to send its preloader, and the preloader loads a payload into SDRAM and jumps to
it. FW89's RAM-boot images ([../ramboot.md](../ramboot.md)) start that way. They take over a
running system: SDRAM is mapped at 0xB0000000 with the preloader's timings, the clocks are still
at 26 MHz, the SCU watchdog is off, and the PMIC watchdog pin has been toggled by the preloader.
The EL71 and S75 use the ROM path without a signature. A secure-boot chip (fused, rev 17 ROM)
would need a signed loader; the bsp's `boot.sh` doesn't send one, and such a chip refuses the
load harmlessly.

## Facts

ROM sources: the emulator's ROM images (`/workspace/pmb887x-emu` ef7555cf19,
`qemu/hw/arm/pmb887x/gen/brom.c`, `brom_data.h`), disassembled at 0x00400000 into FW89's `tmp/`
(not committed). bsp sources: `third_party/bsp` e0a5937.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The emulator picks the ROM by CPU revision: PMB8876 rev 0 → the r0 image, rev ≥ 17 → r17, otherwise r16. The bsp's EL71 and S75 boards have `cpu.rev = 0x10`, so both run the r16 ROM. | el71, s75 | emulator `brom.c` `pmb887x_get_brom_image()` lines 10-24; bsp `lib/data/board/include/siemens-sg2-elka.toml:5`, `siemens-sg2-x75.toml:5` | from emulator code |
| 2 | **Non-secure UART load (r16 and r17):** the ROM sends 0xC0, waits for 0x30, a 16-bit length, the code and an XOR byte; checks it (routine at 0x4010EC) and answers 0xC1 (accepted, then runs it) or 0x1C (refused). | el71, s75 | r17 ROM 0x4005A8-0x400624; @sie-js/serial `dist/src/boot/BSL.js` (the host side); FW89 spike: `boot.sh` with the S75 fullflash, "CPU detected: PMB8876", "Preloader ready" | verified (emulated, r16); from ROM code (r17) |
| 3 | **Secure boot (r17 only):** early start-up (function at 0x40012C) calls 0x4040A8, which tests SCU_UID1 (0xF4400070) bit 24, the SECBOOT fuse; when it is set, the function at 0x401180 can set SCU+0x78 bit 4 (via 0x40137C). The secure UART path at 0x401680 is taken only with that bit: it sends 0xC0, then 0xC4 (the low byte of the word at 0x400EB0, 0xC0410000, shifted: CPU type 0xC0 \| 0x04) and a UID byte, and accepts only a signed loader. | — | r17 ROM 0x40012C, 0x4040A8-0x4040B0, 0x401180, 0x40137C, 0x400EB0, 0x401680 | from ROM code |
| 4 | The bsp's host treats a second byte equal to CPU type \| 0x04 after 0xC0 as secure boot. `boot.sh` (host/src/boot.ts) still sends the unsigned preloader, which a secure ROM answers with 0x1C ("EBL code is denied"): nothing is loaded or run. Only `chaos-boot.py` handles 0xC4: it reads the UID byte and sends `boot/pv_boot_r17secboot.bin`, a "liHU" header whose RSA signature `boot/fakesign.py` forges (exponent 3, cube root mod 2^160). FW89 doesn't use that path. | — | @sie-js/serial `dist/src/boot/BSL.js`; bsp `chaos-boot.py`, `boot/fakesign.py`, `boot/pv_boot_r17secboot.S` | from bsp code |
| 5 | Both owner fullflashes have unsigned old-format bootcores: no "liHU" at 0x04, "CJKT" at 0x3C; the word at 0x38 is 0xA0001008 (EL71) and 0xA0000074 (S75, an `ldr pc` trampoline). The stock EL71 checks for PMB8876 revisions above 0x10 ([boot-handover.md](boot-handover.md) fact 26), so r17 chips exist in this family. Whether the owner's phones are r16 or r17 isn't known; boot.sh's first lines tell (fact 6). | el71, s75 | fullflashes EL71v45, S75v40lg1 at 0x00-0x40 | verified (files); chip revision open |
| 6 | **What the host prints:** "Connected via BSL" and "CPU detected: PMB8876" (non-secure). On a secure chip @sie-js/serial notes "Secure boot detected" (debug output only) and the load fails with "EBL code is denied by bootloader." (ROM answer 0x1C or 0x1B). | — | bsp `host/src/boot.ts:88-89`; @sie-js/serial `dist/src/boot/BSL.js:83-87, 118-119`; FW89 runs in the emulator | verified (emulated, non-secure); from host code (secure) |
| 7 | **The preloader** (`boot/preloader-siemens-pmb8876.bin`, 4248 bytes) runs from TCM; its receive buffer is DTCM at 0x01002000. It disables the SCU watchdog, takes PM_WADOG as a software output (keeping its level if it already is one, else driving it high) and toggles it every 550 ms, between requests and after every 16 KiB of a CRC check. | — | bsp `loaders/preloader/src/main.c` `main()`, `is_memory_valid()`; `lib/wdt.c` `wdt_init_custom()`, `wdt_serve()` | from bsp code |
| 8 | **SDRAM after the preloader:** CS1 (ADDRSEL1) at **0xB0000000**, size probed (16 MiB → ADDRSEL1 = 0xB0000031), BUSCON1 for SDRAM, the bsp's safe maximum SDRMCON timings with the probed address width, SDRMOD = CASLAT 3 \| burst 8 (0x33), SDRMREF0 refresh period 64 cycles. EBU_CON isn't written. The clocks stay at the ROM's 26 MHz. | — | bsp `loaders/preloader/src/sdram.c` (SDRAM_BASE line 5, `sdram_init()`) | from bsp code; verified (emulated) |
| 9 | **Protocol:** requests are 0x89, a 24-byte header with its CRC-32, and a payload of at most 0x1000 bytes (features: LZ4, SET_SPEED). WRITE decodes (raw or LZ4) and then CRC-checks the written memory; GO CRC-checks the whole image, answers, syncs the caches, disables DTCM and jumps to the argument with nothing else changed. The host compresses every 4 KiB chunk with LZ4 when that is smaller. | — | bsp `loaders/preloader/PROTOCOL.md`, `src/main.c` `cmd_write()`, `cmd_go()`; @sie-js/serial `Preloader89.writeMemoryChunk()` | from bsp code; verified (emulated) |
| 10 | The preloader's CRC-32 is bitwise: 6 ARM instructions per bit (preloader binary 0x1B4-0x1EC), about 70 cycles per byte at 26 MHz: about 11 ms per 4 KiB WRITE and 2.8 s per MiB of image at GO. The host's GO timeout is 1 s + size / 100 ms. | — | `objdump -b binary -marm boot/preloader-siemens-pmb8876.bin`, 0x1B4-0x1F0; `src/crc.c` | from bsp code (cycle count: inference) |
| 11 | **Baud rates:** the ROM stage runs at 115200. SET_SPEED programs USART0 with the bsp's formula, baud = FPI1 / 16 × FDV / 512 / (BG + 1), at FPI1 = 26 MHz: 115200 → 115,164 (−0.03 %), 460800 → 461,263 (+0.10 %), 921600 → 920,410 (−0.13 %); the default 1,625,000 is exact (BG 0, FDV 0). | — | bsp `lib/usart.c` `usart_set_speed()` | from bsp code (arithmetic) |
| 12 | **Console path:** USART0 (AC_TX, AC_RX) reaches the connector through Z1501 (EMIF05-MUX02) enabled by SERIAL_EN (T_OUT10, GPIO 53); no pull resistor or level is drawn on SERIAL_EN. The ROM's serial boot works on real phones, so the switch passes after reset. FW89 never drives GPIO 53 and leaves it as the ROM and preloader left it. | el71, s75 | S75 schematic p13 (sheet 15, Z1501), [board-s75.md](board-s75.md) fact 39; [board-el71.md](board-el71.md) fact 58; `grep` of hal/, platform/, os/ | schematic; level open |
| 13 | **FW89's take-over** (hal/src/boot/head.S, boot.c, wdt.c, ebu.c): ADDRSEL1 = 0xA8000031 from a 3-instruction stub in SRAM at 0x00080000 (SDRAM contents kept, now at 0xA8000000); PM_WADOG level kept and the next toggle a full period (1 s) later, at most 550 ms + 1 s after the preloader's last; the clock switch to 104 MHz with SDRAM in self-refresh (SDRMREF0 SELFREN pulse before, SELFREX pulse after, as the bsp's flasher89 does) and EBU_CON kept; the preloader's SDRAM controller settings kept; CS0 (and the S75's CS2) set to the stock's asynchronous flash timing **with BUSCON WRITE protection**, no read-configuration command; USART0 kept at the measured rate. | el71, s75 | test/emu/ramboot_test.py (both phones) | verified (emulated) |

## Open questions

- The owner's phones' PMB8876 revision (r16 or secure r17): `boot.sh`'s first lines answer it,
  and the bsp's `examples/chip_id` prints SCU_CHIPID (the emulator, rev 0x10: 0x1B10; that the
  low byte is the revision is an inference from that one value).
- SERIAL_EN's level and pull: not drawn; irrelevant as long as FW89 doesn't drive the pin.
- The preloader's real CRC speed (fact 10 is a count of instructions, not a measurement).
