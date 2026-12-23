# The keypad scans keys while the RTC's 32 kHz clock is off

- Phones: s66 (seen on hardware); probably every PMB8875 and PMB8876 board
- Status: open, seen in the source of 631b8405c5

## What happens

The keypad model (`qemu/hw/ifx/keypad/keypad.c`) doesn't look at the RTC: with `PU32K` and
`CLK32KEN` clear in `RTC_CTRL`, a pressed key still latches in `KEYPAD_PORT` and raises the keypad
interrupt.
The emulator also starts with both bits set (`rtc_init_retained_domain` in
`qemu/hw/ifx/rtc/rtc.c`), as if the oscillator had run since an earlier start.

## What should happen

On the owner's S66 with `RTC_CTRL` = 0 the key lines change but the scanner never reports a key
(`KEYPAD_ISR` 0, no interrupt) until `PU32K` and, 700 ms later, `CLK32KEN` are set
([../hw/rtc.md](../hw/rtc.md) facts 14–15).

## Minimal reproducer

In an SGOLD build, write 0 to `RTC_CTRL` instead of starting the clock (a local edit), run it on
`siemens-s66` with `--trace-io RTC,KEYPAD` and press a key: it is still reported.

## Effect on FW89

The emulator can't catch a missing clock start. `test/emu/sgold_shell.py` and `sgold_full.py` check
the `rtc: 32 kHz clock` line instead.
