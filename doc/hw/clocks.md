# Clocks: PLL, clock domains and frequencies

## Summary

FW89 starts with every clock domain on the 26 MHz oscillator ([boot-handover.md](boot-handover.md)).

**The working setup** is used by the stock firmware on both phones and by the bsp's validated
flasher89:
- PLL 26 MHz × 4 = 104 MHz;
- CPU, AHB and EBU at 104 MHz;
- fSYS, FPI1 and AHB_PER at 52 MHz;
- STM at 1 MHz.

**Optionally**, the CPU and AHB go to 208 MHz through phase shifter 2, with the EBU kept at
104 MHz. The stock EL71 does this about 2 s after boot; the stock S75 never does, so on the S75
it is not verified.

**Order:**
1. Lock the PLL while it is bypassed.
2. Move AHB and EBU over.
3. Do the EBU clock handshake.
4. Move the peripheral domains.
5. Retime the flash and initialise SDRAM ([ebu-sdram.md](ebu-sdram.md)).

Anything clocked from FPI1, such as USART0's baud rate, must be reprogrammed after FPI1 changes.

Frequencies below are computed with the formulas of bsp `lib/cpu.c` (oscillator 26 MHz,
`lib/pmb887x.h:9`):
- PLL = 26 MHz × (NDIV+1)/(MDIV+1);
- phase n = PLL × 12/(K1×6+K2).

