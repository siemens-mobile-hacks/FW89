# S66 stock clocks and supply

The clocks and supply of the S66 (and S65) as the stock runs them, and how FW89 switches the CPU
between 26 and 208 MHz.

**The stock runs the ARM at 104 MHz** and divides the CPU clock to 26 or 52 MHz while waiting for
interrupts; the PLL, AHB and peripheral clocks don't follow those divisions. FW89's default is 104
MHz. 208 MHz is an option outside the chip's rating ("208 MHz" below).

[Siemens S65 Service Repair Documentation, Level 2.5e, release 1.0, §5.2.1, p.
19](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65%20-%20SRD%20L2.5e.pdf#page=19)
identifies SGOLDlite PMB8875 and rates its ARM926EJ-S up to 125 MHz and TEAKLite DSP at 104 MHz. The
S66 has the same processor family, with CHIPID 1A05 on the [tested hardware](sgold-startup.md). The
125 MHz processor rating does not qualify the entire S66 board at that speed. 208 MHz exceeds that
rating by 66%. Increasing this PLL would also change the memory and peripheral clocks derived from
it.

## Evidence

The [stock S66 control](sgold-stock.md), SHA-256 prefix
`c965c3c0dee4e2fe`, ran on isolated copies under `siemens-s66` without
a SIM. The host checkouts were pmb887x-emu 1c52d6433a and QEMU
8d09f959fd. Reproduce from the firmware root with `tools/emu/emu.py start`,
a distinct instance name per run, `--device siemens-s66 --flash COPY
--trace-time`, and the following trace options.

- Run A used `--trace-io CGU,EBU,SCU,PMIC --trace-log PMIC,CGU`. It
  recorded 46 seconds of guest time with F1, Down, a 24-second pause
  and F1 again. Timing varies with input and emulator speed.
- Run B used `--trace-io CGU,SCU,PMIC,STM,USART0,GPTU0,DIF --trace-log CGU`.
  Monitor reads after startup checked the clock and memory registers.
- Ghidra ARM little-endian v5T at A0000000 verified the clock and idle
  routines. A separate monitor read at 00001404 verified the ARM wait
  routine in RAM. Addresses and register values below are hexadecimal.
  Times and frequencies are decimal. The clock decoder is QEMU
  `hw/arm/pmb887x/cgu.c`, with module wiring in `gen/cpu_modules.c`.
  These are configured rates. Emulator throughput is not a CPU benchmark.

## Startup and idle

| Guest time (s) | Evidence | Effect |
|---|---|---|
| 0–0.120097 | CGU clock log | CPU, AHB and FPI2 at 26 MHz |
| 0.120073626 | A082DC4C, F45000A0 = 01070000 | PLL off. NDIV 7 and MDIV 1 give a ratio of 8/2 |
| 0.120073780–0.120074549 | A082DC5C and A082D99C, same register = 00030000 then 00030001 | Power up with 26 × (3+1)/(0+1) = 104 MHz |
| 0.120084780–0.120084934 | A082D9A0 sees F45000B0 bit 13, A082D9B0 writes 00030101 | PLL locked, bypass released |
| 0.120097126 | A082DB9C, F45000A8 = 00200000 | CPU and AHB both switch to 104 MHz |
| 0.120098462–0.120101202 | A082DB34 then A082DB9C, F45000A8 = 00200002 then 00220002 | FPI1 and SYS at 52 MHz, FPI2 remains on 26 MHz |
| 0.120104346 | A082DF44, F45000AC = 2000E122 | DSP and EBU select PLL, CPU division disabled |
| 0.651549943 | A082DDDC, F45000AC = 2100E122 | CLK32K enabled |
| 1.702733241 | A082DB18, F45000AC = 2100E172 | EBU selects AHB, still 104 MHz at the selector |

See the [full startup sequence](sgold-startup.md) for intervening writes.
The DSP clock can subsequently be gated independently, for example
A082DB18 writes 1100E177 at 5.685930872 s. The only later CON1 write
in run A reused 00220002. The active PLL setting stayed at 00030101.

A14B78C0–A14B78D8 saves CGU_CON2, changes bits under mask 1300 for
the wait and restores the saved value immediately afterwards. At
A14B78D0, 1300 selects 104/4 and 1100 selects 104/2. A14B78D4 calls
through A14FA964 to 00001404, where ARM drains the write buffer.
The wait-for-interrupt instruction is at 00001414. A14B78D8 restores
the original clock, including the other clock selectors. The first
26 MHz wait starts at 1.762656171 s and the first 52 MHz wait at
3.147270302 s. A set divider field alone has no effect while its enable
bit is clear.

Integrating intervals between consecutive `[CGU]: fCPU` records in run A
gave 96.78% at 104 MHz from 3 to 4 s. Between 31 and 36 s, after the
backlight boost went off, 98.77% was at 26 MHz and 1.23% at 104 MHz.
There were no other CPU rates in that run. A low idle reading alone
cannot establish the speed of foreground work.

## Bus and memory

- A00000D8 and A0090008 write F4400048 (SCU_EBUCLC) = 00000100,
  VCOBYP, at 0.119986974 and 0.120008666 s before the PLL switch.
  There was no stock access to F4400040 or F4400044 (EBUCLC1/2) in
  run A. Run B read back F0, F0 and 100 at 0040, 0044 and 0048.
  Stock boots from reset. This observation cannot establish the
  handshake requirements for changing clocks with SDRAM already live.
- At 0.120178305 s, PC 00087148 first writes EBU_CON F0000010 =
  05000000, decoded as BUSCLK LMB_DIV2 with SDCMSEL. Three subsequent
  writes through 0.120232649 s repeat the value. The CGU selector
  frequency is upstream of the bus divider. QEMU models EBU on SYS
  and cannot validate the physical SDRAM clock or signal margins.
- By 0.120219611 s, PCs 00087148 and 00087020 have set NOR CS0
  F0000080 = A0000021, BUSCON0 F00000C0 = A2520E00 (burst flash,
  synchronous wait), BUSAP0 F0000100 = 89321220. This is distinct
  from a conservative asynchronous NOR mapping. The whole sequence, its
  stock functions and FW89's flash boot: [sgold-startup.md](sgold-startup.md)
  fact 9.
- The same PCs complete the second SDRAM pass at 0.120233101 s.
  CS1 F0000088 = A8000031, BUSCON1 F00000C8 = 40720200 (SDRAM
  controller 1, 16-bit port), BUSAP1 F0000108 = 0. Both controllers
  retain SDRMCON = 20D52070, SDRMOD = 23 (burst 8, CAS 2) and
  SDRMREF = 0A19. Run B confirmed both sets at F0000050/58,
  F0000060/68 and F0000040/48. This is the emulator's branch of the
  stock's size probe: on the phone the second pass gets SDRMCON1 =
  208D1070 and CS1 = A8000041 ([sgold-startup.md](sgold-startup.md)
  fact 5). No later SDRAM timing writes accompanied
  the CPU clock changes. Only 8 MiB are physically present.
- The BSP cable preloader instead uses controller 0, CAS 3, a refresh
  count of 6 and conservative timings (`loaders/preloader/src/sdram.c`).
  A cable path needs independent checks for memory already containing
  executing code and live data. Stock boot initializes SDRAM after
  selecting the faster clock.

## Peripheral checks

- FPI1 feeds USART0 and DIF. At A100BEA8 the UART CLC divisor is 2.
  A100C5F8/A100C600 select BG = 9, FDV = 16B in fractional mode,
  giving 26 MHz × 363 / (512 × 16 × 10) ≈ 115,210 baud.
- At A0B311B4 and A0B3161C, DIF_CLC = 100 and BR = 1 give
  52 MHz / (2 × (1 + 1)) = 13 Mbit/s in QEMU's serial DIF model.
  This predicts 28.593 ms for 132 × 176 × 16 bits and agrees with
  the [stock DMA trace](sgold-s66-peripherals.md). CPU speed alone
  cannot shorten the serial transfer once the FIFO stays fed.
- FPI2 feeds STM, GPTU0 and I²C. STM_CLC = 001A1A14 at A175C008
  divides 26 MHz by 26 for a 1 MHz time base. GPTU0_CLC at A1531730
  uses RMC = 1. The ADC is on SYS. The [DSP startup](sgold-s66-dsp.md)
  uses the PLL clock.

## Supply

Stock first writes PMIC register 09 = B7 (SUPPLY_CONTROL_1) and 0A =
0E (SUPPLY_MODE) at 0.153782720 s, after the ARM switch. At 0.153922936 s
registers 06/07 become 2F/09. The later values 3F/0D enable audio
and boost. Register 07 changes from 0D to 09 at 30.678597429 s and
back at 37.422932830 s. The CPU waits do not rewrite register 09.
No inference about actual rail voltage follows from a register value
alone.

[Siemens S65 §6.1.2.11, p.
27](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65%20-%20SRD%20L2.5e.pdf#page=27)
lists nominal 1.5 V UC and DSP domains and 1.8 V memory domains on that design. These are reference
values for the S65. No S66 rail was measured and there is no evidence for raising supply voltage.

## FW89 S66 application RAM path

The full S66 RAM image selects the stock 104 MHz PLL output once.
The cable loader and first image check run at 26 MHz. Bare,
NSH and the diagnostic shell keep their original clock setup.

The cable path enters with IRQ and FIQ masked, the stack in internal
SRAM and caches and MMU prepared by `head.S`. The first check covers
every page at 26 MHz. The switch requires the S66, S65 or SL65 board
match, CHIPID 1A05, 8 MiB and the pinned BSP loader's controller 0 layout. The CS1
window has moved from B0000041 to A8000041. BUSCON1 remains 30700200.
The S66 flash code's cold SDRAM setup would reinitialize live storage.

| Field | Cable, retained | Stock cold setup |
| --- | --- | --- |
| SDRMCON | 0087CFFF in the emulator | 20D52070 in the emulator, 208D1070 on the phone |
| CRAS / CRP / CRCD | 15 / 3 / 3 | 0 / 0 / 0 |
| CRFSH / CRSC / CRC during initialization | 15 / 3 / 7 | 7 / 0 / 5 |
| Burst length / CAS | 8 / 3 | 8 / 2 |
| Refresh count, units of 64 cycles | 6 | 25 |

The pinned loader (SHA-256 `9a300cb94fea0c3590958586dc44a529eba117f92fec7905d9fc8fb48926965c`)
probes AWIDTH 0–3 and keeps the first width giving the largest address
space. For a 23-bit result it sets BANKM to 2 and mirrors AWIDTH in
PAGEM. At offsets 5F4–624 the binary combines 0087CFFF with the width
times 81000 (hex). The only possible words are 0087CFFF, 008FDFFF,
0097EFFF and 009FFFFF. FW89 checks that equation before the switch
and requires the identical incoming word afterward. It does not set
or probe a new geometry. The 8 MiB window, controller, CAS mode and
refresh count are checked separately.

The BSP `loaders/flasher89/src/clocks.c` live switch keeps those
conservative memory settings on PMB8875. It skips its PMB8876 208 MHz
phase. FW89 uses stock's protected asynchronous CS4 alias for NOR,
disables CS0, enters controller 0 self-refresh, applies the stock CGU
sequence above, requests the BSP's SCU_EBUCLC2 handshake and exits
self-refresh. The flash cold path has no live memory to preserve.
Only internal SRAM code, constants and stack are used during the
transition. PLL and handshake polling are bounded. An invalid initial
layout stops before clock changes. After a transition fault the CPU
stays in SRAM and stops feeding the external PMIC watchdog. No further
serial output is guaranteed in that case.

With FPI1 at 52 MHz FW89 reprograms USART0 for the detected cable baud.
FPI2 stays at 26 MHz for I²C, STM and GPTU0. CRC check b verifies all
payload pages at the new clock before entering NuttX. These checks cannot
qualify SDRAM margins, rail voltages or the watchdog on a physical board.

The three standard Settings rates use CGU_CON2 bits 1300 (hex). 104, 52 and 26 MHz use
0100, 1100 and 1300 respectively. Readback precedes publication to the UI.
A new statistics interval starts at each change. All other clock domains
retain their boot settings. Choosing 26 MHz in Settings still runs the
bus at its new rate.

## Cable fallback and experimental speed

The S66 preflight logs a single snapshot. The board, chip, oscillator,
SDRAM controller, geometry, refresh and protected CS0 are mandatory.
When just the protected CS0 timings differ, or EBU_CON has SDCMSEL or
BUSCLK set, the firmware keeps the original bus setup at 26 MHz and
repeats the image check at that rate. Other EBU_CON fields don't block
the switch. The owner's S66 (hwid 333) reads EBU_CON = 00000068 after
every cable boot (`FW89-hw/logs/s66-*.log`, 2026-12-13): ARBMODE 01,
ARBSYNC and EXTACC, with BUSCLK and SDCMSEL clear. The bsp example
`examples/another_timer/main.c:263` uses 68 as its baseline, so this is
probably the reset value. The emulator reads 0
([gap](../emu-gaps/2026-12-13-s66-ebu-con-after-cable-boot.md)). The
switch's own check `stable_memory_clock()` only tests those two fields.
An emulator run with EBU_CON preset to 68 reached 104 MHz and passed
the full-rate audio test. The DSP can use the independent 104 MHz PLL output after
checking the BSP's oscillator configuration. The CPU and EBU do not
switch in this path.

On an accepted 104 MHz transition, the explicit 208 MHz warning can
authorize one attempt. The CPU and AHB use phase 2. The EBU retains
the PLL selector, FPI1 and FPI2 keep their existing sources, and no
SDRAM mode or supply change accompanies the selection. Leaving this
mode selects PLL for AHB before disabling phase 2. This mode exceeds
the published rating. See [C75 evidence and limits](sgold-208-evidence.md).

## Clock switching

Ghidra on the Cingular control (above); addresses and values hexadecimal.

- **Domain table.** FUN_a082df78 indexes seven 28-byte clock domains at A083964C (literal at
  A082DFB4). FUN_a082df4c maps a domain's setting (0–5) to one of its 14-byte configurations
  through a halfword table, clamped to the domain's count. FUN_a082de2c(domain, setting) looks
  both up and calls FUN_a082da28, which writes the configuration's CGU fields under the domain's
  masks (domain 0 through the DSP clock select FUN_a082d9c0; domain 1 CGU_CON1 and CGU_CON2).
  FUN_a082d974 and FUN_a082d93c enable and release the PLL for a user mask and wait for
  CGU_STAT bit 13.
- **The CPU domain** is domain 1 at A0839674: four configurations at A0839768, CON1 mask
  FF8FFFFF (the AHB selector), CON2 mask FFFFECFF (the CPU divider). Settings 0–2 select
  CON1 00200000 / CON2 1300 (PLL / 4, 26 MHz), 3 selects CON2 1100 (52 MHz), 4 and 5 select
  CON2 0100 (104 MHz). Every configuration keeps the AHB on the PLL, so the AHB, the EBU, SDRAM
  refresh (SDRMREF) and the NOR burst timings (BUSCON0/BUSAP0) see 104 MHz at every CPU clock
  and are never rewritten with it.
- **Votes.** A125795C(client, setting) records a client's setting (clients are handles
  A55A0000 + n, n < 36 hex; at least 40 call sites, among them the UART at A100BAD4 and the
  display at A0B31244).
  FUN_a1257554 picks the highest setting with a nonzero request count per domain and calls
  FUN_a082de2c when it changed. Which clients vote on domain 1, and when, was not traced; in
  every emulator run the running CPU clock stayed at 104 MHz.
- **Idle.** A14B78B0 (callers A14A0FC0, A14A1024, A14A10CC) saves CGU_CON2, sets the CPU
  divider to 1300 (26 MHz), or to 1100 (52 MHz) when the word at 00088000 is nonzero
  (FUN_a1131a80), waits through A14FA964 → 00001404 and restores the saved word. FUN_a1131620
  increments that word each time it starts a transfer and the stock clears it at A1130784.
  While MIDI played the waits used 1100; the PMIC and PLL settings did not change.
- **S65.** The S65 stocks have the same domain configurations byte for byte (at A0839854 in all
  fifteen S65 dumps checked, versions with SHA-256 prefixes 2ada32f6, 9f2d677a and 098380ec
  among them), the same domain setter and DSP clock select (A082DDD0, A082D964) and the same
  idle divider sequence (at A12AE0B4 on the later firmware, A12AE7DC on the earlier). The
  stock S65 (sw58) under `--device siemens-s65` wrote CON2 1300 and 1100 for its waits at
  A12AE0C4 and restored 0100 at A12AE0CC, with CON1 00220002 throughout.

### FW89 on the flash image

`hal_clock_run()` and `hal_clock_wait()` on SGOLD flash images (hal/src/boot/sgold.c) offer the
SGOLD2's four rates. 104 (the default), 52 and 26 MHz are the stock's domain 1: CON2 0100, 1100
and 1300 with the AHB on the PLL. 208 MHz is the PMB8875 community patches' mode (below). Each
wait divides the CPU as the stock's idle routine does: to 26 MHz, or 52 MHz while a client
(audio, Java) asks for it; at 208 MHz the divider's / 4 makes 52 MHz the lowest wait. Every
change of the running clock or the waits' level is logged as
`cpu: run=<MHz> idle=<MHz> cap=<MHz> by=<cap|client> cpu_mhz=<decoded>`, and a new running
clock adds ` measured=<MHz>`, timed by the STM with the boot line's loop
(`hal_clock_measure_cpu_khz()`). In the emulator (pmb887x-emu 2f6ddc8e2e) the four rates
measured 26.0, 52.0, 104.0 and 207.9 MHz on the S66 and the S65.

### The clock while the radio is on

S65 v58 on the emulator's cell and in a call on the Osmocom network, CGU_CON2 traced: the running clock is
always 104 MHz (0100) and only a wait divides it, to 26 MHz (1300) or 52 MHz (1100). Time at each, waits included:

| | 104 MHz | 52 MHz | 26 MHz |
|---|---|---|---|
| Search | 62 % | | 38 % |
| Camped, idle | 36 % | | 64 % |
| Call | 12 % | 4 % | 84 % |

FW89 does the same: with GSM on, layer 1 lifts a 26 or 52 MHz cap of the user's to 104 MHz
(`L1_CPU_FULL_ON_AIR`, CPU_CLIENT_RADIO in platform/cpu.h); the waits stay as low as without it,
26 MHz in the camp and 52 MHz while layer 1 searches or has a channel (the stock waits at 26 MHz there too). A
frame's work at 26 MHz would be late: the DSP's commands have to be out before its next frame.

### 208 MHz

The stock S65/S66 never leaves the PLL's 104 MHz: its CPU domain has no faster configuration.
FW89 reaches 208 MHz as the C75v22 and CX75v13/v25 patches do on the same PMB8875
([sgold-208-evidence.md](sgold-208-evidence.md)): CGU_CON0's phase 2 byte 08 (104 × 12 / 6),
CGU_OSC phase 2 powered and released from bypass, the CPU undivided (CON2 0100) and the AHB
selector in CGU_CON1 on phase 2 (00420002 for the flash image's 00220002). Before the switch,
once, the EBU's clock handshake SCU_EBUCLC2 (request bit 0, ready bit 4), as the patched
stocks and the SGOLD2 stock before 208 MHz, and EBU_CON's SDCMSEL cleared under the EBUCLC1
handshake: all three patches clear it at start, and the SGOLD2 runs without it at 208 MHz. Back
below 208 MHz the AHB returns to the PLL, phase 2 is powered down and SDCMSEL is set again, so
104, 52 and 26 MHz keep the stock S66's exact bus setup.

The EBU stays on the PLL (CGU_CON2 EBU_CLKSEL 2, hal_sgold_clocks()) at every rate, so the
external bus clock does not change with the AHB: EBU_CON's BUSCLK (LMB / 2), SDRMREF (25 × 64
cycles), SDRMCON and the per-die NOR burst settings of `sgold_flash.h` keep their 104 MHz
meaning. FPI1, FPI2, fSYS and the DSP keep their sources; whatever is clocked by the AHB itself
runs twice as fast. The emulator models neither SDCMSEL nor the EBU's clock domains, so it cannot
test the bus side; the 208 MHz rate itself is outside the PMB8875's 125 MHz rating (above).

**SDRAM burst length 1.** Every PMB8875 patch known to work pairs the cleared SDCMSEL with burst
length 1 (C75v22 SDRMOD 20, CX75v25 `notlmb` 30, the `lmb` variant replacing SDRMCON as well;
[sgold-208-evidence.md](sgold-208-evidence.md)). SDRMOD's burst length is the EBU's own access
pattern as well as the SDRAM's mode, so it isn't a property of one board's memory. Entering 208 MHz
FW89 writes SDRMOD0/1 with the burst length 1 and the CAS latency kept (23 → 20 on the S66, the
C75's value) and waits for SDRSTAT.SDRM_BUSY (the controller's mode set); leaving, it restores the
old values, then SDCMSEL. An image that cleared SDCMSEL but kept burst length 8 stopped on a real
S66 when 208 MHz was chosen; whether that was the cause isn't known.

**The switch checks itself.** `hal_clock_run()` (hal/src/boot/sgold.c) moves to a
768-byte stack in SRAM, cleans the whole D-cache, reads four NOR lines (code and read-only data
of the image) and checks a 128-byte SDRAM probe at 104 MHz, switches as above, and checks again
before anything else runs: the four NOR lines through fresh line fills against the values read
before; 16 SDRAM words by single writes (the D-cache doesn't allocate on a write miss) read back
by line fills, then rewritten in the cache and written back as two whole lines, read back again;
the two guard lines around them unchanged. A failure goes back to the PLL at once (the AHB, phase 2
off, SDRMOD and SDCMSEL restored), checks again and returns false with the reason
(`hal_clock_run_fault()`, hal/clock.h). The governor (platform/cpu/cpu.c) then sets the cap to
104 MHz and logs `cpu: 208 MHz failed (<bits>: <names>), cap 104 MHz` and the registers at the
switch; Settings shows its failure toast and keeps the previous rate. Before every switch to
208 MHz it logs the registers (`cpu: to 208 MHz from ebu …`) and waits 50 ms, so that the line
is on the UART if the phone stops in the switch; after a good one, `cpu: 208 MHz checked, at
switch ebu …`. The line's fields: EBU_CON, BFCON, BUSCON0, SDRMOD0/1, SDRMCON0/1, CGU_CON0/1/2,
CGU_OSC, SCU_EBUCLC1/2. In the emulator (pmb887x-emu 2f6ddc8e2e): `to 208 MHz from ebu 5000000
4b43 a2520e00 mod 23/23 …`, then at the switch `ebu 1000000 … mod 20/20 … cgu 22000812/420002/
2000e122`, 207.9 MHz measured.

**Hardware: on the owner's S66 the NOR fails at 208 MHz, nothing else** (kit 06e638b6, profile 0
below). The fail-safe worked: `cpu: 208 MHz failed (04: flash), cap 104 MHz`, the phone running on
at 104. Before: `ebu 5000040 4b43 a2520e00 mod 23/23 con 20d52070/208d1070 cgu
22000012/220002/2000f322/ 30101 clc 0/10` (CON2's divider 1300 is the governor's 26 MHz idle at that
moment); at the switch: `ebu 1000040 … mod 20/20 … cgu 22000812/420002/2000e122/30505`. Every write
is the one meant: SDCMSEL cleared (5000040 → 1000040), burst length 1 (23 → 20), phase 2 byte 08,
OSC's phase 2 power and bypass bits (0x404, as the patches), CPU undivided (E122), AHB on phase 2
(420002), and CON2's EBU_CLKSEL still 2 (PLL; bsp CGU.cfg bits 6:4). The SDRAM word, line and guard
checks passed at 208 MHz and the NOR lines failed; back on the PLL the NOR read right again (no 80).
EBU_CON's BUSCLK and BFCON's EXTCLOCK divide the **LMB** clock (bsp EBU.cfg), not the EBU_CLKSEL
source; if the LMB follows the AHB, phase 2 doubles the S66's burst flash clock (EXTCLOCK 1, LMB/2:
52 → 104 MHz) with RCR 20CF's latency set for 52 MHz, past what the 880D's burst read allows, while
the SDRAM (BUSCLK LMB/2) would run at 104 MHz with its 52 MHz timings, which it can (SDRMREF's
refresh then comes twice as often). That fits a NOR-only failure; it is the working hypothesis, not
a measurement. The C75/CX75 patches don't change BFCON; their phones' flash and BFCON were not
compared.

