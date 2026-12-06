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
