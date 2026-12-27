# Timers: the system tick (GPTU0) and the clock source (STM)

How FW89 gets its periodic tick and its time, and what the hardware and the stock do with the same
timers.

## Summary

**STM cannot raise an interrupt.** It is a free-running 56-bit counter (1 MHz after
hal_boot_early()) with no compare register, no service request and no VIC line. FW89 uses it as
the clock source (hal_time_us(), delays) and takes the periodic tick interrupt from **GPTU0 timer
T2A**, which reloads itself on overflow and raises GPTU0 service request 6 (VIC 93). GPTU0's **T0**, its
four parts joined to 32 bits, watches that tick: each one starts it again, and 500 ms without one raise
service request 5 (VIC 94) as an FIQ ([interrupts.md](interrupts.md), "FIQ in FW89").

**The tick assumes no GPTU0 clock** (fact 11): FW89 measures GPTU0 against STM at start, and NuttX's
time follows STM, any number of ticks per interrupt. On an EL71 the hardware reload period was a
quarter of what 26 MHz gives, although the emulator and the stock's own GPTU1 constants say 26 MHz
(fact 9). The overflow event most likely comes at every overflow of the low 16 bits (fact 14).
STM itself is right on hardware (fact 10), and so are hal_udelay(), hal_time_us() and the PMIC
watchdog, which all count STM.

