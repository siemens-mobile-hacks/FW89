# Boot handover: the state FW89 starts in

## Summary

The bootcore jumps to the firmware slot through the pointer at 0xA0080038 on both phones. FW89's
first instruction runs in SVC mode with IRQ and FIQ masked, at **26 MHz** (every clock domain on
the oscillator), with the MMU and D-cache off, the I-cache on, the boot ROM still mapped at
address 0, and **only the flash (CS0) mapped**. **SDRAM is not set up: FW89 must initialise it
itself** ([ebu-sdram.md](ebu-sdram.md)). Two watchdogs are relevant
([watchdog.md](watchdog.md)):

- The **SCU watchdog is running**: the boot ROM armed it with a 3.0 s timeout, and about
  120 ms of it (emulated) are used up at the jump. FW89 disables it or serves it within about
  2.8 s.
- The **PMIC watchdog** pin (PM_WADOG) is not driven at the jump. The stock firmware takes it
  over within a millisecond and then toggles it every 2.2 s, never sooner than 450 ms after the
  previous toggle.

Both phones are in the same state at the jump. They differ only in how the bootcore gets there:
the S75 goes through the trampoline at 0xA0080000.

## How the state was captured

Every value below comes from the stock EL71v45 and S75v40 fullflashes, run on copies in the
emulator, unless the source says otherwise.

| Name | Command (in the worktree) |
|---|---|
| **trace-el71** | `pmb887x-emu --device siemens-el71 --fullflash tmp/el71.bin --headless --trace 'GPIO,SCU,CGU,EBU,TCM,STM' --trace-time --qemu-monitor unix:tmp/handover-el71.mon,server,nowait -- -gdb tcp:127.0.0.1:23471 -S`, then the gdb command below |
| **trace-s75** | the same with `--device siemens-s75 --fullflash tmp/s75.bin`, port 23475 |
| **gdb-el71** | `gdb-multiarch -q -batch -x tools/emu/gdb/handover.gdb -ex 'target remote 127.0.0.1:23471' -ex 'handover-stop 0xA0090000' -ex handover-dump` |
| **gdb-s75** | `gdb-multiarch -q -batch -x tools/emu/gdb/handover.gdb -ex 'target remote 127.0.0.1:23475' -ex 'handover-stop 0xA0080000 0xA0090000' -ex handover-dump -ex 'handover-stop 0xA0090000' -ex handover-dump` |
| **trace-pmic** | `pmb887x-emu --device siemens-el71 --fullflash tmp/el71.bin --headless --trace PMIC --trace-time`, 10 s |
| **trace-flash** | `pmb887x-emu --device siemens-<board> --fullflash tmp/<board>.bin --headless --trace 'FLASH*' --trace-time`, 0.3 s |

- Emulator: `/workspace/pmb887x-emu` commit ef7555cf19 (qemu 96ef1208ad), binary
  `build-fresh/pmb887x-emu`.
- Stop an instance with `echo quit | socat - UNIX-CONNECT:tmp/handover-<board>.mon`.
- `--gdb` works too (port 1234). The private ports avoid clashes with other instances.
- `handover-stop` accepts several addresses and stops at whichever is reached first.

**Emulator values are not all hardware values.**
- The emulator runs the real boot ROM and bootcore, so every register they **write** is a
  hardware fact.
- A register nobody writes before the jump shows the emulator's reset value, which may differ
  from the chip. The tables mark these "model reset value".
- Emulated time is not cycle-accurate ([../research/emulator.md](../research/emulator.md)).
  Durations are only good as orders of magnitude, except watchdog and timer periods, which follow
  the programmed dividers.

## Facts

### The jump

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The bootcore jumps with `ldr pc` through the word at 0xA0080038. At the jump R0 = 0xA0080038 and R1 = 0x544B4A43 ("CJKT"); LR = 0xA0001020 (el71) or 0xA000008C (s75), inside the bootcore. | el71, s75 | gdb-el71, gdb-s75 | verified |
| 2 | S75: the pointer at 0x38 is 0xA0080000, so the bootcore enters the trampoline at 0xA0080000 first, which then jumps to 0xA0090000. Both bootcore versions use the pointer at 0x38, so the dual header of [../research/flash-and-boot.md](../research/flash-and-boot.md) works on both. | s75 | gdb-s75 (stops at A0080000, then A0090000) | verified |
| 3 | The jump happens about 121 ms (emulated) after reset. The boot ROM spends almost all of it (it sets SCU_BOOT_FLAG at 120.08 ms); the bootcore itself runs for under 1 ms. | el71, s75 | trace-el71, trace-s75 (timestamps) | verified (emulated time) |