**NOR profiles.** The switch tries the patches' setup first (profile 0); if only the NOR check
fails it goes back to the PLL and checks again. Except with the Intel 880D below,
profile 1 slows BFCON's EXTCLOCK one step
(LMB/2 → LMB/4; LMB → LMB/2) and, where clock feedback's DTALTNCY is the field's 2 × (EXTCLOCK + 1),
that latency with it (4B43 → 8BC3). A burst flash clock that doubles with the AHB is then 52 MHz
again; one that doesn't runs at 26 MHz, slower but in spec. SDRAM keeps its clocks in both: slowed,
its refresh would be too. Leaving 208 MHz restores BFCON. The profile that worked is tried first
next time. After each attempt the governor logs
`cpu: 208 MHz ebu profile P tried F nor A want W got G`: the profile, the faults of the profiles
before it (a byte each) and the first NOR word that read back different, so a failure on the phone
says whether the NOR returns shifted data (latency) or garbage.

**Intel 0089:880D** (first seen on an S66). The handset log at 00:56:18 (308PM, build 7750c82eb)
reported `profile 3 tried 04040404`. With the original BFCON 4B43 and the slower
8BC3, the first mismatch was 16 bytes into a 32-byte line (A0AEF630). This is
the boundary of two eight-halfword bursts. Extending ADDRC, AHOLDC, WAITRDC,
BURSTC and RDRECOVC moved the mismatch earlier to A0AEF628, where the CPU
got 60004FF8 instead of zero. Clearing early burst signalling made no difference.
The checks passed again on returning to 104 MHz.

