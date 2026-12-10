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
- Step 8: keep CLK48M as the USB driver needs it.
- Step 11: the stock disables the DMA clock here. FW89 uses DMA for the display, so it leaves the
  clock on (CGU_CON3 bit 28 clear).
- Move to 208 MHz only after SDRAM works, using fact 8's order (EBU to the PLL first), and only on
  the EL71 until the S75 is verified.

**FW89 at 208 MHz (D65), `hal_boot_clock_208()`:** after the EBU sequence, on both phones: SDRAM
self-refresh entry, CGU_CON2.EBU_CLKSEL = PLL, SCU_EBUCLC2 bit 0 and wait for bit 4 (the bsp's
handshake), self-refresh exit, CGU_OSC |= PHASE2 power-up and bypass-off, CGU_CON1.AHB_CLKSEL =
PHASE2. End state: CGU_OSC = 0x00030505, CON1 = 0x00420002, CON2 = 0x00002020; CPU = AHB =
208 MHz, EBU 104 MHz, fSYS = FPI1 = AHB_PER = 52 MHz.

**FW89 (T1.3), `hal/src/boot/clock.c`:** steps 1–7, 9, 10 and 12 with the values above, from SRAM,
followed directly by the EBU sequence ([ebu-sdram.md](ebu-sdram.md)). Without step 8, CLK48M stays
on its handover source (the oscillator, CGU_CON2 = 0x00002070 at the end); without step 11 the DMA
clock stays on (CGU_CON3 = 0x00000302). STM_CLC (step 14) is written earlier, before the PMIC
watchdog is taken over, because the watchdog service needs a timestamp; FPI2 stays on the
oscillator, so the STM runs at 1 MHz either way. USART0 is reprogrammed for 115200 baud at
FPI1 = 52 MHz (BG 27, FDV 508) before the first output.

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
- Whether the S75 hardware runs reliably at 208 MHz. Its stock firmware never uses it; the owner
  says it does, and FW89 runs it there (D65).