Trace names (trace-el71, trace-s75, gdb dumps) are defined in
[boot-handover.md](boot-handover.md#how-the-state-was-captured).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | At the jump all domains run at 26 MHz; the PLL output is bypassed. | el71, s75 | [boot-handover.md](boot-handover.md) facts 15–16 | verified |
| 2 | PLL bring-up: CGU_OSC = 0x00030000 (NDIV 3, MDIV 0, powered down, bypassed); CGU_CON0 = 0x1120080B; CGU_OSC \|= PLL_POWER_UP (bit 0); poll CGU_STAT.LOCK (bit 13) until set; CGU_OSC \|= PLL_BYPASS_N (bit 8). Result: PLL 104 MHz. | el71, s75 | Ghidra /es89/EL71 A054E2F8–A054E304 and A054E2A0–A054E2D8; trace-el71 0.121021–0.121033 s (el71 PCs A054E2FC, A054E304, A054E2C4, A054E2D8; s75 PCs A02329E8, A02329B0, A02329C4) | verified |
| 3 | CGU_CON0 = 0x1120080B sets PHASE1 K1=1 K2=3 (138.67 MHz), PHASE2 K1=1 K2=0 (208 MHz), PHASE3 K1=4 K2=0 (52 MHz), PHASE4 K1=2 K2=1 (96 MHz). The phase outputs stay powered down at init. PHASE2 and PHASE4 match the bsp's values (`loaders/flasher89/src/clocks.c:16-19`). | el71, s75 | Ghidra constant at A054EA84; trace | verified (values); frequencies computed |
| 4 | Domain switch order at init, all within about 4 µs, executed **from NOR** with the bootcore's flash timings, before the flash is retimed (step list under Sequence). | el71, s75 | trace-el71 0.121034–0.121038 s; trace-s75 0.121010–0.121015 s; same values on both | verified |
| 5 | The EBU follows the AHB clock at init: CGU_CON2.EBU_CLKSEL = 7 (AHB). Then the stock runs this handshake: SCU_EBUCLC1 bit 0 set; poll SCU_EBUCLC1 bit 4 until set; clear EBU_CON.SDCMSEL (bit 26); SCU_EBUCLC1 = 0. | el71, s75 | Ghidra /es89/EL71 A054E56C–A054E59C; trace-el71 0.121034619–0.121034725 s | from stock code; verified in emulator |
| 6 | State after the stock init: CGU_OSC = 0x00030101, CON0 = 0x1120080B, CON1 = 0x00220002, CON2 = 0x0000E070, CON3 = 0x10000302. That gives CPU = AHB = EBU = 104 MHz, fSYS = FPI1 = AHB_PER = 52 MHz, FPI2 = DSP = 26 MHz; CLK48M and MMCI off. The **DMA clock is disabled** (CON3 bit 28) and AFC32K is enabled (CON2 bit 13). | el71, s75 | gdb dump at the first PM_WADOG write (el71 A04D1C44, s75 A01CBFAC) | verified |
| 7 | STM: the stock sets STM_CLC = 0x001A1A14 (RMC 26, RMC2 26) right after SDRAM init. With FPI2 on the oscillator the STM runs at 26 MHz / 26 = **1 MHz**. With FPI2 on the PLL (52 MHz) the divisor is RMC + RMC2 = 52, again 1 MHz. Stock timestamps are STM_TIM0 in µs. | el71, s75 | trace-el71 0.121269 s (PC 0008A008); `lib/cpu.c:83-93`; Ghidra A12DFE9C–A12DFEB4 (SRAM 0x8A038/0x8A044 read STM_TIM0) | verified |
| 8 | **208 MHz mode** (stock EL71 at 2.07 s): CGU_OSC = 0x00030505 (PHASE2 powered, not bypassed); CGU_CON2 = 0x1000E127 (EBU_CLKSEL = PLL, so the EBU stays at 104 MHz; DSP clock and MS clock off); SCU_EBUCLC2 = 0xF1 (bit 0); CGU_CON1 = 0x00420002 (AHB = PHASE2). Result: CPU = AHB = 208 MHz with no CPU divider. The EBU source moves from AHB to the PLL **before** AHB moves to 208 MHz. | el71 | trace-el71 2.066778–2.066780 s (PCs A054EB00, A054E6A8, A054E844) | verified (emulated) |
| 9 | The bsp's flasher89 uses the same 208 MHz setting (PHASE2 K1=1 K2=0, AHB = PHASE2, EBU on the 104 MHz PLL output), validated on hardware. | PMB8876 phones | `loaders/flasher89/src/clocks.c:150-159, 173-179` | verified (bsp, hardware) |
| 10 | The stock S75 stays at 104 MHz throughout boot; it never selects PHASE2. | s75 | trace-s75 (no fCPU 208 MHz line in 40 s) | verified (emulated) |
| 11 | The stock firmware lowers the clock when idle: AHB → oscillator and CPU divider on (CPU 6.5 MHz), then back. This is power management, not part of the boot. | el71, s75 | trace (`fCPU: ... -> 6500000 Hz` at 2.95 s el71, 3.29 s s75) | verified (emulated) |
| 12 | USART0's baud rate is derived from FPI1 (`lib/usart.c:32-40`). The boot ROM's 115200 baud setting (BG 0x0C, FDV 0x1D8 at 26 MHz) gives about 230 kBd once FPI1 is 52 MHz. | el71, s75 | bsp; [boot-handover.md](boot-handover.md) fact 14 | inference |
| 13 | **The stock's idle switch** (step list under "Idle"), from TCM: write buffer drained; SDRAM into self-refresh (EBU_SDRMREF0 \|= SELFREN, poll SELFRENST, clear SELFREN); CGU_CON2 \|= 0x1370 (CPU_DIV 3 with CPU_DIV_EN, EBU_CLKSEL = AHB) when the word at 0x802C4+0x18 is set, else \|= 0x1300 (the divider only); CGU_CON1 &= ~0x00700000 (AHB_CLKSEL = BYPASS, the oscillator); write buffer drained, wait for interrupt; CGU_CON1, then CGU_CON2 back to their saved values; SDRAM out of self-refresh (SELFREX, poll SELFREXST, clear). Traced values: el71 (208 MHz) CON2 0x2000E123 → 0x2000F373, CON1 0x00420002 → 0x00020002; s75 (104 MHz) CON2 0x2000E073 → 0x2000F373, CON1 0x00220002 → 0x00020002; SDRMREF0 0x0A19 → 0x1A19 → 0x0A19, then 0x0E19 → 0x0A19 on both. | el71, s75, s68 | TCM dumps (gdb at 12 s): el71 0x1424–0x1524 (deep path PCs 0x146C–0x1490), s75 0x1448–0x1548 (PCs 0x1500–0x1520), s68 PCs 0x14E4/0x14FC; drain helper el71 A07FD154 (`mcr c7,c10,4` + three NOPs); trace-idle | verified (emulated) |
| 14 | The idle level is CPU = 26 MHz / 4 = **6.5 MHz**, AHB = EBU = 26 MHz. CON1's FPI1 and fSYS fields and CON3 are not written: **fSYS, FPI1 and AHB_PER stay at PLL / 2 = 52 MHz**, FPI2 on the oscillator, the DSP on PHASE1 and the MS clock on the PLL; the PLL stays locked. Fact 11's "AHB → oscillator" changes no peripheral clock (table under "Idle"). | el71, s75, s68 | trace-idle (`fCPU`/`fAHB` lines only; no `fSYS` line at the switch); fact 13's values | verified (emulated) |
| 15 | **Back to full speed before any handler:** the routine is entered with IRQ and FIQ masked (CPSR 0x600001DF at TCM 0x1424 on the el71, called from the idle task at A04D8070, which masks through A07FCA28). The wait for interrupt ends on the pending interrupt, the clock and SDRAM are restored, and the interrupt is taken after the caller unmasks. The IRQ entry restores nothing. | el71 | gdb breakpoint at 0x1424; Ghidra-free disassembly of A04D7F78–A04D8110, A07FCA28–A07FCA5C | verified (emulated) |
| 16 | **A lighter idle** when the sleep-veto word (SDRAM 0xA8D956FC, the pointer at A04D6C18 + 0x4BC) has a bit of 0x1004: A04D7CF4 jumps to TCM 0x1420 instead. el71: a plain wait for interrupt at 208/104 MHz. s75: CON2 = (CON2 & ~0x1300) \| 0x1100 (CPU / 2 = 52 MHz) around the wait, no self-refresh (traced 278 times in 69 s). The word is set and cleared bitwise by A04D66C4/A04D66F8 and A04D6BC4/A04D6BE8; values seen 0x00000000–0x48582000 (bit 0x1000 often, bit 0x4 once). Which driver owns which bit is not identified. | el71, s75 | disassembly A04D7CF4–A04D7D10, A07FEBF4/A07FEBFC veneers, TCM 0x1420; gdb write watchpoint on 0xA8D956FC (90 s) | verified (emulated) |
| 17 | The idle task picks a mode from the byte at 0x81030+0x54 (0–6): modes 1, 2 and 4 take fact 13/16's switch (mode 2 after a test of the SCCU's reference measurement, A054ED6C, A054EDB0), mode 3 is the SCCU sleep, 5 and 6 are special (facts 27–29 under "SCCU sleep", which correct this fact's first version). In 69 s with the emulator's cell and the data cable, the SCCU sees only SLPCTRL.REFEN toggling (0x21/0x20, about 4200 writes) and its one-time set-up; no oscillator-off sleep. | el71, s75 | disassembly A04D7F78–A04D8110; trace-idle (SCCU) | verified (emulated) |
| 18 | **Residency** (stock, 69 s from power-on, the emulator's cell): el71 83.6 % at 6.5 MHz (26 328 waits, median 1.78 ms, longest 4.13 ms); s75 80.8 % (median 0.81 ms, longest 4.11 ms); s68 67.5 % (45 s). No wait is longer than a TDMA frame (4.615 ms): the stock idles at 6.5 MHz between layer 1's frame interrupts, it holds no request for layer 1 while camped. | el71, s75, s68 | trace-idle, `fCPU` lines | verified (emulated) |
| 19 | Switch times in the emulator: about 0.27 µs from self-refresh entry to the AHB switch and 0.15 µs from the AHB's return to the self-refresh exit. Emulated time is not cycle-accurate; there is no hardware value. | el71, s75 | trace-idle (EBU + CGU timestamps) | emulated only |
| 20 | The stock el71 also changes the running clock: 208 MHz from 2.07 to 12.76 s and for 4 ms at 44.80 s (fact 8's sequence, PC A054E844), 104 MHz otherwise (CON1 = 0x00220002 at A054E790). | el71 | trace-idle | verified (emulated) |
| 21 | **The stock S68 (v31) never selects 208 MHz** in 45 s from power-on (boot, network start, idle): CGU_CON1 is written only with AHB_CLKSEL = PLL (0x00220002/0x00220003, 104 MHz) or BYPASS (0x00020002/0x00020003, the 6.5 MHz idle), about 13 600 times each, and never with PHASE2 (0x0042xxxx); CGU_CON0 once (0x1120080B). As the S75 (fact 10), unlike the EL71 (fact 20). FW89 runs every board at 208 MHz (D65). Whether the stock S68 raises the clock for Java: fact 22. | s68 | `emu.py start --device siemens-s68 --flash S68.bin --trace-io CGU --trace-time` (2026-12-11) | verified (emulated) |
| 22 | **The stock S68 (v31) runs Java at 104 MHz too, and idles at 6.5 MHz under it.** From the start of its own Chess Master (Games menu) through the "Enable Sound?" prompt, the menus, a new game and the engine's answer to a move (about 28 s): CGU_CON1 = 0x00220003 (AHB on the PLL, 104 MHz) 1 882 times and 0x00020003 (the 6.5 MHz idle, fact 13) 1 877 times, never PHASE2 (0x0042xxxx, 208 MHz); CGU_CON2 0x1000E077 ↔ 0x1000F377 and 0x2000E073 ↔ 0x2000F373, and **no** 0x1000F127 (the 52 MHz light idle of fact 16, 11 131 times in the boot and idle before). So no clock is raised for a MIDlet, and no level is held above the deepest idle while it runs: the VM's waits are 6.5 MHz waits. | s68 | `emu.py start --device siemens-s68 --flash S68.bin --trace-io CGU --trace-time`, the game started from the stock menu at 65.9 s (trace line 143 246), 2026-12-11 | verified (emulated) |
| 23 | **The stock's switch from 208 to 104 MHz** (`clock_select_cpu_104mhz`, A054E7C0; `clock_select_ahb_pll`, A054E77C, the same steps): CGU_CON1.AHB_CLKSEL = PLL (through the helper at A0084000, a bic of 0x00700000, then 0x00200000); EBU_DisableClockBypass (A054E6C4): SCU_EBUCLC2 &= ~1, wait for bit 4, a flag at 0x802C4+0x18; CGU_CON2 = (CON2 & ~0x1370) \| 0x70 (EBU_CLKSEL = AHB, no CPU divider); PLL_Disable(0x404) (A054EADC): CGU_OSC &= ~0x404, PHASE2 powered down and bypassed; then A054E5AC(2) and A054E558(2), the user mask at 0x802E4 cleared and set again, each running fact 5's SCU_EBUCLC1 handshake (A054E5AC with EBU_CON.SDCMSEL set, A054E558 with it cleared). No SDRAM self-refresh around it. Traced: CON1 0x00420002 → 0x00220002, CON2 0x2000E123 → 0x2000E073, CGU_OSC 0x00030505 → 0x00030101. The result is the stock S75's and S68's state (facts 6, 10, 21): CPU = AHB = EBU = 104 MHz from the PLL. | el71 | Ghidra /es89/EL71 at the addresses given; `emu.py start --device siemens-el71 --trace-io CGU,SCU,EBU --trace-time` of EL71v45, the switch at 12.756909 s (2026-12-11) | verified (emulated) |
| 24 | **The stock's switch from 104 to 208 MHz** (`clock_select_cpu_208mhz`, A054E810): PLL_Enable(0x404) (A054EAF0): CGU_OSC \|= 0x404 if not set, then a wait of one STM tick (the thunk A01D4C60 to SRAM 0x8A054); CGU_CON2 = (CON2 & ~0x1370) \| 0x120 (EBU_CLKSEL = PLL, CPU_DIV 1 without CPU_DIV_EN); SCU_EBUCLC2 bit 0 and wait for bit 4; CGU_CON1.AHB_CLKSEL = PHASE2; A054E558(2). This is fact 8's sequence. | el71 | Ghidra /es89/EL71 A054E810, A054EAF0; trace-el71 2.066778 s | verified (emulated) |
| 25 | **The stock's own 52 MHz running state** (`clock_select_cpu_52mhz`, A054E734): CGU_CON2 = (CON2 & ~0x1370) \| 0x1120 (EBU_CLKSEL = PLL, CPU_DIV_EN with CPU_DIV 1: CPU = AHB / 2); EBU_EnableClockBypass (SCU_EBUCLC2 bit 0, wait for bit 4); AHB_CLKSEL = PLL; PLL_Disable(0x404); A054E5AC(2). So the EL71's 52 MHz is the CPU divider on the 104 MHz AHB, with the EBU on the PLL. The table at A0820304 maps the firmware's CPU states 0-3 to it, 4 to 104 MHz and 5 to 208 MHz. Not seen in the 70 s traces (states 4 and 5 only). | el71 | Ghidra /es89/EL71 A054E734, A0820304 | from stock code |
| 26 | **EBU_CON.SDCMSEL**: the stock clears it in its boot handshake (fact 5, 0.136 s) and leaves it clear for its whole run; A054E5AC sets it and A054E558 clears it again within each switch of fact 23. FW89's EBU set-up (hal/src/boot/ebu.c) leaves it set after the boot; its 104 MHz switch, the stock's steps, ends with it clear. | el71 | trace of fact 23 (EBU_CON writes); FW89's trace at the cap (`build/run/<instance>/trace.log`) | verified (emulated) |

## Sequence

The stock init after the SCU watchdog is disabled and CP15 is prepared ([watchdog.md](watchdog.md)).
Values are identical on both phones.

1. CGU_OSC = 0x00030000.
2. CGU_CON0 = 0x1120080B.
3. CGU_OSC = 0x00030001 (PLL power-up). Wait for CGU_STAT bit 13 (lock).
4. CGU_OSC = 0x00030101 (bypass off: PLL output 104 MHz available).
5. CGU_CON1 = 0x00200000: AHB = PLL. **CPU and AHB are at 104 MHz from here.**
6. CGU_CON2 = 0x00000070: EBU = AHB. **The EBU is at 104 MHz from here,** still with the
   bootcore's CS0 timings.
7. EBU clock handshake: SCU_EBUCLC1 bit 0 set, wait for bit 4, clear EBU_CON bit 26,
   SCU_EBUCLC1 = 0.
8. CGU_CON2 = 0x0000C070 (CLK48M off).
9. CGU_CON3 = 0x00000300 (MMCI clock off), then 0x00000302 (AHB_PER = PLL/2 = 52 MHz).
10. CGU_CON1 = 0x00200002 (FPI1 = PLL/2 = 52 MHz), then 0x00220002 (fSYS = PLL/2 = 52 MHz).
11. CGU_CON3 = 0x10000302 (DMA clock off).
12. CGU_CON2 = 0x0000E070 (AFC32K on).
13. Flash retiming and SDRAM init from SRAM ([ebu-sdram.md](ebu-sdram.md)).
14. STM_CLC = 0x001A1A14 (STM 1 MHz).

**For FW89**, steps 1–7 and 9–10 are the minimum to reach 104 MHz.
- Step 2 uses the [USB example's PLL](usb.md) on SGOLD2. NDIV 7 and MDIV 1
  give 26 MHz × 8 / 2 = 104 MHz. Setting them here avoids changing the
  active CPU and memory clock source during cable insertion.
- Step 8: keep CLK48M as the USB driver needs it.
- Step 11: the stock disables the DMA clock here. FW89 uses DMA for the display, so it leaves the
  clock on (CGU_CON3 bit 28 clear).
- Move to 208 MHz only after SDRAM works, using fact 8's order (EBU to the PLL first), and only on
  the EL71 until the S75 is verified.

**FW89 at 208 MHz (D65), `hal_boot_clock_208()`:** after the EBU sequence, on both phones: SDRAM
self-refresh entry, CGU_CON2.EBU_CLKSEL = PLL, SCU_EBUCLC2 bit 0 and wait for bit 4 (the bsp's
handshake), self-refresh exit, CGU_OSC |= PHASE2 power-up and bypass-off, CGU_CON1.AHB_CLKSEL =
PHASE2. After the switch CGU_OSC = 0x01070505, CON1 = 0x00420002, CON2 = 0x00002020, CPU = AHB =
208 MHz, EBU 104 MHz, fSYS = FPI1 = AHB_PER = 52 MHz.

**FW89 (T1.3), `hal/src/boot/clock.c`:** steps 1–7, 9, 10 and 12 with the PLL change above, from SRAM,
followed directly by the EBU sequence ([ebu-sdram.md](ebu-sdram.md)). Without step 8, CLK48M stays
on its handover source (the oscillator, CGU_CON2 = 0x00002070 at the end); without step 11 the DMA
clock stays on (CGU_CON3 = 0x00000302). STM_CLC (step 14) is written earlier, before the PMIC
watchdog is taken over, because the watchdog service needs a timestamp; FPI2 stays on the
oscillator, so the STM runs at 1 MHz either way. USART0 is reprogrammed for 115200 baud at
FPI1 = 52 MHz (BG 27, FDV 508) before the first output.

## Idle

**How it was captured (trace-idle):** stock EL71v45, S75v40 and S68v52 on copies, 70 s each:
`pmb887x-emu --device siemens-<board> --fullflash <copy> --headless --trace 'CGU,SCU,GPTU*,STM'
--trace-time` (and again with `'SCCU,EBU,CGU'`); TCM dumps and breakpoints with
`... -- -gdb tcp:127.0.0.1:<port>` and `gdb-multiarch` (`dump binary memory tcm.bin 0 0x4000`,
`break *0x1424`, `watch *(unsigned*)0xA8D956FC`). Emulator ef7555cf19 (qemu 96ef1208ad).

**The stock's sequence** (fact 13), with IRQ and FIQ masked:
1. Drain the write buffer (`mcr p15, 0, r0, c7, c10, 4`), three NOPs.
2. EBU_SDRMREF0 |= SELFREN; wait for SELFRENST; clear SELFREN.
3. CGU_CON2 |= CPU_DIV_EN | CPU_DIV(3), and EBU_CLKSEL = AHB if the EBU is on the PLL.
4. CGU_CON1.AHB_CLKSEL = BYPASS. **CPU 6.5 MHz, AHB and EBU 26 MHz.**
5. Drain the write buffer, wait for interrupt.
6. CGU_CON1, then CGU_CON2 back. **Full speed.**
7. EBU_SDRMREF0 |= SELFREX; wait for SELFREXST; clear SELFREX.

Between 2 and 7 nothing touches SDRAM or the flash: the stock runs it from TCM. For one
instruction after step 3 (and before the last store of step 6) the EBU is on the AHB at its fast
rate, with SDRAM in self-refresh.

**Clock dependencies.** Module clocks and buses from the bsp's `lib/data/pmb8876.cfg` (columns 5
and 6), sources from FW89's state after `hal_boot_early()` (D65):

| Domain | Running (FW89) | At 6.5 MHz | What hangs off it | Changes? |
|---|---|---|---|---|
| CPU | AHB = 208 MHz | AHB / 4 = 6.5 MHz | the code; the DSP's and layer 1's interrupt handlers | yes: only while waiting, never in a handler (fact 15) |
| AHB | PHASE2, 208 MHz | oscillator, 26 MHz | CPU bus, SRAM, VIC; DMAC (ML-AHB) | yes |
| EBU | PLL, 104 MHz | AHB, 26 MHz | NOR flash, SDRAM, the SDRAM refresh counter (REFRESHC 0x19 × 64 EBU clocks) | yes: SDRAM is in self-refresh, nothing reads the flash |
| SDRAM | auto refresh | self-refresh | everything in SDRAM, every DMA transfer to or from it | no access possible: a running DMA transfer forbids the level |
| fSYS (FPI3) | PLL / 2, 52 MHz | the same | EBU, ADC, AFC, TPU (layer 1's frame timer), GPRSCU, MMICIF | no |
| FPI1 | PLL / 2, 52 MHz | the same | USART0/1 baud rate, SSC, SIM, USB's bus side | no |
| AHB_PER | PLL / 2, 52 MHz | the same | DIF (the display bus), I2C (PMIC, audio), MMCI/MCI, USIF, CIF | no |
| FPI2 | oscillator, 26 MHz | the same | STM (time, D47), GPTU0 (the tick, its rate measured at start), GPTU1, CAPCOM, GPIO, SCU, CGU, RTC, keypad | no |
| DSP | PHASE1, 138.67 MHz | the same | the DSP: PCM playback, the radio's DSP side | no |
| MS | PLL, 104 MHz (with layer 1) | the same | the modulator | no |
| CLK48M, MMCI clock | as set | the same | USB, the card's bus clock | no |
| 32 kHz | the crystal, AFC32K | the same | RTC, SCCU, the S75 W2182's CLK32 | no |
| PLL | locked, 104 MHz | the same | every PLL / 2 domain, PHASE1/2 | no |

**The rule:** an idle switch changes only CGU_CON2.CPU_DIV(_EN), CGU_CON1.AHB_CLKSEL and
CGU_CON2.EBU_CLKSEL; the last two only with SDRAM in self-refresh, no DMA channel running and
no flash access. Everything clocked from the PLL's divider or the oscillator keeps its rate, so no
baud rate, I2C or MMCI timing, tick or display bus changes, and nothing has to be re-derived.

**FW89 (D70):** `hal_clock_wait()` (hal/src/boot/clock.c) is steps 1-7 as one asm block in
`.ramfunc` (SRAM; NuttX's page tables are in SRAM too, so a TLB walk touches no SDRAM). FW89's
CON2 has EBU_CLKSEL = PLL (D65), so step 3 is the el71's 0x1370 form on every board. The stock's
jump to a cache-line-aligned wait instruction in TCM (0x1400–0x1418) is not copied: FW89's code
is in SRAM, not TCM, and why the stock does it is not known. Other levels, for requests (fact 16):
52 MHz (CPU / 4) and 104 MHz (CPU / 2) change only the divider, as the stock S75's light idle;
208 MHz is a plain wait, as the stock EL71's. Under a cap the AHB is at 104 MHz ("The running
clock's cap"), and the divider is CPU / 2 for 52 MHz and none for 104. The 6.5 MHz level falls back to 52 MHz while
DMAC_EN_CHAN shows a running channel (the display's and the card's DMA): FW89 checks the
hardware where the stock has its veto word.

**Hardware check for the owner** (D70; the emulator models neither current nor self-refresh,
[../emu-gaps/2026-12-10-sdram-self-refresh.md](../emu-gaps/2026-12-10-sdram-self-refresh.md)):
1. Charge the phone full, take the charger off and let it rest for 15 minutes.
2. Boot the image (RAM boot from the kit, or the flashed debug image), no SIM card needed. Close
   the kit's terminal session except for the console.
3. `fw89 governor off`, then `fw89 powerd status`: note `mv=` and `percent=`. Leave the phone on
   the home screen until `screen=off` (the backlight's timeout), then untouched for **2 hours**.
4. `fw89 powerd status` again (note `mv=`, `percent=`) and `fw89 cpu-info` (with the governor
   off, `switches=0`).
5. Recharge full, rest 15 minutes, boot again, and repeat 3-4 with `fw89 governor on`.
   `fw89 cpu-info` at the end should show most of the time at `level=6.5`.
6. Compare the two drops (mV and percent over the same 2 h, from the same full charge). Doing
   "on" first one day and "off" first the next cancels the battery's own drift.

**What to expect:** with the governor on, a smaller drop. The size isn't known: there is no
current figure for a PMB8876 at 208 MHz in WFI against 6.5 MHz with SDRAM in self-refresh. A
difference below 10 mV or one percent over 2 h is within the gauge's noise; then run 4 hours.
A hang or a reset during step 5, or wrong colours or garbage on the screen when it lights again,
point at the self-refresh or the EBU switch: report the console log.

**Only on hardware:** the current saved; that SDRAM keeps its contents across self-refresh
with the EBU at 26 MHz (the emulator never forgets); the real switch times (cpu-info's
`worst_down_us`/`worst_up_us`; the emulator reports 0-1 µs); the S75 and S68 at this level from
FW89's 208 MHz (their stock switches from 104 MHz).

## SCCU sleep

The idle task's modes 3, 4 and 6 (fact 17): the oscillator and the PLL off, the CPU stopped, the
GSM timer frozen, and the SCCU counting TDMA frames on the 32 kHz crystal until the next event
that a client of the idle task has announced. The stock enters it only without the data cable.

**How it was captured (trace-sccu, 2026-12-12):** stock EL71v45, S75v40 and S68v52 on copies, the
built-in cell, no data cable, about 92 s each: `emu.py start NAME --device siemens-<board> --flash
<copy> --accessory none --trace-io SCCU,CGU,EBU,TPU,GPIO,KEYPAD,SCU,GPTU0,GPTU1 --trace-time`,
with `PMB887X_EMU=/workspace/pmb887x-emu-next/build/pmb887x-emu` (pmb887x-emu 6c57ccee4a, qemu
8d09f959fd); the TCM (0–0x3FFF) saved through the monitor (`pmemsave`) at 75 s. The EL71's TCM
0x1400–0x183F is byte-identical to Ghidra /es89/EL71's; the S75's and S68's routines were read
from their dumps. Counted with a script over the trace (SCCU writes per sleep, TDMINI, TDMOUT,
UCSLP/UCWUP times). **This emulator doesn't freeze the GSM timer during the sleep**
([../emu-gaps/2026-12-12-gsm-timer-runs-during-sccu-sleep.md](../emu-gaps/README.md#fixed-upstream)):
every sleep ends after about two frames, so the sequence and the values below are verified, the
sleep lengths only as asked, and no residency is known.

**trace-sccu2 (2026-12-19), facts 38–45:** the same, with the emulator that freezes the GSM timer
(pmb887x-emu 902ba35e62, the default of tools/emu/emu.py), 600 s each, `--trace-io
SCCU,TPU,GPIO,SCU --trace-time`, counted with the same script.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 27 | **The idle task's modes** (byte 0x81030+0x54, dispatch at A04D7FF4): 0 nothing; 1 and 4 the light idle (A04D7CF4, facts 13 and 16); **2 waits for the SCCU's reference measurement:** when A054ED6C finds it valid (SCCU_SLPCTRL REFEN and REFERR clear, SCCU_REF bit 23 set, REF.REFOUT > 0x10) mode 3 is set; when A054EDB0 finds it failed (REFERR, or REFEN clear without a valid result) a counter at +0x68 counts (an error report through A04D319C from 10) and the measurement restarts (A054ED34); then the light idle either way; **3 is the SCCU sleep** (A04D7DF4, fact 29); 5 (from 4, A04D8724 with a frame count) masks every TPU interrupt (A054EC44), serves the watchdog (A04D1BD4), lets the task sleep 21 ticks, then sleeps the given frames (at most 0x2000) through fact 31's routine (A04D7CAC) and goes to mode 4; 6 (A04D87B0, from 1, 3 or 4) runs A054E458 once after a 10-tick pause and returns to the saved mode (+0x55). init_ddps (A04D81B4) sets mode 1. | el71 | Ghidra /es89/EL71 A04D7F78–A04D8110, A04D7C90–A04D7CEC, A04D8518–A04D8800, A054ED34–A054EDF8 | from stock code |
| 28 | **Layer 1 drives the mode** through set_ddps_mode (A04D85D8; its wrappers A0985138, A098515A, A0985164 pass 1, 2, 3). With 1 (in any mode from 1 on) it restarts the reference measurement (A054ED34: SCCU_SLPCTRL &= ~SLPRST, &= ~SLPSTP, &= ~REFEN, \|= REFEN; traced 0x20/0x21 writes) and sets mode 2. Traced: layer 1 does this in **every frame** except in six stretches of 508–1912 frames (EL71, 14 161 calls in 90 s, LR A04D8674; S75 13 273, S68 10 652). The emulator's measurement takes 16 × 60 000 SCCU clocks, longer than a frame, so the sleeps come only in those stretches. | el71, s75, s68 | Ghidra A04D85D8–A04D8694, A0985138–A098516C; trace-sccu (SCCU_SLPCTRL writes at PC A054ED40 by LR) | from stock code; verified (emulated) |
| 29 | **Mode 3** (A04D7DF4, IRQ and FIQ masked by the idle task): (1) the sleep-veto word (fact 16, A04D6C5C) with bits 0x8000000A and 0xE80 ignored must be 0, else the light idle; bit 30 (0x40000000) is layer 1's: its A0985142 clears it (A04D6BCC, allowing a sleep), A098514E sets it (A04D6BA8), and every SCCU sleep sets it again on the way out (A04D7F0C), so each sleep needs layer 1's permission anew. (2) N = the smallest frame count the three clients announce (A04D7D6C, fact 30; at most 0x21D = 541; layer 1's minus 2); **N < 8: the light idle instead**. (3) TPU_SRC1 (INT1, the mid-frame interrupt) off: SRE cleared, CLRR (A054ED14). (4) One 6.5 MHz idle wait (TCM 0x1424, fact 13), then if TPU_SRC0 (INT0, the frame start) is pending it is cleared (CLRR) and the sleep goes on; if not, no sleep (A054EC1C). **So a sleep always starts right at a frame start, the frame interrupt consumed.** (5) The routine of fact 31 for N − 1 frames (thunk A07FEBEC to TCM 0x1530), result S. (6) Every client's wake callback with S + 1 (A04D7D14): the frames slept plus the consumed frame. (7) Statistics in µs at 4615 per frame (0x1207 at A04D8254). (8) TPU_SRC1 on again (A054ECF4), veto bit 30 set. | el71 | Ghidra A04D7DF4–A04D7F24, A04D7D14–A04D7DF0, A054EC1C–A054ED30, A04D6BA8–A04D6BEC; trace-sccu (TPU_SRC0 CLRR at PC A054EC38, TPU_SRC1 at A054ECF8–A054ED0C) | from stock code; verified (emulated) |
| 30 | **The three clients** (table at 0x81030, 28 bytes each: next-event function, wake callback, two counters, a name; registered by A04D8128): **0 "WADO"**, the PMIC watchdog (A04D1EE4, A04D1F20): if 450 000 µs have passed since the last toggle it toggles now (A04D1C74) and allows 476 frames (0x1DC, 2.197 s), else (2 200 000 µs − elapsed) / 4615 frames; on the wake-up it moves the last toggle's STM timestamp back by the frames × 4615 µs, so it counts the sleep as time passed **as if the STM had stood still**. **1 "NUS-Tick"**, the OS timer (A009CE44, A009CEC4): the ticks to the first OS timer minus 2 (none: no limit); on the wake-up the frames are added to the tick count and due timers expire, **so the stock's OS tick is one TDMA frame**. **2 "L1"** (A09844BE, A09841B0, Thumb; registered by A08E80FA): 459 frames (0x1CB) if the word at SDRAM 0xA8EA2F18 is set, else the frames to its next scheduled receive, from the position in the 51-multiframe (A0983A56); on the wake-up the frame number (T1, T2, T3 and the multiframe counters) is advanced by the frames. | el71 | Ghidra init_ddps A04D81B4–A04D8244 (names "WADO", "NUS-Tick" at A04D825C/A04D826C), A08E80FA–A08E8122 ("L1" at A08E815C), the functions named | from stock code |
| 31 | **The sleep routine** (TCM 0x1530 el71, 0x1554 s75, 0x1530 s68; entered with r0 = the frames to sleep, IRQ and FIQ masked; nothing in it touches SDRAM or the flash): EL71 only: D-cache cleaned and off (A07FD48C: test-and-clean until done, SCTLR.C cleared), cleaned again (A07FD524). Then: (a) drain the write buffer (A07FD154); (b) SDRAM into self-refresh (EBU_SDRMREF0 \|= SELFREN, wait SELFRENST, clear SELFREN, as fact 13); (c) CGU_CON1 &= ~0x03700003 (AHB and FPI1 on the oscillator, the FPI2 bits clear); (d) CGU_CON2 = (CON2 & ~0x300) \| 0x30001377 (DSP clock off, EBU on the AHB, CPU / 4, MS clock off); (e) SCCU_TDMINI = frames − 1; SCCU_SLPCTRL \|= SLPEN; wait while SCCU_SCCUCLKSTA.GSMCLK (bit 1) is set; (f) CGU_CON1 &= ~0x30000 (fSYS on the oscillator); (g) CGU_SRC: SRE cleared, then CLRR; (h) (EL71: hook [0x31CC] if [0x31C8+0x14]); SCCU_SCCTRL \|= UCSLP; wait while SCCUCLKSTA.CPUCLK (bit 0) is set, at most 10 000 polls (fact 33); (i) CGU_OSC &= ~0x1F1F (PLL and phase outputs off, bypassed); (j) wait for interrupt (TCM 0x1404: drain, WFI). | el71, s75, s68 | TCM dumps (el71 identical to Ghidra 0x1530–0x1804; s75 0x1554–0x17CC; s68 0x1530–0x17A8, the s75's instructions); trace-sccu | verified (emulated) |
| 32 | **Traced values** (EL71, at 104 MHz: the sleeps came after 12.76 s, fact 20): CON1 0x00220003 → 0x00020000 → 0x00000000 and back to 0x00020000 → 0x00220003; CON2 0x1000F127 → 0x3000F377 → 0x1000F127; CGU_OSC 0x00030101 → 0x00030000 → 0x00030001 (lock) → 0x00030101; SDRMREF0 0x0A19 → 0x1A19 → 0x0A19, 0x0E19 → 0x0A19; SCCU_SLPCTRL 0x20 → 0x22; CGU_SRC 0x1000 → 0 → 0x4000, then 0x3000/0x7000. The CPU's own SCCUCLKSTA polls: CPUCLK clears 92 µs (three 32 kHz periods) after UCSLP. | el71, s75, s68 | trace-sccu (first sleep at 14.801 s on the el71, PCs 0x15A8–0x1800) | verified (emulated) |
| 33 | **The way out** (from TCM 0x16FC): SCCU_SCCTRL \|= UCWUP; (EL71: hook +8); wait for CPUCLK; CGU_OSC \|= PLL_POWER_UP, wait for CGU_STAT.LOCK, \|= PLL_BYPASS_N, then the saved CGU_OSC; CGU_CON1 \|= the saved fSYS bits (0x30000); (EL71: hook +0xC); **if SCCU_WAKE_SRC is pending (the SCCU's pre-wake-up): CLRR and wait for interrupt again** (the TPU's frame interrupt when the GSM timer runs again); **if TPU_SRC0 is not pending (woken early, by a key, the RTC or another interrupt): SCCU_SLPCTRL \|= SLPSTP, wait for GSMCLK**; CON1 and CON2 back; SDRAM out of self-refresh; (EL71: D-cache invalidated and on, A07FD464); CGU_SRC SRE and CLRR; return SCCU_TDMOUT + 1. **If CPUCLK doesn't clear in 10 000 polls** the sleep is abandoned: UCWUP, wait for CPUCLK, CON1/CON2 and SDRAM back, CGU_SRC on, SLPSTP, wait for GSMCLK, return TDMOUT + 1. | el71, s75, s68 | TCM dumps 0x1600–0x1800 (el71), 0x1604–0x17CC (s75); trace-sccu | from stock code; verified (emulated) except the pre-wake-up path |
| 34 | **One-time set-up** (A054EB94, from A04D7B98, 0.27 s): SCCU_HWWAKEUP = 0x00010700 (RTC_EN, KPD_EN, SIM_EN and bit 16; the S75 0x00011700, also EXT_EN); SCCU_SPCR = 0x40 (DREN), 0xC0, 0x50; SCCU_WAIT = 0x0001003F (WAIT 0x3F, PREWUP 1: the pre-wake-up two frames before the end); SCCU_WAKE_SRC = 0x1000 (SRE), 0x5000 (CLRR). VIC line 64. SCCU_NQTZ and SCCU_REFIN are never written (reset values: NQTZ 0x97, 151 periods of 32 768 Hz per frame, 4.608 ms). The SCCU's wake-up interrupt is handled in TCM (WAKE_SRC 0x7000 at PC 0x8F4). | el71, s75, s68 | trace-sccu (el71 PCs A054EBB4–A054EC08; s75 A02332A0–A02332F4; s68 A01FFC00–A01FFC54); emulator reset values (`sccu.c`) | verified (emulated) |
| 35 | **Sleep lengths asked while camped** (TDMINI + 1, frames): el71 7–93, median 47; s75 7–93, median 43; s68 7–93, median 60; 93 (0.43 s) the most frequent on all three, just under the paging period of 102 frames (gsm-l1.md fact 18) less the wake-up margins. First sleep at 14.80 s (el71), 23.20 s (s75), 16.56 s (s68); 260, 274 and 191 sleeps in the 77, 69 and 75 s after it. | el71, s75, s68 | trace-sccu | verified (emulated) |
| 36 | **Residency: unknown.** The sleeps asked add up to 79 % (el71), 88 % (s75) and 68 % (s68) of the time after the first sleep, but in this emulator each ends after about two frames (9.2 ms) and the stock resynchronises to the cell every 13–17 s, with no sleep meanwhile: the oscillator was off for 2.6 %, 2.7 % and 1.9 %. Neither number is the phone's. | el71, s75, s68 | trace-sccu; the emu gap | emulated only |
| 37 | **The PMIC watchdog across a sleep:** the stock serves it right before a sleep if 450 ms have passed, and no sleep is longer than its next due toggle (fact 30, client 0), so no toggle is ever late and none comes sooner than 450 ms; at most 476 frames (2.197 s) pass without a toggle. Traced PM_WADOG gaps stay at 2.20 s at most (el71, s75, s68). | el71, s75, s68 | facts 30, 29; trace-sccu (GPIO DSPOUT1 writes) | from stock code; verified (emulated) |
| 38 | **Re-check with the GSM timer frozen** (trace-sccu2, below; 600 s each): the stock sleeps 1077 times (el71), 1317 (s75), 1375 (s68); TDMINI + 1 asked median 95 frames, 7–96; TDMOUT + 1 equal to it, with the pre-wake-up, in 1075 of 1077 (el71), 1316 of 1317 (s75) and 1373 of 1375 (s68). Each cycle: UCSLP → UCWUP median 430.1 ms (93 frames, the pre-wake-up two frames before the end), then awake until the next paging block: one sleep per 102-frame paging period (BS_PA_MFRMS 2, the emulator's cell). **Residency** (oscillator off, from the first sleep): 75.4 % (el71; two awake stretches of 35 s and 67 s, from 20.5 s and 138 s), 88.3 % (s75), 90.8 % (s68). Supersedes facts 35 and 36. | el71, s75, s68 | trace-sccu2 | verified (emulated) |
| 39 | **The frames after a wake-up** (TPU programs per frame, the first frame interrupt after the sleep = W): W runs the idle program (0x4001), W + 1 the RF initialisation (0x400A), W + 2 the receive of the own paging block. The stock received one burst of each paging block in the trace and monitored the neighbour group at every other wake-up. | el71, s75, s68 | trace-sccu2 (TPU) | verified (emulated); one burst: the DSP decoded the block from it (gsm-l1-dsp.md fact 61) |
| 40 | **A wake-up before the end** (a key): the CPU clock comes back, TPU_SRC0 isn't pending, and the routine sets SLPSTP at TCM 0x17AC (el71), 0x176C (s75), 0x1748 (s68), then waits for GSMCLK. Every sleep (full or early) gives the next frame interrupt TDMOUT + 2 frames after the consumed one. | el71, s75, s68 | trace-sccu2 (SCCU_SLPCTRL writes by PC; a key pressed during a sleep) | verified (emulated) |
| 41 | **The reference measurement, with the cell held:** layer 1 restarts it (fact 28) in every frame only while it searches and synchronises (el71 1.59–6.48 s, SCCU_SLPCTRL writes at A054ED40, A054ED4C, A054ED58, A054ED64 from LR A04D8674); afterwards the idle task reads SCCU_REF once (el71 8.53 s: 0x008005E0, REFPOS 0x80, REFOUT 0x5E0), finds it valid (fact 27) and sleeps from then on. Fact 28's "every frame" was the cell lost every 15 s. Its clock: SCU_CLC (below) with RMC 2; the emulator's calibration expects 13 MHz, REFPOS 128. | el71 (s75, s68 the same counts) | trace-sccu2 (SCCU) | verified (emulated) |
| 42 | **The one-time set-up's order** (corrects fact 34): **SCU_CLC = 0x200** (the SCCU's module clock, RMC 2) at A054EBA0 (el71, LR A04D7C64, 0.27 s; s75 A023328C, LR A01CFA14, 0.188 s; s68 A01FFBEC, LR A0193C50, 0.268 s); then SCCU_SLPCTRL = 0x20 (**HWACTDI**) A054EBAC; HWWAKEUP 0x00010700 A054EBB4; SPCR 0x40 A054EBBC; WAIT 0x0001003F A054EBC4; SPCR 0xC0 A054EB80, 0x50 A054EB8C; WAKE_SRC 0x1000 A054EBFC, 0x5000 A054EC08. Without SCU_CLC the measurement never completes (REFERR); without HWACTDI the sleep starts only at the frame's end (fact 43). | el71; s75, s68 (SCU_CLC; the rest not re-checked) | trace-sccu2 (SCU, SCCU writes by PC) | verified (emulated) |
| 43 | **HWACTDI and one sleep, traced** (el71, the first): TDMINI 0x15; SLPEN at 14.28898 s and GSMCLK clear 84 µs later (14.28906), not at the frame's end; UCSLP 14.28907; UCWUP 14.38223 (the pre-wake-up); CPUCLK back 14.38931; SCCU_WAKE_SRC pending: CLRR and WFI; TPU_SRC0 at 14.39513; TDMOUT 0x15. **The GSM timer stands still for TDMOUT + 1 frames:** the air moved on by them plus the frame in progress. Without HWACTDI the emulator stopped the GSM clock at the frame's end and raised INT0 at the sleep's start, so the frame interrupt was pending through the sleep and the way out ran without the GSM clock. | el71 | trace-sccu2; FW89's first try (hal/src/sccu) | verified (emulated) |
| 44 | **The STM across the sleep, in the emulator:** it doesn't count while the oscillator is off: FW89 measured 82.4 s missing from the STM of 83.7 s asleep (el71, the real time from the GSM timer's frames and counter, fact 43). The stock assumes the same (fact 30, the watchdog client). **On the phone: not known** (the task file's hardware test); FW89 adds only the difference it measures, so it is right either way (hal/stm.h). | el71, s75, s68 | FW89 `fw89 sleep` (stm_lost_ms); fact 30 | emulated; hardware open |
| 45 | **The PMIC watchdog over 600 s of sleeps:** PM_WADOG gaps 2.210 s (el71) and 2.202 s (s75, s68) at most. The emulator's PMIC turns the phone off after 2954 ms without a toggle or a toggle sooner than 372 ms after the last (pmb887x-emu `hw/pmic/d1094xx`); the stock stays inside. | el71, s75, s68 | trace-sccu2 (GPIO DSPOUT1) | verified (emulated) |
| 46 | **The timing across sleeps drifts, and the stock corrects it.** In the emulator a sleep lasts TDMOUT + 1 frames of NQTZ/32 768 Hz + REFOUT/(16 × 13 MHz) each (pmb887x-emu `sccu.c`), with REF 0x5E0 4 615 385.065 ns, 0.45 ns longer than the GSM frame, so the phone's frame grid falls behind the cell's by about 43 ns per 95-frame sleep (on a phone the 32 kHz crystal's error adds far more). The stock shortens one frame now and then while camped: TPU_CORRECTION = 0x270D (the length less one: 9998 ticks, two short) at 63.6, 74.0, 83.9, 93.7, 103.6 s (el71), written by A098489C (the frame commit: OVERFLOW plus the adjustment accumulated at SRAM 0x315A), the adjustment added by A0984810 (28 callers); camped and sleeping, the one caller is FUN_a0a78b9c (fact 47). Without the correction FW89 lost every own paging block to a bad CRC after about 840 sleeps (≈ 36 µs, 10 bits; el71, from the 7th minute). | el71 | trace-sccu3 (TPU writes by PC, 110 s); Ghidra /EL71 A098489C, A0984810 (read only); FW89 `fw89 sleep` (crc_bad) | verified (emulated) |
| 47 | **Asleep, the stock corrects the frame timing once per paging period, from the one block it reads, by the downlink timing tracking of gsm-l1.md fact 26; nothing specific to the 32 kHz clock.** gdb at A0984810 over 240 s of the stock camped and sleeping (el71, no accessory, BS_PA_MFRMS 2): 454 calls (one per 0.47 s paging period), every one from A0A78BD2 in FUN_a0a78b9c (LR A0A78BD7), 440 with 0 and 14 with −2; no other of its 28 callers ran. FUN_a0a78b74 ran once before each (from A0A6F42E, LR A0A6F4CF, the idle block handler of job types 1 and 4; the update from A0A6F530): one sample per update, quality 811, the timing word 0 or −2. So the drift a sleep leaves (fact 46) is measured by the DSP's timing of the next paging block and put whole on the frame after the update; the 32 kHz clock's own error is only the reference measurement's to correct (facts 28, 41). **FW89** (siegsm 2ebb408): the tracker of fact 26 counts its 51 × BS_PA_MFRMS frames at the camped mid-frame interrupts, and a sleep skips all but about 7 of them, so the update came about every 15 paging periods: `gsm_l1_slept()` now adds the slept frames to that count and to the AFC loop's (D137), one update per paging period as the stock. | el71 | gdb on the stock (break A0984810, A0A78B74, A0A78B9C); Ghidra /EL71 (read only) | verified (emulated) |
| 48 | **No sleep with a UART accessory.** The stock EL71 in the emulator, camped, `--trace-io SCCU,GPIO`, 160 s each: data cable, USB cable and boot box 0 sleeps (no UCSLP), no accessory 191. Which bit of its sleep-veto word the accessory sets is not traced; the behaviour is what FW89 follows (`accessory_uart_peer()`, CPU_SLEEP_VETO_CABLE). | el71 | emulator runs 2026-12-19 (`--accessory data-cable`, `usb-cable`, `boot-box`, `none`) | verified (emulated) |
| 49 | **Modes 4 and 5 are command-driven.** At initialization (second argument 0), A04AF6A8 calls init_ddps then selects mode 4 through A04D8518 when the third argument masked by 0x7F is 0x16. Otherwise it calls A04D8C48. A04D8C7C handles a four-byte request, passing byte 1 and bytes 2–3 (little endian) to A04D8724. Only byte 1 = 1 in mode 4 stores that frame count at +0x60 and selects mode 5. The caller supplies the count, with the sleep limit in fact 27. There is no fixed GSM-off interval here. | el71 | Ghidra /es89/EL71 xrefs A04D8518, A04D8724, A04D8C7C, EL71v45 A04AF6A8–A04AF6F0, A04D8518–A04D8534, A04D8778–A04D8798, A04D8C48–A04D8CC4 | from stock code |
| 50 | **RTC wake with GSM off.** RTC_EN lets the hardware wake signal restart the clock. WFI also needs the RTC interrupt (VIC 46, RTC_SRC at F47000F0, SRE and CLRR). S68, no accessory, screen off: with only RTC_EN the alarm latched ALARMIR and the sleep ran its full count. With the interrupt enabled, TDMINI 0xD4 at 16.322 s, UCWUP at 17.001, SLPSTP at 17.008, TDMOUT 0x94 and RTC_SRC acknowledged at 17.010: 149 of 213 frames. To repeat on a disposable emulator instance, trace SCCU,TPU,RTC,GPIO, pause the CPU, open SCU_RTCIF (0xAA), save RTC_ALARM and ISNC, set ALARM to CNT + 3 and ISNC to ALARMIE (0x400), close RTCIF and resume. Restore the saved registers after the alarm. FW89 leaves the retained ALARM marker alone. | s68 | bsp pmb8876_regs.h, pmb887x-emu-latest RTC and SCCU traces, 2026-12-20 | verified (emulated) |

**What isn't known:** bit 16 of SCCU_HWWAKEUP (the emulator calls it ICU_EN) and bits 4 and 7 of
SCCU_SPCR; why the EL71 turns the D-cache off around the sleep and the S75 and S68 don't; whether
the STM stops during the sleep on a phone (fact 44; FW89 is right either way); what the word at
0xA8EA2F18 is (layer 1's 459-frame limit); how long the real reference measurement takes; why
whether the S75's and S68's stocks
correct the timing the same way (fact 47 is the EL71's).

## The running clock's cap

Settings > Processor (D65) caps the running clock at 104 or 52 MHz (`fw89 cpu max 104|52|208`
on the console). `hal_clock_run()` (hal/src/boot/clock.c), IRQ and FIQ masked:

- **104 MHz** is the stock S75's and S68's running state, reached with the stock EL71's switch
  (fact 23), step for step, from SRAM: AHB_CLKSEL = PLL, the SCU_EBUCLC2 handshake released,
  CON2 = (CON2 & ~0x1370) | 0x70 (the EBU on the AHB, 104 MHz), PHASE2 powered down
  (CGU_OSC &= ~0x404), then fact 26's two SCU_EBUCLC1 handshakes. CON1 = 0x00220002 and
  CGU_OSC = 0x00030101, the stock S75's values (fact 6). CON2 = 0x20002073: the S75's
  0x2000E073 except CLK48M, which FW89 keeps for USB (Sequence, step 8).
- **52 MHz** is the EL71's own 52 MHz state (fact 25) on that: the AHB stays at 104 MHz and
  CGU_CON2.CPU_DIV_EN with CPU_DIV 1 halves the CPU (CON2 = 0x20003173). The stock enters it
  with the EBU on the PLL; FW89 keeps it on the AHB, the same 104 MHz, so a change between 104
  and 52 writes the divider alone, as the stock S75's light idle does (fact 16).
- **208 MHz** again is fact 24: PHASE2 powered (one STM tick's wait if it was off), CON2's
  EBU_CLKSEL = PLL with the stock's 0x120, the SCU_EBUCLC2 handshake, AHB_CLKSEL = PHASE2.

None of it touches CON1's fSYS and FPI1 fields or CON3: fSYS, FPI1 and AHB_PER stay at PLL / 2 =
52 MHz, FPI2 on the oscillator (the STM, the tick, `up_udelay()` and `hal_udelay()`), so no baud
rate, MMC clock, SIM clock or timer changes. In FW89's trace at the cap (EL71 debug,
`--trace-io CGU,SCU,EBU`) CON1 takes only 0x00420002 (208), 0x00220002 (104) and 0x00020002 (the
6.5 MHz idle) after the boot, and CON3 isn't written. `hal_clock_wait()` restores CON1 and CON2 as
it read them, so every idle wait returns to the capped state; its 104 and 52 MHz levels are the
divider on the current AHB (`ahb_mhz / level`, never below the cap's own divider). The idle
switch is the same at every cap (fact 13's 0x1370 form). No self-refresh is used around the
running switch, as in the stock's (fact 23).

**Every user of the clock:** `cpu-info` and `cpu: max=` show the cap, the running level and the
real clocks (`cpu-info: clock cap=104 run=104 cpu_mhz=104 ahb_mhz=104 fpi1_mhz=52`), from the CGU
registers (`hal_clock_ahb_hz()`, the divider); `fw89 power audit` prints the same lines, and
cpu_stats carries the cap for the Processor widget. The DSP's and the W2182's CGU_CON2 writers
change other fields (the DSP and CLK32 enables); the W2182's now masks interrupts as
`hal_clock_ms_pll()` and the DSP's do, so a cap change can't be lost to a preempted
read-modify-write.

**The SIM at a low clock** (D70): before, the card's T=0 bytes were polled with interrupts on, one
every 118 µs (32 clocks per ETU, 12 ETU per byte), and with the old 52 MHz cap (the CPU divider
/ 4 on the 208 MHz AHB) all of 8 boots reset the card, one fatally. Now hal/src/sim takes every
byte in the module's OK interrupt into a ring (the stock's IMSC = ERR | OK, gsm-l1-calibration.md
facts 12 and 15), and platform/sim asks the governor for 104 MHz around each ATR and APDU
(`CPU_CLIENT_SIM`, the only request that lifts the running clock and not only the waits;
`cpu-info: request ... sim=104` during an exchange). The emulator's card waits for RXB to be read,
so it can't show an overrun either way ([../emu-gaps/2026-12-11-sim-card-waits-for-rxb.md](../emu-gaps/2026-12-11-sim-card-waits-for-rxb.md)).

**Verified in the emulator** (2026-12-11, debug images, the built-in cell):

| Check | EL71 | S75 | S68 |
|---|---|---|---|
| 8 boots at once, cap 104: SIM up once, IMSI, registered with the number | 8 of 8 | 8 of 8 | 8 of 8 |
| the same at cap 52 | 8 of 8 | 8 of 8 | 8 of 8 |
| `telephony.py --both` at 104 (registration, GPRS, a call, GPRS again) | pass | pass | pass |
| the same at 52 | fails GPRS after the call | fails GPRS after the call | fails GPRS after the call |
| the same at 208 (the baseline) | pass | pass | not run |
| HAL clock and sim suites | pass | pass | pass |
| `test/emu/cpu_test.py` (default cap) | pass | not run | pass |

At 52 MHz GPRS works before the call but takes twice as long (TCP connect about 4 s against 2 s
at 104 and 208); after the call no page loads (on the EL71 the stack makes no packet access; on
the S75 "PDCH channel establishment failed", then T3190). Not investigated further: GPRS after a
call is not proven at 52 MHz. The 8 boots at 52 MHz were also clean with the interrupt-driven
receive alone (the lift disabled) and with neither (the polled receive, no lift): the stock's
52 MHz state (AHB 104) left the polled receive enough time where the old cap (AHB 208, CPU / 4)
did not.

**What the cap costs** in the emulator's own time (qemu advances one CPU period per
instruction), EL71 debug, `fw89 decode FILE --time` of the sample music (assets/samples), the
share of the sample's length:

| Decoder (sample) | 208 MHz | 104 MHz | 52 MHz |
|---|---|---|---|
| pvmp3 (01-morning-waltz.mp3) | 9.7 % | 19.6-19.9 % | 40.4 % |
| pvaac (02-sunrise-parade.m4a) | 11.2 % | 22.6-22.8 % | 57.2 % |
| tremor (06-blue-hour.ogg) | 13.0 % | 32.0-32.2 % | 51.7 % |
| opencore-amrnb (05-night-bells.amr) | 4.6 % | 7.7-7.8 % | 15.1 % |
| flac-dsp (03-spring-sea.flac) | 4.8 % | 5.4-6.5 % | 7.6 % |

flac-dsp's DSP part does not slow with the ARM. Why tremor at 104 MHz takes 2.5 times its
208 MHz time (twice in a row) where the others take 2 is not known. A minimized tick MIDlet
(`test/emu/java_hidden_test.py` with the cap at 104) keeps time on the S75 (20 ticks in
2200-2260 ms) and not on the EL71 (4050-4600 ms: its debug VM needs about 80 % of 208 MHz, D70).

**Hardware check for the owner (the S68's undervoltage, D45):** the owner's S68 switched off with
the PMIC's REG1 undervoltage under load (pmic.md fact 22, `fw89 power audit`). To test whether
the 104 MHz state avoids it: Settings > Processor > 104 MHz (it is saved and applied at the next
boot too), then `fw89 power audit` or `fw89 cpu-info`, which must show
`cpu-info: clock cap=104 run=104 cpu_mhz=104 ahb_mhz=104 fpi1_mhz=52` (and `cpu: max=104`); then
the load that switched it off (the MIDlet run). With the cap at 52 the lines read `cap=52 run=52
cpu_mhz=52 ahb_mhz=104`, and `run=104` while the SIM is being read. A hang or garbage on the
screen right after the change in Settings points at the switch (fact 23); report the console
log.

## Video and the clock

While a video plays, the engine (services/video) holds `CPU_CLIENT_VIDEO` (`cpu-info`'s
`video=208`): the idle thread's waits stay at the running clock, so a frame's decode never
starts with a switch up. Like Java's it is a floor for the waits only and never lifts the clock
above the user's cap (52 or 104 MHz in Settings, Processor); it is dropped at pause, the end
and close. Decoding keeps the CPU busy anyway, so it matters only between frames.

## Java and the clock

`cpu-info`'s `java=52` is javad's floor for the **idle waits** (D70), not the speed Java runs
at: `hal_clock_wait()` restores CGU_CON1 and CON2 before the interrupt is taken, so every
instruction outside a wait runs at the running clock (`running … mhz=208`). The owner's log
with Chess Master (`level=52 … ms=2003`, `running ms=18328 pct=10`) is 2 s of waits at 52 MHz
and 18 s of work at 208 MHz since boot. In the emulator JBenchmark 1.0.3 on the S75 is "running"
97-98 % of the time with 2 % of waits (about 600, 1 µs down and up each) and scores 1746 with
the governor on and 1769 with it off (1760 in a third run): the same within noise. (The
emulator runs the same instructions per second at every clock, so it can't show a clock's
effect; cpu-info shows there is none to show.) A higher Java floor would make only those waits
cost more current. The stock S68 holds no floor at all for Java (fact 22). FW89 holds it only
while the run is shown: minimized, `java=-` and the waits go to 6.5 MHz (tick.jar in the
emulator: EL71 20 % of the time at 52 MHz shown, 22-23 % at 6.5 MHz minimized; S75 and S68
71 % and 74 %; its 100 ms thread kept time, 2130-2200 ms per 20 ticks against 2200-2340
shown; `test/emu/java_hidden_test.py`).

**D65 on the S68, for the owner.** The stock S68 never selects 208 MHz, neither in boot and
idle (fact 21) nor for a MIDlet (fact 22); the S75 neither (fact 10); only the EL71 does
(fact 20). FW89 runs the S68 at 208 MHz all the time (D65). The owner's S68 switched itself
off during a Java game with TURNOFF_REASON "undervoltage REG1" ([pmic.md](pmic.md) facts
22-23). REG1 (2.9 V) does not feed the CPU core, which is on the step-down's 1.5 V
([board-s68.md](board-s68.md) fact 84); it feeds the display and the SIM and MMC pads. A link
through the battery is possible (a faster core draws more battery current, and REG1 is a
regulator from the battery that drops out when the battery sags) but is not shown. A check
would need an S68 image whose `hal_boot_early()` stops at 104 MHz (not made: D65 stands until
the owner decides): the same Java game played as long as the 208 MHz run lasted; a REG1
turn-off at 104 MHz would clear the clock, none would point at it. D65's S68 entry is the
owner's to reconsider.

## Compared with the bsp (flasher89, validated on hardware)

| Point | Stock firmware | bsp `loaders/flasher89/src/clocks.c` |
|---|---|---|
| PLL | NDIV 3, MDIV 0, lock wait | same (lines 9–10, 92–101) |
| Starting point | runs from the handover state (all on OSC) | first forces everything back to OSC (lines 22–86), because it can start with the PLL in use |
| EBU source at 104 MHz | AHB (CON2 = 0x70), handshake on SCU_EBUCLC**1** | PLL (CON2 EBU_CLKSEL = 0x20), handshake on SCU_EBUCLC**2** bit 0 / ready bit 4 (lines 138–140) |
| SDRAM during the EBU switch | not yet initialised, nothing to protect | SDRAM self-refresh entry before and exit after the switch (lines 135–142), because SDRAM is in use |
| FPI2 | stays on OSC (26 MHz) | PLL (52 MHz), STM divider RMC+RMC2 (line 147) |
| CLK48M | off | PHASE4 96 MHz / 2 = 48 MHz (lines 103–111) |
| 208 MHz | EL71 only, later in boot | right away on the PMB8876 (lines 177–178) |
| Where it runs | NOR for the CGU switch; SRAM for EBU timings | SRAM (`__SRAM`) for all EBU-affecting steps |

## Open questions

- Whether the EBU clock switch from 26 to 104 MHz is safe from NOR with *any* flash timing, or
  only with the bootcore's CS0 values: the stock does it from NOR. The hardware reset value of
  BUSAP0 isn't known ([boot-handover.md](boot-handover.md) fact 19). FW89 follows the
  architecture and does it from SRAM.
- The meaning of the SCU_EBUCLC1/EBUCLC2 bits beyond "bit 0 requests, bit 4 is ready". Both work
  (stock, bsp); the difference between them is unknown.
- Which stock drivers set which bits of the sleep-veto word (fact 16) besides layer 1's bit 30
  (fact 29). The SCCU sleep's own open points are under "SCCU sleep"; FW89's version
  ([T4.3c](../tasks/T4.3c-sccu-deep-sleep.md), D86) waits for the emulator to freeze the GSM
  timer during the sleep.
- Why the stock's wait instruction is reached through a jump to TCM 0x1400 (fact 13's step 5).
- Whether the S75 hardware runs reliably at 208 MHz. Its stock firmware never uses it; the owner
  says it does, and FW89 runs it there (D65).