On the same handset build 385ab380d read 676E676E for 7500676E at
A0D25380 with BFCON 8BC3. The first halfword was repeated. EXTCLOCK
had changed from /2 to /4 while BUSAP0.BURSTC stayed at 2. Setting
DBA0 or using CS4's asynchronous timings on CS0 also failed.

The S66 retries use the synchronous Intel L18 settings in the PMB887x
BSP's `examples/flash_bench/main.c` (PROFILES_L18) and `tune.c`
(timings_to_settings). Each BURSTC matches the divider. DTALTNCY stays
at four. The CPU runs the switch in SRAM and checks both registers
before selecting phase 2. These are controller settings only. FW89 leaves
the die's RCR, CS4, BUSCON0 and write protection alone.

| Profile | BUSAP0 | BFCON | External clock |
| --- | --- | --- | --- |
| 0 (stock) | 89321220 | 4B43 | LMB / 2 |
| 1 | 80821222 | 4B43 | LMB / 2 |
| 2 | 80831222 | 4B83 | LMB / 3 |
| 3 | 80841222 | 4BC3 | LMB / 4 |

Retries require the original BFCON 4B43, BUSCON0 A2520E00 and BUSAP0
89321220, a flash-only failure and a clean rollback. Each 880D
trial fills each of four NOR lines starting at all eight word offsets
and repeats the SDRAM checks. The switch back restores BUSAP0 and
BFCON and checks them and BUSCON0. The emulator exercises the retry
and rollback sequence but has no EBU timing model. Other dies keep the
extended CS0 read cycles as the last profile.

