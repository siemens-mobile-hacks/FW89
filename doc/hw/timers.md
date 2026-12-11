# Timers: the system tick (GPTU0) and the clock source (STM)

## Summary

**STM cannot raise an interrupt.** It is a free-running 56-bit counter (1 MHz after
hal_boot_early()) with no compare register, no service request and no VIC line. FW89 uses it as
the clock source (hal_time_us(), delays) and takes the periodic tick interrupt from **GPTU0 timer
T2A**, which reloads itself on overflow and raises GPTU0 service request 6 (VIC 93).

**On the owner's EL71 the tick ran four times fast** (fact 9): FW89 had assumed GPTU0 counts
26 MHz, which the emulator models and the stock firmware's own GPTU1 constants also assume, but
the hardware reload period was a quarter of that. Why is open: either GPTU0 counts 104 MHz there,
or the 32-bit reload restores only 16 bits. Since H1 the tick doesn't depend on either (fact 11):
it measures GPTU0 against STM at start, and NuttX's ticks follow STM, any number per interrupt.
STM itself was right on hardware (fact 10), and so were hal_udelay(), hal_time_us() and the PMIC
watchdog, which all count STM.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | STM registers: CLC 0x00, ID 0x08, TIM0–TIM6 0x10–0x28, CAP 0x2C; nothing else. TIM0 is counter bits 31:0, TIM6 bits 55:32; CAP latches the upper bits when TIM0 is read. | el71, s75 | bsp `lib/gen/pmb8875_regs.h:3988-4011`, `unit/stm/test.c` | verified (emulator) |
| 2 | **No STM interrupt:** no compare or SRC register in the bsp's register map, no STM line in the VIC source list, no IRQ output in the emulator's model; the stock EL71 only writes STM_CLC (cgu_initialize_early, A0017778) and reads TIM0 with CAP (stm_get_time @ 0008A010, FUN_a12dfe74 @ A12DFE74). | el71, s75 | bsp headers; emulator `qemu/hw/arm/pmb887x/stm.c`, `board.c:218`; Ghidra /es89/EL71 xrefs to 0xF4B00000 | from stock code; inference for "none exists" |
| 3 | STM at 1 MHz: see [clocks.md](clocks.md) fact 7. The 56-bit µs count wraps after about 2,284 years; reading TIM6, TIM0, TIM6 again until the two TIM6 reads agree gives a consistent 64-bit value without CAP. | el71, s75 | `hal/src/stm/stm.c` (hal_stm_us64) | verified (emulator) |
| 4 | GPTU0 runs on the 26 MHz FPI2 clock with GPTU_CLC RMC = 1, in the emulator (the model clocks GPTU0, GPTU1 and STM from FPI2). On hardware see fact 9. | el71, s75 | [clocks.md](clocks.md) fact 6; tick rate below; pmb887x-emu `qemu/hw/arm/pmb887x/gen/cpu_modules.c:576-578` | verified (emulator) |
| 5 | Periodic tick: T2A counts up from T2RC0 and, with T2RCCON.T2AMRC0 = 6, reloads from T2RC0 on overflow; SRSEL.SSR6 = OUV_T2A routes the overflow to GPTU0 SRC6 (VIC 93). The handler clears the request with SRC6 = CLRR \| SRE. Reload = 2³² − 260000 gives 10 ms; `/proc/uptime` then matched wall-clock time to 0.01% over 60 s on both phones. | el71, s75 | bsp `unit/gptu/interrupts.c:93-125`; `test/emu/nuttx_nsh.py --uptime 60`, [../tasks/T2.1-nuttx-port.assets/](../tasks/T2.1-nuttx-port.assets/) | verified (emulator) |
| 6 | **The stock firmware doesn't use GPTU0** (it configures it once and disables it, fact 12). The boot ROM does (CLC 0x100, T0 as a 120 ms timeout, then CLC = DISR); the stock OS then uses **GPTU1**: CLC 0x00000134 (RMC 1) at 0.136 s on the EL71 (PC A00A355C) and 0.133 s on the S75 (PC A00A8CA4), after the switch to 104 MHz at 0.121 s ([clocks.md](clocks.md) fact 4). T2CON = 0x104: T2A counts **down**, one-shot; each use writes T2 whole and starts it: 2,600,000, 520,000, 260,000 and 2,600 counts, which are 100, 20, 10 and 0.1 ms at 26 MHz. T0 is concatenated to 32 bits with reload 0xFFFF9A70 (26,000 counts, 1 ms at 26 MHz) and drives output SO0. The stock never uses T2's reload on overflow. | el71, s75 | trace-el71 and trace-s75 with `--trace-io GPTU0,GPTU1,STM,CGU --trace-time`, 0–40 s | verified (emulator); the constants are the stock's |
| 7 | The stock's GPTU1 constants stay the same while the stock moves AHB between the PLL and the oscillator when idle ([clocks.md](clocks.md) fact 11), so the stock's GPTU clock doesn't follow AHB; with FPI2 on the oscillator (CGU_CON1 = 0x00220002 in the stock and in FW89) it is 26 MHz. | el71, s75 | fact 6; clocks.md facts 6 and 11 | inference |
| 8 | The bsp's hardware tests measure GPTU0 and GPTU1 against the RTC: the oscillator rate with the PLL running and fSYS on the PLL, and FPI2 / 16 with FPI2 on the PLL. In all of them AHB stays on the oscillator (`cgu_pll_enable()` clears AHB_CLKSEL), so GPTU at AHB = 104 MHz was never measured. The bsp's T2A repeated-interrupt test stops at its third interrupt and doesn't measure the period, so the 32-bit reload on overflow is unmeasured too. | PMB8876 | bsp `unit/gptu/clock.c`, `unit/cgu/clock.c:26-35`, `unit/gptu/interrupts.c:93-127` | verified (bsp, hardware) for what is measured |
| 9 | **Hardware, owner's EL71 (payload 7cc0fbd, 1625000 baud):** `fw89 time` about a minute apart: CLOCK_REALTIME +247 s, RTC +62 s. With whole-second readings the ratio is 3.90–4.07. Two explanations fit: GPTU0 counting 104 MHz (ratio 4.00), or the reload restoring only T2A's 16 bits (0x0860 → 63,392 counts, ratio 4.10, which fits only if about 1 % of the ticks were lost to masked interrupts). The stock's one-shot use (fact 6) would hide the second. Open; the next run tells (fact 11). Until H1 everything counted in NuttX ticks ran about four times fast on hardware: CLOCK_REALTIME and CLOCK_MONOTONIC, sleep() and usleep(), hal_msleep() (nxsig_usleep), semaphore and message timeouts. Examples: audiod's decode_us (13.15 s for 8 s of audio, so about 3.3 s real); mediad's 3 s answer timeout; the 110 ms panel settle before the JBT6K71 id read (about 28 ms); the S75's 44.46 s decode_us for 24.7 s of audio. | el71 (s75 by the same stats) | the coordinator's report of the owner's run; [el71-hardware-run-1.md](el71-hardware-run-1.md) run 4; [s75-hardware-run-1.md](s75-hardware-run-1.md) run 7 | verified (hardware) for the ratio; the explanations are open |
| 10 | STM counts 1 MHz on hardware with AHB at 104 MHz: the bsp's AHB test measures a 104 MHz AHB with an ITCM loop timed by STM_TIM0 and expects 104,000 kHz ± 2 %, which holds only if STM keeps its FPI2 clock; the stock firmware's timestamps are STM_TIM0 µs with the same STM_CLC = 0x001A1A14 FW89 writes. So hal_udelay(), hal_time_us() and the PMIC watchdog (toggle every 1 s, lease) were right on the owner's runs. | PMB8876 | bsp `unit/cgu/ahb.c:45-96`; [clocks.md](clocks.md) fact 7; `hal/src/boot/wdt.c` | inference from a bsp hardware test and the stock |
| 11 | **FW89's tick since H1:** at start GPTU0 T2 counts freely for 2,000 µs of STM, the reload is taken from that measurement (plausible: 1–208 MHz, else CONFIG_PMB887X_GPTU_HZ with an error line), and the handler calls the scheduler once per 10 ms of STM that has passed, whatever the interrupt period. It logs `tick: GPTU0 <hz> Hz against the STM` at start and `tick: 100 ticks in <n> GPTU0 interrupts` at 1 s, while the boot still prints (a later line would be unrequested console output). On hardware these tell fact 9's two explanations apart: 104,000,000 Hz with about 100 interrupts means the 104 MHz clock; 26,000,000 Hz with about 410 interrupts means the 16-bit reload. Emulator: 26,000,500 Hz and 100 interrupts on both phones, and `fw89 time` advances with the RTC (`test/emu/ramboot_test.py`). | el71, s75 | `os/nuttx/arch/pmb887x/pmb887x_timer.c`, `tick_math.h`; `test/host/arch/test_tick.c` (both explanations simulated) | verified (emulator, host) |
| 12 | **The stock configures GPTU0 once and leaves it disabled** with its settings in place: at 0.136 s (EL71 PC A04D77D0–A04D7840) CLC = 0x136, T2CON = 0x01048104, T2AIS = 0x60 (T2A start from input 6), T2BIS = T2ES = T2RCCON = 0, OSEL = 0x05000004, OUT cleared, every SRC 0, SRSEL = 0x70, then CLC = 0x135 (DISR). At the memory-card hand-over (EL71, 7.2 s) GPTU0 reads CLC 0x137, T2CON 0x11049104, T2AIS 0x60, OSEL 0x05000004, SRSEL 0x70; after a cable RAM boot everything but CLC (3) is 0. FW89's tick start clears T2AIS, T2BIS and T2ES as well as T2CON and T2RCCON (sequence step 2). | el71 | card boot with `--trace-io GPTU0` (FW89-hw EL71 card-boot `.vkp` and patch 10541 on EL71v45, halting payload; 2026-12-11); register dump at 0xB0000100, card boot against boot.sh | verified (emulator) |
| 13 | FW89 waits for the STM's first step at most 1,000,000 reads of STM_TIM0. If it doesn't step, the tick start logs `tick: the STM doesn't count (STM_CLC …, CGU_CON1 …)` and goes on with CONFIG_PMB887X_GPTU_HZ, instead of hanging silently between the banner and the `tick:` line (the EL71 card boot of 2026-12-11 stopped there). | el71, s75 | `pmb887x_timer.c` (`measure_gptu_hz`) | design |

