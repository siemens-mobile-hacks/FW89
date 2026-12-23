# The EL71's slider sensor holds GPIO 39 low

- Phones: el71
- Status: open, reproduced on 631b8405c5

## What happens

GPIO pads go through pin nets where several strong drivers form a wired AND. `siemens-el71.toml`
connects the slider sensor's `OPEN` output to `OPEN_CLOSE_SW2` (MMCI_DAT1, GPIO 39). It drives that
output low while the slider is open, its state at start, and strongly high otherwise. FW89's HAL
test drives GPIO 39 as a manual output and expects EXTI1 to follow: the net stays low, no rising
edge arrives, and 8 of the `gpio` suite's 27 tests fail. The S75 and S68, without a slider, pass.

## What should happen

It depends on what is on the pin:

- The schematic draws no source for `OPEN_CLOSE_SW2` ([../hw/board-el71.md](../hw/board-el71.md)
  fact 12). If nothing drives it, the emulator's board shouldn't either.
- hwdb's board file says the stock locks the keys when SW1 is low and SW2 high, which suggests a
  second sensor. Then the emulator is right, and the test needs another pin.

Reading GPIO 39 on a phone with the slider open and closed would tell.

## Minimal reproducer

`python3 tools/emu/haltest.py --board el71 --suite gpio`. With a board file that extends
`siemens-el71.toml` and moves the sensor's output to a pin the test doesn't use, all 27 pass:

```toml
[peripheral.SLIDER]
pins = { OPEN = "TRACEPKT3" }
```

## Effect on FW89

`haltest` fails on the EL71 in `scripts/check.sh`. The firmware only reads the pin.