### CPU

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 4 | CPSR = 0xA00001D3: SVC mode, IRQ and FIQ masked, ARM state. | el71, s75 | gdb dump | verified |
| 5 | SP = 0x00081EFC (internal SRAM). It is the boot ROM's or bootcore's stack and points into SRAM that FW89 may want to use itself. | el71, s75 | gdb dump | verified |
| 6 | SCTLR = 0x00091078: MMU off, D-cache off, alignment checks off, **I-cache on**, low vectors (V = 0), random cache replacement. TTBR0 = 0, DACR = 0. | el71, s75 | gdb dump | verified |
| 7 | DTCM and ITCM are disabled (region registers c9,c1,0/1 = 0x10: 8 KiB, enable bit clear). No TCM write happens before the jump. | el71, s75 | trace (TCM log) | model reset value |
| 8 | SCU_ROMAMCR = 1: **the boot ROM is still mirrored at 0x00000000**, so exception vectors run boot ROM code. Clearing bit 0 unmaps it. The stock firmware clears it at 0.129 s, after enabling ITCM at 0. The bsp clears it first thing (`lib/init/reset_handler.c:19`). | el71, s75 | gdb dump; trace-el71 (A07FD5F4 writes 0) | verified |
| 9 | Stock TCM layout (for comparison only): ITCM at 0x00000000 (region register 0x00000011), DTCM at 0x00002000 (0x00002011), both 8 KiB. The bsp uses ITCM at 0x01000000 instead (`lib/init/start.S:55-57`). Any layout works as long as it doesn't overlap. | el71, s75 | trace (TCM log at 0.1286 s) | verified |

### Watchdogs, interrupts, timers

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 10 | SCU watchdog **running**. The boot ROM writes WDTCON0 = 0xFFFC00F0, then 0xED6800F3 (reload 0xED68, ENDINIT, LCK) at 89 µs after reset. WDTCON1 = 0, so the counter clock is 26 MHz / 16384 = 1586.9 Hz and the timeout 0x10000 − 0xED68 = 4760 ticks = **3.0 s**. At the jump WDT_SR.TIM = 0xEE27: 191 ticks (120 ms) used, about 2.88 s left. | el71, s75 | trace (`[SCU]: watchdog scheduled counter=ED68 frequency=1586 duration=3001261035 ns`), gdb dump | verified |
| 11 | PM_WADOG (GPIO DSPOUT1, 0xF4300118) = 0x0000C100: software-controlled input with pull-down, output tristated. **Neither the boot ROM nor the bootcore writes it.** | el71, s75 | gdb dump; trace (no write to F4300118 before 0.1212 s) | model reset value; "not written" verified |
| 12 | VIC: no interrupt source enabled (all VIC_CON(n) = 0), nothing pending. | el71, s75 | gdb dump | verified |
| 13 | STM is running: STM_CLC = 0x00010100 (26 MHz), STM_TIM0 counts from reset (0x2FF9EE = 120.9 ms at the jump). | el71, s75 | gdb dump; trace (`[STM]: clk=26000000 ... [ON]` at time 0) | model reset value |
| 14 | USART0 is left configured by the boot ROM: CLC = 0x108, CON = 0x8811 (async 8N1, receiver on, fraction divider on, baud generator running), BG = 0x0C, FDV = 0x1D8. With FPI1 = 26 MHz that is 26e6/16 × 472/512 / 13 = **115 240 baud (115200)**. The pins AC_RX (GPIO 11) and AC_TX (GPIO 12) are set to ALT0 by the boot ROM. A polled banner can use this as is, until FPI1 changes (see [clocks.md](clocks.md)). | el71, s75 | gdb dump; trace (boot ROM writes PIN11/PIN12 at 91 µs); formula `lib/usart.c:32-40` | verified |

