# GPTU0's T2A reload period on hardware is a quarter of the model's

- Phones: el71 (hardware); el71, s75 (emulator)
- Status: open: which part of the model is wrong isn't known. Seen in the source of 631b8405c5

## What happens

Set GPTU0 T2A as a 10 ms tick: CLC RMC = 1, T2CON = 0 (32-bit, counting up), T2RCCON.T2AMRC0 = 6
(reload from T2RC0 on overflow), T2RC0 = T2 = 2³² − 260,000, with CGU_CON1 = 0x00220002 (AHB 104
MHz, FPI1 and fSYS 52 MHz, FPI2 on the 26 MHz oscillator). In the emulator the overflow comes every
10.000 ms: the model clocks GPTU0, GPTU1 and STM from FPI2 (`hw/ifx/soc/pmb887x/chips.c`) and
reloads T2 to 32 bits (the bsp's test asserts the 32-bit reload).

## What should happen

On the owner's EL71 the same set-up gave CLOCK_REALTIME +247 s while the RTC advanced +62 s, a ratio
of 3.90–4.07 ([../hw/timers.md](../hw/timers.md) fact 9). Two explanations fit:

- **The GPTU clock is AHB = 104 MHz:** exactly 4.00. Against it: the stock's GPTU1 constants assume
  26 MHz at 104 MHz and don't change when the stock drops AHB to the oscillator (timers.md facts 6,
  7), and the bsp's hardware tests find the GPTU on FPI2, though only with AHB on the oscillator
  (fact 8).
- **The overflow reloads only T2A's 16 bits** (0x0860) while T2B stays 0xFFFF: 63,392 counts a
  period, 4.10, slightly above the measured range unless about 1 % of the ticks were lost. The bsp's
  repeated-interrupt test doesn't measure the period, and the stock uses T2 only as a one-shot
  down-counter.

## Minimal reproducer

An FW89 debug RAM build on hardware ([../ramboot.md](../ramboot.md)) prints

```
tick: GPTU0 <hz> Hz against the STM
tick: 100 ticks in <n> GPTU0 interrupts
```

The emulator prints `26000500 Hz` and `100` (`test/emu/ramboot_test.py`). On hardware, `104000000`
with about 100 means the GPTU clock, `26000000` with about 410 the reload.

## Effect on FW89

None: the tick measures GPTU0 against STM at start and NuttX's ticks follow STM whatever the
interrupt period (timers.md fact 11). A tick problem of this kind can be seen only on hardware.
