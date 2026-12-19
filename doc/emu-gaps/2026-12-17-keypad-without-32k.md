# The SGOLD keypad scans keys while the RTC's 32 kHz clock is off

- Phone(s): s66 (seen on hardware); probably every PMB8875 and PMB8876 board
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the keypad scan still runs without the 32 kHz clock (source; qemu f929caf29a
  added only its wake-up output). Filed on /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the owner's S66 lost every key in RAM boots after battery pulls ([../hw/rtc.md](../hw/rtc.md) facts 14-15)
- Status: open

## What happens
The emulator starts with `RTC_CTRL` = 0 (no `PU32K`, no `CLK32KEN`), and a key pressed on
`siemens-s66` still latches in `KEYPAD_PORT` and raises the keypad interrupt, whether or not the
firmware ever powered up the 32 kHz oscillator.

## What should happen
On the owner's S66 with `RTC_CTRL` = 0 the key lines change but the scanner never reports a key
(`KEYPAD_ISR` 0, no interrupt) until `PU32K` and, 700 ms later, `CLK32KEN` are set.

## Minimal reproducer
Any SGOLD build from before 2026-12-17 (it never writes the RTC), for example the kit's
`fw89-s66.bin` (cb19576c):
```
tools/emu/emu.py start keys-32k --device siemens-s66 --flash <copy of the S66 fullflash> \
    --serial --sim none --wait-serial --trace-io RTC,KEYPAD
third_party/bsp/boot.sh -d build/run/keys-32k/serial.pty --speed 921600 <payload>
tools/emu/emu.py key keys-32k ret    # Center: reported, though no RTC write happened
tools/emu/emu.py stop keys-32k
```

## Effect on FW89
None now: every SGOLD build starts the clock before the keypad. The emulator can't catch the
regression; test/emu/sgold_shell.py and sgold_full.py check the `rtc: 32 kHz clock` line instead.
