# bsp boot.sh: the default 1,625,000 baud can't be made by an FT232R

- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: bsp host `DEFAULT_SPEED` is still 1625000.

- Phone(s): any (host side)
- Projects: bsp `third_party/bsp` `host/src/main.ts:8` (`DEFAULT_SPEED = 1625000`)
- Found by: task H1
- Status: open (for the owner to forward to the bsp; nothing changed there)

## What happens

Without `--speed`, `boot.sh` switches to 1,625,000 baud. That is exact for the phone (26 MHz / 16:
BG 0, FDV 0), but an FTDI FT232R makes only 3 MHz / n with n ≥ 2 in steps of 1/8, plus 3 MBd and
2 MBd (FTDI AN232B-05). The nearest rates are 1.5 MBd (−7.7 %) and 2 MBd (+23 %), so with an
FT232R the default can't work. The bsp ranks FTDI adapters first in its adapter list
(`chaos-boot.py` KNOWN_ADAPTERS, VID 0x0403).

## What should happen

The default works on the adapters the bsp lists, or the host refuses or warns when the adapter
can't make the rate.

## Minimal reproducer

Arithmetic: 3,000,000 / 1,625,000 = 1.846, between the divisors 1 (special 2 MBd) and 2.
On hardware: `third_party/bsp/boot.sh -d /dev/ttyUSB0 payload.bin` with an FT232R cable.

## Suggested fixes

- A default every listed adapter makes: 115200 (no switch, see
  [2026-12-06-bsp-set-speed-unrecoverable.md](2026-12-06-bsp-set-speed-unrecoverable.md)) or
  460800.
- Or a warning when the adapter is an FTDI and the rate isn't 3 MHz / n (n ≥ 2 in 1/8 steps).

## Effect on FW89

None in code; [../ramboot.md](../ramboot.md) always passes `--speed`.