### Clocks and memory

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | CGU_CON1 = CON2 = CON3 = 0: CPU, AHB, EBU, fSYS, FPI1, FPI2, DSP and AHB_PER all run from the **26 MHz** oscillator. CLK48M (OSC source) and MMCI also see 26 MHz. | el71, s75 | gdb dump (frequencies computed as `lib/cpu.c`) | verified |
| 16 | CGU_OSC = 0x01070001: the PLL is powered and locked (NDIV 7, MDIV 1, 104 MHz) but bypassed. CGU_CON0 = 0x22000012. The boot ROM and bootcore never write the CGU. | el71, s75 | gdb dump; trace (no CGU write before the jump) | model reset value |
| 17 | SCU_EBUCLC = 0x100 (VCOBYP). The bootcore writes it, and the stock reset stub writes the same value again as its first instruction. SCU_EBUCLC1 = EBUCLC2 = 0xF0. | el71, s75 | trace (bootcore PC A00010A0 el71, A00000D4 s75; stub A0090008) | verified |
| 18 | EBU: CLC = 0 (enabled), CON = 0, BFCON = 0. CS0: ADDRSEL0 = 0xA0000011 (0xA0000000, 64 MiB window), BUSCON0 = 0x80502600 (asynchronous demultiplexed, 16 bit, CMULT 4, write-protected). The boot ROM writes ADDRSEL0 and BUSCON0 = 0x80500600; the bootcore then sets CMULT to 4. | el71, s75 | trace (boot ROM PC 00400B4C/00400B58; bootcore A0001090 el71) | verified |
| 19 | BUSAP0 reads 0 at the jump. Nobody writes it before the jump. | el71, s75 | gdb dump; trace | model reset value (hardware unknown) |
| 20 | **CS1 to CS6 and the emulator chip select are disabled. SDRAM is not mapped; SDRMCON, SDRMOD and SDRMREF are 0.** | el71, s75 | gdb dump | verified |
| 21 | S75: the second flash chip (CS2, 0xA2000000) is not mapped at the jump. FW89 must set up CS2 before it reads anything above 0xA2000000 ([ebu-sdram.md](ebu-sdram.md)). | s75 | gdb-s75; trace-s75 (stock maps CS2 at 0.1212 s) | verified |

### What the boot ROM and bootcore write before the jump (complete list)

| Time | Who (PC) | Register = value |
|---|---|---|
| 89 µs | boot ROM (004000A4, 004000B4) | SCU_WDTCON0 = 0xFFFC00F0, then 0xED6800F3 |
| 91 µs | boot ROM (004011E8–00401200) | GPIO_CLC = 0x100; GPIO PIN11 (AC_RX) = 0x1; PIN12 (AC_TX) = 0x10 |
| 120.08 ms | boot ROM (004001A4) | SCU_BOOT_FLAG = 1 |
| 120.08 ms | boot ROM (00400B4C, 00400B58) | EBU_ADDRSEL0 = 0xA0000011; EBU_BUSCON0 = 0x80500600 |
| 120.09 ms | bootcore | SCU_EBUCLC = 0x100; EBU_BUSCON0 = 0x80502600 |

USART0 isn't in the traced channels; its values come from the gdb dump (fact 14).

### Hardware ID