On the same S66, build 67b82880c at 01:44:29 reported
`profile 3 tried 00040404` with BFCON 4BC3. Profiles 0 through 2
failed the flash read check. Profile 3 passed it, ran the camera and
reached `208 MHz ran 30 s, kept`. This confirms the switch on this
handset. The checks and rollback remain active on every switch.

An SL65 with the same die and registers (BFCON 4B43, BUSCON0 A2520E00) failed on
2026-12-29 with the profiles for other dies: at A0D25380 profile 1 (8BC3) repeated
the first halfword, exactly the S66's result of build 385ab380d. The Intel profiles
are therefore chosen by the die, 0089:880D on CS0, on every phone. The owner
confirmed 208 MHz on the SL65 with them the same day.

**The default.** 208 MHz is the default cap on every SGOLD phone's installed image. Only the S66 and
the SL65 have run it, both with the 880D; on another flash die the checks decide, and a phone
that fails them runs at 104 MHz. RAM boot stays at 104, and
a firmware update and a restart go back to 104 MHz first.

**A stop within 30 s is not repeated.** A check can't catch a core that fails at
208 MHz later, or a bus that hangs. 208 MHz is applied as a trial: the system settings' key
`cpu_208_trial` is set before the switch and cleared once the phone has run 30 s at that clock
(`cpu: 208 MHz ran 30 s, kept`), or at a switch-off or restart that was asked for. A dark screen puts
the clock to 104 MHz: that time doesn't count, and the key is cleared for as long. A start that can't
save the key (/data read-only or in RAM) stays at 104 MHz (`cpu: no lasting settings, 104 MHz`).
A start that finds it set with the cap at 208 starts at 104 MHz, sets the cap back and logs
`cpu: 208 MHz stopped within 30 s last time, 104 MHz; Settings > Processor to try again`
(ui/sdk/sdk_ui.c). `*` held at power-on still gives 104 MHz for one boot.
