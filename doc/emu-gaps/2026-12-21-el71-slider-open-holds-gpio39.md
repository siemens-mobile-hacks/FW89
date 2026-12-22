# The EL71's slider sensor holds GPIO 39 low

- Phone: el71
- Emulator: /workspace/pmb887x-emu-latest, commit 631b8405c5 (qemu ea7781bb72, hwdb 30775c5),
  binary /workspace/pmb887x-emu-latest/build/pmb887x-emu. Not in dd0ab6e4fe.
- Found by: the update to 631b8405c5, `haltest` on the EL71
- Status: open

## What happens

The emulator now routes GPIO pads through pin nets (qemu f89bb4dc60), where several strong
drivers form a wired AND. `siemens-el71.toml` connects the slider sensor's `OPEN` output to
`OPEN_CLOSE_SW2` (MMCI_DAT1, GPIO 39). The sensor drives that output low while the slider is open,
its state at start, and strongly high otherwise. FW89's HAL test drives GPIO 39 as a manual output
and expects EXTI1 to follow it. The net stays low, so no rising edge arrives: 8 of the `gpio`
suite's 27 tests fail. The S75 and S68, without a slider, pass.

## What should happen

Not settled: it depends on what is on the pin.

- The schematic draws no source for `OPEN_CLOSE_SW2` ([board-el71.md](../hw/board-el71.md) fact
  12). If nothing drives it, the emulator's board shouldn't either, and the test is right.
- hwdb's board says the stock locks the keys when SW1 is low and SW2 high, which suggests a second
  sensor. Then the emulator is right to hold the pin low, and the test needs another pin on the
  EL71. Reading GPIO 39 on a phone with the slider open and closed would tell.

## Minimal reproducer

```sh
python3 tools/emu/haltest.py --board el71 --suite gpio
```

With a board file that extends `siemens-el71.toml` and moves only the sensor's output to an unused
pin, all 27 pass:

```toml
[peripheral.SLIDER]
pins = { OPEN = "TRACEPKT3" }
```

## Effect on FW89

`haltest` fails on the EL71 in `scripts/check.sh`. The firmware isn't affected: it only reads the
pin. Nothing was worked around.
