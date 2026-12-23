# bsp boot.sh: the default 1,625,000 baud can't be made by an FT232R

- Project: bsp (`third_party/bsp/host/src/main.ts`, `DEFAULT_SPEED = 1625000`), not the emulator
- Phones: any
- Status: open in bsp 8c28842

## What happens

Without `--speed`, `boot.sh` switches to 1,625,000 baud. That is exact for the phone (26 MHz / 16:
BG 0, FDV 0), but an FTDI FT232R makes only 3 MHz / n with n ≥ 2 in steps of 1/8, plus 3 MBd and 2
MBd (FTDI AN232B-05). 3,000,000 / 1,625,000 = 1.846; the nearest rates are 1.5 MBd (−7.7 %) and 2
MBd (+23 %), so the default can't work with an FT232R. The bsp ranks FTDI adapters first in its
adapter list (`chaos-boot.py` KNOWN_ADAPTERS, VID 0x0403).

## What should happen

The default works on the adapters the bsp lists, or the host refuses or warns when the adapter can't
make the rate. Possible fixes: a default every listed adapter makes, 115200 (no switch, see
[2026-12-06-bsp-set-speed-unrecoverable.md](2026-12-06-bsp-set-speed-unrecoverable.md)) or 460800;
or a warning when the adapter is an FTDI and the rate isn't 3 MHz / n.

## Minimal reproducer

`third_party/bsp/boot.sh -d /dev/ttyUSB0 payload.bin` with an FT232R cable.

## Effect on FW89

None in code; [../ramboot.md](../ramboot.md) always passes `--speed`.