The bsp's `examples/hwid_read` prints 400 plus the four `HW_DET_MOB_TYPE` bits, and the bsp board
TOMLs give a "HWID" in a comment. For the EL71 the comment (407) and the formula (408) disagreed.
The stock firmware settles it.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 22 | The stock firmware reads six GPIOs in this order and packs them into bit 0–5 of a raw code: HW_DET_MOB_TYPE1 (pin 68, PIPESTAT0), MOB_TYPE2 (67, PIPESTAT1), MOB_TYPE3 (66, PIPESTAT2), MOB_TYPE4 (69, TRACEPKT0), HW_DET_BLUETOOTH (70, TRACEPKT1), HW_DET_BAND_SEL (72, TRACEPKT3). The pin table has 12-byte entries; the pin number is the second halfword. | el71, s75 | Ghidra /es89/EL71: loop A0561244–A0561290, table A084078C, result stored at A05612A0 (halfword A8F593FC); S75v40 fullflash: loop A0243F70–A0243FBC, table A041D9B8 (disassembled from the file) | from stock code |
| 23 | Each pin is read as a software-controlled input without pull (GPIO register = 0x00000100), DATA = bit 9. After the read the stock sets the register to 0x00008100 (ENAQ set). | el71 | trace (`--trace-io GPIO`): writes at PCs A04D1884 (0x0100) and A04D1B44 (0x8100), reads at A04D1BB0; Ghidra A04D1BA0–A04D1BBC | verified (emulated) |
| 24 | The stock's hardware code is `(raw & 0xF) + 0x20` (software platform 2). Bit 4 (BLUETOOTH) and bit 5 (BAND_SEL) are stored separately. | el71, s75 | Ghidra /es89/EL71 A05612EC (`raw & 0xF`, `+ 0x20` when the platform byte is 2); S75 A0244028–A0244048 | from stock code |
| 25 | **EL71v45 accepts only hardware code 0x28** (four bits = 1000); anything else stops the phone with "Invalid HW". **S75v40 accepts only 0x20** (bits = 0000). | el71, s75 | Ghidra /es89/EL71 A05613E8 (`cmp` with 0x28, string at A0561470); S75 A024414C–A0244158 (`cmp r0, #32`, string at A0244198) | from stock code |
| 43 | **The straps don't identify a model on their own.** The bsp's board files (pmb887x-dev af01927, `lib/data/board/siemens-*.toml` `[gpio.inputs]`) give C65, C75 and CX65 the same straps ("HWID 341", all on the SGOLD `siemens-sgl-r65` base); EL71 408, CL61 407, E71 413 (with HW_DET_FM_RADIO), S68 404, S75 400, C81 412, M81 405, SL75 411, M72 415, S65 323, SL65 324, M65 321, S66 333, CX70 322; CX75 5000, ME75 5004, C72 5005 (other numbering). The bsp's EL71 comment says "HWID 407", but its straps (only TYPE4 high) give 408, as FW89 reads and as EL71v45 requires (fact 25): a typo in the comment. | all | bsp board files | from bsp data |
| 44 | **The chip is told apart first, by SCU_CHIPID:** the bsp's flasher89 loader (`loaders/flasher89/src/chip.h`, MIT) tests `(SCU_CHIPID & CHIPD) == CHIPD_PMB8875` and branches its clock and DMA set-up on it, so one loader image runs on SGOLD (PMB8875) and SGOLD2 (PMB8876). It needs the software platform chosen beforehand (Siemens: the PMIC watchdog on PM_WADOG, the DSPOUT1 pad in all four Siemens bases; Apoxi: the CPU watchdog): "a flasher for the wrong platform powers the phone off" (`host/src/flasher89.ts`). | all | bsp af01927 | from bsp code |
| 45 | **flasher89 finds the flash without a board table:** it maps chip selects 0, 2 and 3 in turn, probes each by CFI (vendor ID, device ID, command set, erase regions, write buffer, EFA and OTP sizes) and merges two windows of one die (`flash-ebu.c`). It does not identify the phone model. | all | bsp af01927 | from bsp code |
| 26 | Before reading the pins, both firmwares accept a value from SRAM (0x80020, or 0x81020 on PMB8876 revisions above 0x10 on the EL71) guarded by the complement and the words 0x1234/0x5678. This is an override from an earlier boot stage, not a hardware input. FW89 ignores it. | el71, s75 | Ghidra /es89/EL71 A0561164–A05611EC; S75 A0243EB4–A0243F18 | from stock code |
| 27 | The emulator's levels come from the bsp board TOML: EL71 MOB_TYPE4 = 1, the rest 0 (raw 8); S75 all 0. The stock EL71 and S75 boot to idle with them. | el71, s75 | trace above (`DATA(HIGH)` only on pin 69 for the EL71); [../research/emulator-audit.md](../research/emulator-audit.md) | verified (emulated) |

**Rule (FW89):** hardware ID = 400 + `MOB_TYPE4..1` read as a 4-bit number (MOB_TYPE1 is bit 0),
which is the bsp's formula. The EL71 is **408**, the S75 **400**: these are the only values the
stock firmware of each phone accepts (fact 25), so every phone that runs EL71v45 or S75v40 reads
them. The "HWID 407" comment in the bsp's EL71 TOML does not match the bits it sets and is not
used. The formula is FW89's numbering, not Siemens': the bsp's comments for other families (CX75
5000, S65 323) show that the stock firmware's own numbers don't follow it.

