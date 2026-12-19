# GPTU0's T2A reload period on hardware is a quarter of what the model gives

- Phone(s): el71 (hardware); el71, s75 (emulator)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the GPTU model's clock and 32-bit reload are unchanged (bsp d321156 asserts
  the 32-bit reload); the hardware ratio is still unexplained. Filed on /workspace/pmb887x-emu,
  commit ef7555cf19, binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task H1 (the owner's EL71 run 4, [../hw/el71-hardware-run-1.md](../hw/el71-hardware-run-1.md))
- Status: open

## What happens

FW89 up to H1 ran its NuttX tick from GPTU0 T2A: CLC RMC = 1, T2CON = 0 (32-bit, counting up),
T2RCCON.T2AMRC0 = 6 (reload from T2RC0 on overflow), T2RC0 = T2 = 2³² − 260,000 (10 ms at 26 MHz),
with CGU_CON1 = 0x00220002 (AHB 104 MHz, FPI1 and fSYS 52 MHz, FPI2 on the 26 MHz oscillator).
In the emulator the overflow comes every 10.000 ms on both phones: the model clocks GPTU0, GPTU1
and STM from its FPI2 output (`qemu/hw/arm/pmb887x/gen/cpu_modules.c:576-578`) and reloads T2 to
32 bits.

## What should happen

On the owner's EL71 the same set-up gave CLOCK_REALTIME +247 s while the RTC advanced +62 s, a
ratio of 3.90–4.07 ([../hw/timers.md](../hw/timers.md) fact 9). The model gives 1.00. Which part
of the model is wrong isn't known yet; the evidence allows two:

- **The GPTU clock at AHB = 104 MHz.** A GPTU0 counting 104 MHz gives exactly 4.00. Against it:
  the stock firmware's GPTU1 constants assume 26 MHz at 104 MHz and don't change when the stock
  drops AHB to the oscillator (timers.md facts 6, 7), and the bsp's hardware tests find the GPTU
  on FPI2, though only with AHB on the oscillator (fact 8).
- **The 32-bit reload on overflow.** If the overflow reloads only T2A's 16 bits (0x0860) and T2B
  stays 0xFFFF, each period is 63,392 counts: 4.10, slightly above the measured range unless
  about 1 % of the ticks were lost. The bsp's repeated-interrupt test doesn't measure the period
  (fact 8), and the stock uses T2 only as a one-shot down-counter (fact 6).

## Minimal reproducer

A FW89 debug RAM build at H1 or later, on hardware (`tools/fw89.py build --board el71 --ram
--debug`, loaded as in [../ramboot.md](../ramboot.md)), prints:

```
tick: GPTU0 <hz> Hz against the STM
...
tick: 100 ticks in <n> GPTU0 interrupts
```

The emulator prints `26000500 Hz` and `100` on both phones (`test/emu/ramboot_test.py`). On
hardware, `104000000` with about 100 means the GPTU clock; `26000000` with about 410 means the
reload. A bsp-style unit test would measure the same: T2 free-running for one RTC second with
AHB on the PLL (`unit/gptu/clock.c` without the `cgu_pll_enable()` AHB reset), then T2A with
T2RCCON = 6 and 2³² − 260,000, counting interrupts against STM for one second.

## Effect on FW89

None any more: since H1 the tick measures GPTU0 against STM at start and NuttX's ticks follow STM
whatever the interrupt period ([../hw/timers.md](../hw/timers.md) fact 11). That isn't a
workaround of the model, which FW89 can't tell from hardware; it removes FW89's assumption about
the GPTU clock. What stays: the emulator can't show the hardware's interrupt rate, so a tick
problem of this kind can only be seen on hardware, through the two `tick:` lines.
