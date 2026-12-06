# Timers: the system tick (GPTU0) and the clock source (STM)

## Summary

**STM cannot raise an interrupt.** It is a free-running 56-bit counter (1 MHz after
hal_boot_early()) with no compare register, no service request and no VIC line. FW89 uses it as
the clock source (hal_time_us(), delays) and takes the periodic tick from **GPTU0 timer T2A**,
which reloads itself on overflow and raises GPTU0 service request 6 (VIC 93).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | STM registers: CLC 0x00, ID 0x08, TIM0–TIM6 0x10–0x28, CAP 0x2C; nothing else. TIM0 is counter bits 31:0, TIM6 bits 55:32; CAP latches the upper bits when TIM0 is read. | el71, s75 | bsp `lib/gen/pmb8875_regs.h:3988-4011`, `unit/stm/test.c` | verified (emulator) |
| 2 | **No STM interrupt:** no compare or SRC register in the bsp's register map, no STM line in the VIC source list, no IRQ output in the emulator's model; the stock EL71 only writes STM_CLC (cgu_initialize_early, A0017778) and reads TIM0 with CAP (stm_get_time @ 0008A010, FUN_a12dfe74 @ A12DFE74). | el71, s75 | bsp headers; emulator `qemu/hw/arm/pmb887x/stm.c`, `board.c:218`; Ghidra /es89/EL71 xrefs to 0xF4B00000 | from stock code; inference for "none exists" |
| 3 | STM at 1 MHz: see [clocks.md](clocks.md) fact 7. The 56-bit µs count wraps after about 2,284 years; reading TIM6, TIM0, TIM6 again until the two TIM6 reads agree gives a consistent 64-bit value without CAP. | el71, s75 | `hal/src/stm/stm.c` (hal_stm_us64) | verified (emulator) |
| 4 | GPTU0 runs on the 26 MHz FPI2 clock with GPTU_CLC RMC = 1. | el71, s75 | [clocks.md](clocks.md) fact 6; tick rate below | verified (emulator) |
| 5 | Periodic tick: T2A counts up from T2RC0 and, with T2RCCON.T2AMRC0 = 6, reloads from T2RC0 on overflow; SRSEL.SSR6 = OUV_T2A routes the overflow to GPTU0 SRC6 (VIC 93). The handler clears the request with SRC6 = CLRR \| SRE. Reload = 2³² − 260000 gives 10 ms; `/proc/uptime` then matched wall-clock time to 0.01% over 60 s on both phones. | el71, s75 | bsp `unit/gptu/interrupts.c:93-125`; `test/emu/nuttx_nsh.py --uptime 60`, [../tasks/T2.1-nuttx-port.assets/](../tasks/T2.1-nuttx-port.assets/) | verified (emulator) |

## Sequence

Tick start (`os/nuttx/arch/pmb887x/pmb887x_timer.c`):

1. GPTU_CLC = 1 << RMC_SHIFT.
2. T012RUN = T2ACLRR | T2BCLRR, then T012RUN = 0.
3. T2CON = 0; T2RCCON = 6 << T2AMRC0_SHIFT.
4. T2RC0 = T2 = 2³² − counts.
5. SRSEL = SSR6_OUV_T2A; SRC6 = CLRR | SRE.
6. VIC_CON(93) = priority; T012RUN = T2ASETR.

## Open questions

- Whether STM can be read without the CAP latch on hardware the way fact 3 does: the emulator
  and the bsp's test agree, no hardware read yet.