### The memory-card boot: a live stock hands over (EL71)

The card-boot patch (FW89-hw `vkp/NOTES.md`) starts a RAM-boot payload at 0xB0000100 from a
running stock. Captured on 2026-12-11: EL71v45 with the FW89-hw EL71 card-boot `.vkp` and the
owner's SDHC patch (Evgr's patch 10541, hosted on patches.kibab.com) applied to a copy; card
with a copy of the debug payload whose word at 0x100 is `b .` (header hash recomputed); `emu.py
mon NAME xp` over every module at the stop, against the same payload loaded by
`third_party/bsp/boot.sh` (cable RAM boot). Traces with `--trace-io DMAC,CGU` and `--trace-io
GPTU0`.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 28 | **A DMA channel can be left enabled behind a gated DMA clock.** The stock's last card read before the hand-over sets channel 1 up for the MCI's receive request (source peripheral 6, PER2MEM with the peripheral as flow controller, CONTROL 0x9B482080: 128 words, destination 0xA825B620 incremented) and enables it (CONFIG 0xF00D, 6.8707 s, PC A04D1484). Then it writes DMAC_CONFIG = 0 (6.8711 s, PC A0806CA8) and sets CGU_CON3.DMA_CLK_DISABLE (CON3 0x10000303, 6.8727 s, PC A054E994). The patch's stage2 stops the channels only if the DMA clock runs, so it skips them. A channel still enabled there resumes as soon as the clock is on and a driver enables the controller (FW89's display and card drivers do), writing into the stock's old buffer, which is FW89's own image then (0xA825B620 is inside its code). In the emulator that read had finished; on a phone whose card is slower, or with the SDHC patch's reads, it need not have. Since 2026-12-11 `hal_boot_early()` stops all eight channels and clears their status once `hal_boot_clocks()` has ungated the clock. | el71 | trace DMAC/CGU above; `hal/src/boot/boot.c` (`dma_stop`) | verified (emulator); hardware timing not known |
| 29 | The emulator's DMAC reads 0 while CGU_CON3.DMA_CLK_DISABLE is set, so a register dump at the hand-over shows no channel state; the trace's writes do. | el71, s75 | pmb887x-emu `qemu/hw/arm/pmb887x/dmac.c:924` | verified (emulator) |
| 30 | The stock leaves its peripherals running at the hand-over, unlike the boot ROM: GPTU0 configured but disabled ([timers.md](timers.md) fact 12), GPTU1 running its 1 ms timer, the SCCU set up (0x10, 0x1C, 0x24 bit 23, 0x30, 0x34), the MCI, DIF, SIM, TPU, I2C, keypad, ADC, AFC, CAPCOM0/1 and USART1 configured, the EBU with CS2-CS6 windows. The patch clears every VIC_CON (all 170 read 0 at 0xB0000100), puts the clocks on the oscillator (CGU_CON1 0, CON2 0xE000, CON3 0x10000000, OSC 0x30001), stops the DSP, resets the flash's read configuration, and leaves the STM at the stock's STM_CLC 0x001A1A14 (cable: 0x00010100). FW89 rewrites the CGU, STM_CLC, USART0, the VIC, GPTU0's tick registers, PM_WADOG and the flash windows itself. | el71 | register dump, card boot against boot.sh | verified (emulator) |
| 31 | The stock locks no TLB entry and no cache way. Its only TLB lockdown write (c10,c0,0, wrapper A07FD27C, one caller in its MMU set-up A05467A4) writes victims 0 to 7 with P = 0, which resets the victim pointer; the cache lockdown wrappers (A07FD1FC, A07FD21C) have no callers. So the TLB invalidate in FW89's MMU set-up (which skips locked entries on the ARM926) leaves nothing of the stock's. | el71 | Ghidra /es89/EL71 A05468B0–A05468D8; CP15 scan of the fullflash | from stock code |
| 32 | The patch's jump: SVC mode with IRQ and FIQ masked (CPSR 0x600001D3), SCTLR 0x9527A (MMU and D-cache off, I-cache on, alignment checks on, R on, round-robin replacement). Since 2026-12-11 head.S clears A with M, C, I and V first thing, as after the boot ROM (fact 6); the MMU set-up clears A and R again. | el71 | FW89-hw vkp/NOTES.md (probe); `info registers` at 0xB0000100 | verified (emulator) |