**Out of reset the STM counts 26 MHz undivided** (STM_CLC = 0x00010100, RMC 1), until `hal_stm_init()`
sets the divisor. It then subtracts what the count is ahead, 25/26 of it, so that `hal_time_us()` is the
time since the reset. After a RAM boot the divisor is set already and nothing is subtracted.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | STM registers: CLC 0x00, ID 0x08, TIM0–TIM6 0x10–0x28, CAP 0x2C; nothing else. TIM0 is counter bits 31:0, TIM6 bits 55:32; CAP latches the upper bits when TIM0 is read. | el71, s75 | bsp `lib/gen/pmb8875_regs.h:3988-4011`, `unit/stm/test.c` | verified (emulator) |
| 2 | **No STM interrupt:** no compare or SRC register in the bsp's register map, no STM line in the VIC source list, no IRQ output in the emulator's model; the stock EL71 only writes STM_CLC (cgu_initialize_early, A0017778) and reads TIM0 with CAP (stm_get_time @ 0008A010, FUN_a12dfe74 @ A12DFE74). | el71, s75 | bsp headers; emulator `qemu/hw/ifx/stm/stm.c`; Ghidra /es89/EL71 xrefs to 0xF4B00000 | from stock code; inference for "none exists" |
| 3 | STM at 1 MHz: see [clocks.md](clocks.md) fact 7. The 56-bit µs count wraps after about 2,284 years; reading TIM6, TIM0, TIM6 again until the two TIM6 reads agree gives a consistent 64-bit value without CAP. | el71, s75 | `hal/src/stm/stm.c` (hal_stm_us64) | verified (emulator) |
| 4 | GPTU0 runs on the 26 MHz FPI2 clock with GPTU_CLC RMC = 1, in the emulator (the model clocks GPTU0, GPTU1 and STM from FPI2). On hardware see fact 9. | el71, s75 | [clocks.md](clocks.md) fact 6; tick rate below; pmb887x-emu `qemu/hw/ifx/soc/pmb887x/chips.c` (the module tables) | verified (emulator) |
| 5 | Periodic tick: T2A counts up from T2RC0 and, with T2RCCON.T2AMRC0 = 6, reloads from T2RC0 on overflow; SRSEL.SSR6 = OUV_T2A routes the overflow to GPTU0 SRC6 (VIC 93). The handler clears the request with SRC6 = CLRR \| SRE. Reload = 2³² − 260000 gives 10 ms; `/proc/uptime` then matched wall-clock time to 0.01% over 60 s on both phones. | el71, s75 | bsp `unit/gptu/interrupts.c:93-125`; `test/emu/nuttx_nsh.py --uptime 60` | verified (emulator) |
| 6 | **The stock firmware uses GPTU0 only for the EL71's camera flash** (it configures it once and disables it, fact 12; the flash's driver, `camflash_init` A0521424 for the hardware codes 0x27 and 0x28, takes a GPTU0 timer at A04D7420 and starts it from A0521878). The boot ROM does (CLC 0x100, T0 as a 120 ms timeout, then CLC = DISR); the stock OS then uses **GPTU1**: CLC 0x00000134 (RMC 1) at 0.136 s on the EL71 (PC A00A355C) and 0.133 s on the S75 (PC A00A8CA4), after the switch to 104 MHz at 0.121 s ([clocks.md](clocks.md) fact 4). T2CON = 0x104: T2A counts **down**, one-shot; each use writes T2 whole and starts it: 2,600,000, 520,000, 260,000 and 2,600 counts, which are 100, 20, 10 and 0.1 ms at 26 MHz. T0 is concatenated to 32 bits with reload 0xFFFF9A70 (26,000 counts, 1 ms at 26 MHz) and drives output SO0. The stock never uses T2's reload on overflow. | el71, s75 | trace-el71 and trace-s75 with `--trace-io GPTU0,GPTU1,STM,CGU --trace-time`, 0–40 s | verified (emulator); the constants are the stock's |
| 7 | The stock's GPTU1 constants stay the same while the stock moves AHB between the PLL and the oscillator when idle ([clocks.md](clocks.md) fact 11), so the stock's GPTU clock doesn't follow AHB; with FPI2 on the oscillator (CGU_CON1 = 0x00220002 in the stock and in FW89) it is 26 MHz. | el71, s75 | fact 6; clocks.md facts 6 and 11 | inference |
| 8 | The bsp's hardware tests measure GPTU0 and GPTU1 against the RTC: the oscillator rate with the PLL running and fSYS on the PLL, and FPI2 / 16 with FPI2 on the PLL. In all of them AHB stays on the oscillator (`cgu_pll_enable()` clears AHB_CLKSEL), so GPTU at AHB = 104 MHz was never measured. The bsp's T2A repeated-interrupt test stops at its third interrupt and doesn't measure the period, so the 32-bit reload on overflow is unmeasured too. | PMB8876 | bsp `unit/gptu/clock.c`, `unit/cgu/clock.c:26-35`, `unit/gptu/interrupts.c:93-127` | verified (bsp, hardware) for what is measured |
| 9 | **Hardware, owner's EL71:** a tick that assumed 26 MHz (reload for 10 ms) ran about four times fast: over about a minute CLOCK_REALTIME +247 s, RTC +62 s, a ratio of 3.90–4.07 with whole-second readings. Two explanations fit: GPTU0 counting 104 MHz (ratio 4.00), or the reload restoring only T2A's 16 bits (0x0860 → 63,392 counts, ratio 4.10, which fits only if about 1 % of the ticks were lost to masked interrupts). The stock's one-shot use (fact 6) would hide the second. An S75 showed the same factor in audiod's decode_us. | el71 (s75 by the same stats) | seen on the owner's EL71 and S75 | verified (hardware) for the ratio; the explanations are open |
| 10 | STM counts 1 MHz on hardware with AHB at 104 MHz: the bsp's AHB test measures a 104 MHz AHB with an ITCM loop timed by STM_TIM0 and expects 104,000 kHz ± 2 %, which holds only if STM keeps its FPI2 clock; the stock firmware's timestamps are STM_TIM0 µs with the same STM_CLC = 0x001A1A14 FW89 writes. So hal_udelay(), hal_time_us() and the PMIC watchdog are right on hardware. | PMB8876 | bsp `unit/cgu/ahb.c:45-96`; [clocks.md](clocks.md) fact 7; `hal/src/boot/wdt.c` | inference from a bsp hardware test and the stock |
| 11 | **FW89's tick:** at start GPTU0 T2 counts freely for 2,000 µs of STM, the reload is taken from that measurement (plausible: 1–208 MHz, else CONFIG_PMB887X_GPTU_HZ with an error line), and the handler calls the scheduler once per 10 ms of STM that has passed, whatever the interrupt period. It logs `tick: GPTU0 <hz> Hz against the STM` at start and `tick: 100 ticks in <n> GPTU0 interrupts` at 1 s, while the boot still prints (a later line would be unrequested console output). On hardware these tell fact 9's two explanations apart: 104,000,000 Hz with about 100 interrupts means the 104 MHz clock; 26,000,000 Hz with about 410 interrupts means the 16-bit reload. Emulator: 26,000,500 Hz and 100 interrupts on both phones, and `fw89 time` advances with the RTC (`test/emu/ramboot_test.py`). | el71, s75 | `os/nuttx/arch/pmb887x/pmb887x_timer.c`, `tick_math.h`; `test/host/arch/test_tick.c` (both explanations simulated) | verified (emulator, host) |
| 12 | **The stock configures GPTU0 once and leaves it disabled, until the EL71's camera flash (fact 6),** with its settings in place: at 0.136 s (EL71 PC A04D77D0–A04D7840) CLC = 0x136, T2CON = 0x01048104, T2AIS = 0x60 (T2A start from input 6), T2BIS = T2ES = T2RCCON = 0, OSEL = 0x05000004, OUT cleared, every SRC 0, SRSEL = 0x70, then CLC = 0x135 (DISR). At the memory-card hand-over (EL71, 7.2 s) GPTU0 reads CLC 0x137, T2CON 0x11049104, T2AIS 0x60, OSEL 0x05000004, SRSEL 0x70; after a cable RAM boot everything but CLC (3) is 0. FW89's tick start clears T2AIS, T2BIS and T2ES as well as T2CON and T2RCCON (sequence step 2). | el71 | card boot with `--trace-io GPTU0` (FW89-hw EL71 card-boot `.vkp` and patch 10541 on EL71v45, halting payload; 2026-12-11); register dump at 0xB0000100, card boot against boot.sh | verified (emulator) |
| 13 | FW89 waits for the STM's first step at most 1,000,000 reads of STM_TIM0. If it doesn't step, the tick start logs `tick: the STM doesn't count (STM_CLC …, CGU_CON1 …)` and goes on with CONFIG_PMB887X_GPTU_HZ, instead of hanging silently between the banner and the `tick:` line. | el71, s75 | `pmb887x_timer.c` (`measure_gptu_hz`) | design |
| 14 | **OUV_T2A comes at every overflow of the low 16 bits, also with T2 as one 32-bit timer; the reload comes at the 32-bit overflow.** On hardware, with the counter at 26 MHz: a reload of 260,000 counts (the system tick) gives 400–401 interrupts in 1 s where 100 are due, one of 120,000 (the charging tick on GPTU1) exactly twice as many as due. From 2³² − 260,000 the low half overflows 4 times on the way to the 32-bit overflow, from 2³² − 120,000 twice (after 54,464 and 65,536 counts: 2.09 and 2.52 ms). GPTU0 at 104 MHz is ruled out (measured 26 MHz), and so is a reload of only 16 bits as the cause here (it would give 410 and 2.20). Some logs show 407–408 for the system tick; why is open. The system tick doesn't mind (fact 11), the charging tick does ([charging.md](charging.md) fact 82). OUV_T2B should be the 32-bit overflow; not tried on hardware. | el71, s75 (s68 for the system tick) | `tick:` lines of the hardware logs since 2026-12-06; [charging.md](charging.md) fact 82 | hardware (the rates); the mechanism: inference |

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
- Whether OUV_T2B comes once a period on hardware (fact 14), and why some logs count 407–408
  interrupts instead of 400.