## Sequence

Tick start (`os/nuttx/arch/pmb887x/pmb887x_timer.c`):

1. GPTU_CLC = 1 << RMC_SHIFT.
2. Measure: T2 stopped, T2CON = T2RCCON = T2AIS = T2BIS = T2ES = 0, T2 = 0, T012RUN = T2ASETR;
   wait for an STM step (bounded, fact 13), read T2, wait 2,000 µs of STM, read T2 again;
   Hz = counts × 10⁶ / µs.
3. T012RUN = T2ACLRR | T2BCLRR, then T012RUN = 0.
4. T2CON = 0; T2RCCON = 6 << T2AMRC0_SHIFT.
5. T2RC0 = T2 = 2³² − Hz × 10 ms.
6. SRSEL = SSR6_OUV_T2A; SRC6 = CLRR | SRE.
7. VIC_CON(93) = priority; the first tick is due 10 ms of STM from now; T012RUN = T2ASETR.

## Open questions

- Whether STM can be read without the CAP latch on hardware the way fact 3 does: the emulator
  and the bsp's test agree, no hardware read yet.
- Fact 9's cause: GPTU0 at 104 MHz, or a 16-bit reload. The two `tick:` lines of the next
  hardware run answer it. If it is the clock, which CGU output GPTU0 really follows at
  AHB = 104 MHz while the stock's GPTU1 constants assume 26 MHz.