### The image FW89 is handed: checked twice

The owner's EL71 card boot of FW89 f0f2ed1 (2026-12-11; EL71v45, the card-boot `.vkp`, Evgr's
patch 10541) took a data abort after `tick:`: PC A82E7654 in `atomic_load_4`, FAR 0, called from
`lib_get_tempbuffer`, which had loaded `&g_tempbuffer` from its literal pool at 0xA82EFE50 as 0 (R5
and r2 both 0). A word of FW89's own `.text` read 0 on the phone; the same image ran from the
cable. Three causes fit: the stock's card read (through the SDHC patch) returned wrong data, the
patch's stage2 page move misplaced a page with the phone's heap layout, or a stock DMA wrote into
the moved image (fact 28). Since 2026-12-11 every RAM-boot image carries page CRCs and FW89
checks them twice ([../ramboot.md](../ramboot.md), "Image check"), which tells the three apart:

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 33 | Check a runs at FW89's entry, at the loader's 26 MHz, before FW89 writes SDRAM or changes a clock; check b after `hal_boot_clocks()` and the DMA stop of fact 28. A bad card read shows as pages of zeros, of 0xFF or of other data in check a; a page-move bug as `a copy of page +X` in check a; a DMA channel resumed behind the gate (fact 28) as check a passing and check b failing, with the 256-byte blocks of the transfer (512 bytes at 0xA825B620 in the emulator test: blocks +600-8ff of page +0025b000). | el71, s75, s68 | `test/emu/imgcheck_test.py` (cable: zeros, copy, dma; card: good, zeros) | verified (emulator); the phone's report pending |
| 34 | Cost of the check, emulated time: EL71 debug image (1472 pages, 6.03 MB) 961 ms at 26 MHz, 120 ms at 208 MHz; S75 (1320 pages) 875 ms and 109 ms. PM_WADOG is served between pages. | el71, s75 | `imgcheck: a ok …` lines, `ramboot_test.py`, `sdboot_test.py` | measured (emulator; not cycle-accurate) |
| 35 | The card-boot patch's stage2 stops the DMA channels only while the DMA clock runs (CGU_CON3 bit 28 clear), by clearing each channel's enable bit; it leaves DMAC_CONFIG and the status as they are. Behind a gated clock nothing is stopped and nothing moves either (the controller has no clock); the channel can run again only once its clock is on and DMAC_CONFIG enables the controller (the stock writes DMAC_CONFIG = 0 before it gates, fact 28). FW89's `dma_stop()` comes right after its own clock set-up, before any driver enables the controller. | el71, s75 | FW89-hw `vkp/src/fw89boot.S` stage2; fact 28 | from the code |

### The damaged card loads: Evgr's patch 10541 on an SDHC card

The owner's run of 2026-12-11 (FW89 d5cb7fe, `sdcard/el71/fw89-previous.img`, 0x69E294 bytes)
stopped with `imgcheck: a FAIL: the page CRC table at +0068f650 is damaged (crc 804b283c want
9ac39c98)`. The emulator gives the same line, CRC for CRC, with the same flash (EL71v45, the kit's
card-boot `.vkp`, 10541) and the same file on a **4 GiB card image**, which the emulator presents
as SDHC (QEMU `hw/sd/sd.c`: high capacity above 2 GiB; `test/fixtures/card/gen.py image --mib
4096`). On a 1 GiB (SDSC) image the same flash and file pass both checks. The earlier tests used
SDSC cards (the 128 MiB fixture, the directory card), where 10541's code takes the stock path.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 36 | **With 10541 on an SDHC card, the last 512-byte block of every read of more than 127 blocks comes from the wrong place.** The stock's block read (A04DE7A0) splits a request into transfers of at most [host + 0xC] / block size blocks (127 here: a 128-block read became 127 + 1) and after each transfer advances the card address by the transfer's **bytes** (A04DE7FC `mul r0, r6, r0`, stored at [sp, #0x2C]; A04DEA9C `add r10, r10, r0`). The stock computes the first address as block × block size (A04DE7E0, `mul r10, r6, r8`); 10541 replaces that instruction with a call (A13D2E30) that sets r10 = the block number when the card's bit 30 ([r5, #4], high capacity) is set. The second transfer then starts at block + 65024 instead of block + 127, about 31.75 MiB further into the card. The card-boot patch reads the file in 64 KiB (128-block) reads, so the last 512 bytes of every 64 KiB of the image came from there: in the emulator 105 sectors, +xFE00-xFFFF of each full 64 KiB, all zeros (an empty area of the card image); the short last read (0xE294 bytes) was right. The table CRC failure and the f0f2ed1 crash (a literal at 0xA82EFE50 read as 0: offset 0x2EFE50 is in such a sector) are this. | el71 | Ghidra /es89/EL71 A04DE7A0-A04DEB54 (the dump already holds 10541's code at A13D2E30); 10541's lines `04DE7E0: 96080AE0 92D13BEB` and A13D2E30-A13D2E48; emulator: `pmemsave` of 0xA8000000 against the file, 105 bad sectors, every one at +FE00 of its 64 KiB | verified (emulator); the phone's CRC values identical |
| 37 | **The stock's block write has the same flaw** (A04DE2D0: A04DE32C `mul r0, r7, r0`, A04DE6C0 `add r10, r10, r0`; 10541's hook at A04DE310 calls A13D2E48, the same test). With 10541 on an SDHC card, a stock write of more than 127 blocks puts its tail at block + bytes, over whatever is there. The stock's file system does write that much in one request (fact 42). | el71 | Ghidra /es89/EL71 A04DE2D0-A04DE778; 10541 line `04DE310: 97060AE0 CCD23BEB` | from stock code; verified (emulator, fact 42) |
| 38 | The stock's card reads go by DMA (channel 1, MCI request) into a stock buffer at 0xA825B000-0xA825EFFF in 512-byte blocks, and the CPU copies from there: no DMA destination in the card boot's load lay in the patch's heap chunks. The MCI transfer (A04E2280) takes the buffer's physical address from the page tables (A054643C), stops with a pickoff if the buffer isn't physically contiguous or 32-byte aligned, cleans the buffer's D-cache lines (c7,c10,1 per line, A07FD538) and drains before the transfer and invalidates them (c7,c6,1, A07FD4F4) after. | el71 | emulator trace `--trace-io DMAC` (DMAC_CH_DST_ADDR1 values); Ghidra A04E2280, A054643C, A07FD4BC-A07FD5A4, A07FD0C4, A07FD0EC, A07FD154 | verified (emulator), from stock code |
| 39 | The heap's large blocks (over 32 KiB: malloc A0092F50 → MemSysAlloc A0092AC8 → A04D3A78 → A054B0E0 → A04D41C4) come from a page-frame allocator (A054C070) that maps free SDRAM frames into the heap window (A054CEA8: L2 small-page descriptor, TLB entry invalidated, c8,c7,1). A freed frame can stay mapped at its old address (flag bit 1 of its descriptor); before it is handed out again, A054CDD8 clears the old mapping, invalidates its TLB entry and invalidates (c7,c6,1) its D-cache lines (A07FB8A4), so a reused frame takes no dirty line of its earlier user. Nothing here explains damage to the patch's chunks, which stay allocated until the stock stops. | el71 | Ghidra /es89/EL71 A0092AC8, A04D3A78, A054B0E0, A04D41C4, A054C070, A054CDD8, A054CEA8, A07FB8A4, A07FD184 | from stock code |
| 40 | The patch of 2026-12-12 (FW89 `tmp/vkp`, see the kit's notes) reads the file in reads of at most 32 KiB (64 blocks), below the split, and leaves its page list for FW89 at SDRAM + 0xFFA000 (`imgcheck.h`, `IMGCHECK_SRC_OFF`). With it, the same flash with 10541, the same SDHC card and the owner's d5cb7fe file pass both checks and FW89 boots; a payload with one zeroed page shows `from a850d000`, the SDRAM page that file page was read into. | el71 | emulator runs `a6a-sdhc2`, `a6a-good`, `a6a-dmg` (FW89 tmp/vkp) | verified (emulator) |
| 41 | **On the owner's EL71** (EL71v45, Evgr's 10541, SDHC card) the card boot with the patch of fact 40 (applied as the upgrade over the earlier card-boot patch) starts FW89: the owner reported "EL71 card boot worked with the new patch" (2026-12-11). | el71 | owner's hardware run | verified (hardware) |
| 42 | **10541 converts only the first address; the per-transfer advance stays in bytes. A fix for the owner's own phone moves it by blocks on SDHC.** 10541's hooks replace just the first-address instructions (A04DE7E0 → A13D2E30, read; A04DE310 → A13D2E48, write); the advance after each transfer (A04DEA9C read, A04DE6C0 write: `add r10, r10, r0`, r0 = the transfer's bytes from [sp, #0x2C]) is the stock's. The fix (FW89-hw `sdcard/el71/private-10541-fix/`, Evgr's patch with a correction, private, never in FW89) calls a step at A13D2E3C from both advance sites that adds the transfer's blocks (r11) when 10541's own test is true (bit 30 of [r5, #4]) and the bytes otherwise, and rewrites 10541's two hooks in their 48 bytes at A13D2E30-A13D2E5F with the same entry points and the same results. The new code writes r0, r2 and the flags besides r10; none holds a live value at either call (r0 is reloaded, r2 is loaded before every use). SDSC addresses are the stock's bit for bit. The stock's file system issues requests of 256 blocks (127 + 127 + 2 transfers) for a 1 MiB `fread` or `fwrite` from a 4 KiB-aligned heap buffer; from a buffer at 0xAD400014 the same calls came out right without the fix (smaller requests; not traced). | el71 | emulator, EL71v45 + 10541 with and without the fix + a test-only patch on the startup CSM's onCreate (as the card-boot patch) that reads a 1 MiB file and writes 1 MiB of a generated pattern, one call each: 4 GiB SDHC image, without the fix 1032 of 2048 sectors wrong in the read and in the write (blocks 127-255 of every 256; the written ones found at first block + 512 × offset), with it 0 and 0; 1 GiB SDSC image 0 and 0 with and without. `sdboot_test.py --card sdhc` with the card-boot patch built for 64 KiB reads: without the fix check a fails (111 pages), with it both checks pass; the kit's 32 KiB patch with the fix passes on the SDHC image and on the directory card | verified (emulator); not on the phone |

## Sequence

What FW89's first code has to do, in this order:

1. Leave IRQ and FIQ masked. Turn the I-cache off, or invalidate it before code is copied, as the
   stock does and as the bsp's `start.S` does.
2. Deal with the SCU watchdog within about 2.8 s of the jump: disable it or serve it
   ([watchdog.md](watchdog.md)).
3. Take over PM_WADOG and start serving it ([watchdog.md](watchdog.md)).
4. Copy the SRAM code, then set up clocks, flash timings and SDRAM from SRAM
   ([clocks.md](clocks.md), [ebu-sdram.md](ebu-sdram.md)).
5. Set up the TCMs, then clear SCU_ROMAMCR, before installing vectors at 0 or enabling any
   interrupt.

A RAM-boot image also checks its page CRCs before step 4 and again right after it (facts
33-35, [../ramboot.md](../ramboot.md) "Image check").

## Reproducing the dump

Run trace-el71 or trace-s75 in one shell (or without `--trace` for speed), then gdb-el71 or gdb-s75.
`handover-dump` prints the CPU, SCU, CGU (with frequencies), EBU, VIC, PM_WADOG, STM and USART0
state. `tools/emu/gdb/handover.gdb` reads only registers without read side effects.

The output of these commands, captured on 2026-12-06, is in
[boot-handover.assets/dump-jump-el71.txt](boot-handover.assets/dump-jump-el71.txt) and
[boot-handover.assets/dump-jump-s75.txt](boot-handover.assets/dump-jump-s75.txt). The S75 file
has both stops: the trampoline and the slot.

The script also works at any later stop. For example, `handover-stop 0xA04D1C44` (el71) or
`0xA01CBFAC` (s75) stops at the stock firmware's first PM_WADOG write, after its clock and SDRAM
init. That state is used in [clocks.md](clocks.md) and [ebu-sdram.md](ebu-sdram.md).

## Open questions

- Hardware reset values of the registers nobody writes before the jump: BUSAP0, the CGU,
  PM_WADOG, the TCM and STM registers. A bare-metal dump on a real phone (owner present) would
  settle them. FW89 should write every register it depends on instead of trusting them.
- On real phones the time between reset and the jump depends on the boot ROM's wait for a
  service connection; the emulated 121 ms is not a hardware figure.
