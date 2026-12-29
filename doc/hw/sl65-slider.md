# SL65 slider

How the SL65's stock reads its slider and what it does on each move, and how FW89 does the same.
The EL71's is in [keypad.md](keypad.md) facts 14, 15, 21, 22 and 24–27.

Source: SL65v53 in Ghidra (addresses as the stock runs), and the same stock running in the emulator
with a slider sensor on the two pins ([emu-gaps](../emu-gaps/2026-12-27-sl65-slider.md)), with
register reads and the PMIC's writes traced. No phone was at hand.

## Facts

### The switches

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | Two hall switches. Sensor 0 is on GPIO 18 (USART1_RTS, hwdb `HALL_1`), sensor 1 on GPIO 6 (KP_IN6, hwdb `HALL_2`). Each is low at its end of the travel: sensor 0 closed, sensor 1 open | `is_slider_open` A127E4FC reads GPIO_PIN(18) F4300068 and GPIO_PIN(6) F4300038, bit 9; hwdb `siemens-sl65.toml` | from stock code |
| 2 | GPIO 18 = 0004: input ALT3, no pull. It feeds the SCU's **EXTI0**: SCU_EXTI_EDGE bits 1:0 = 3 (both edges), EXTI0_SRC (F44000B8) = SRE | `slider_hw_init` A127E6CC, `slider_alloc_irq_lines` A127E67C (resource 0000); registers read on the running stock | from stock code, verified (emulator) |
| 3 | GPIO 6 = 0003: input ALT2, no pull. It feeds **CAPCOM1 channel 4** as an edge input: CCM1 (F4100018) MOD4 = 3 (both edges), CC4_SRC (F41000E4) = SRE, CAPCOM1_CLC (F4100000) = 0100 | the same (resource 1100); register tables A12E6E60, A12E6EB4 | from stock code, verified (emulator) |
| 4 | Both interrupts have priority 2 and a handler each (A127EB78, A127EAEC) | `slider_install_both_irqs` A127E610 | from stock code |
| 5 | The same functions know a second pair, GPIO 3 and 5: the SK65's keyboard ([sgold-sk65.md](sgold-sk65.md)), started elsewhere (A122324C) | `is_slider_open` A127E4FC, indices 2 and 3 | from stock code |
| 6 | v49 has the same code at other addresses (`is_slider_open` A127E0D8, `slider_hw_init` A127E2A8, `slider_get_transition` A1222C04, `slider_debounce_update` A1222C80); only branch distances in it differ | both dumps compared halfword by halfword | from stock code |

### Positions

| # | Fact | Source | Confidence |
|---|---|---|---|
| 7 | (sensor 0, sensor 1): (1,0) **open**, (0,1) **closed**, (1,1) **between**. The same table as the EL71's (keypad.md fact 15). Both low, which one magnet can't do: closed if it was closed before, else between | `slider_get_transition` A1223020, `slider_debounce_update` A122309C | from stock code |
| 8 | **No debounce.** Each edge is evaluated at once; the EL71's 21-tick timer has no counterpart | `slider_debounce_update` A122309C, called from A12231F0 | from stock code |
| 9 | The position at the start is reported about 3.5 s after it (timer of 2F6 ticks) | `keypad_process_main` A1223E40, `slider_process_debounced_event` A122339C | from stock code |
| 10 | The positions go out as the EL71's pseudo-keys: 18 open, 16 closed, 17 and 19 between. The switch type (A86A1985) is 1, the EL71's | `keypad_report_accessory_step` A12239EC; RAM read on the running stock | from stock code, verified (emulator) |

### What the stock does

| # | Fact | Source | Confidence |
|---|---|---|---|
| 11 | Closing on the idle screen locks (`KbdLock` A1151038) and shows "Keypad locked". With an application in front it asks "Continue?" first; Yes goes to the idle screen and locks | stock run | verified (emulator) |
| 12 | Closed and locked, any key (digits, centre short and held, volume, the side key) shows "Press [END] or open slider to release". END asks "Press 'OK' to release", with OK on the left softkey, which unlocks (`KbdUnlock` A1150CAE). The right softkey and the centre key close the question; it goes by itself within 4 s. As on the EL71 (keypad.md facts 24, 25) | stock run | verified (emulator) |
| 13 | Opening unlocks and shows the idle screen | stock run | verified (emulator) |
| 14 | On the closed, unlocked phone a short END on the idle screen locks again | stock run | verified (emulator) |
| 15 | Light: closing fades the keypad's sink (PWM2, 13) from 50 to 00 in steps of about 28 ms. If the keys were locked already the display's (PWM1, 12) goes out too. Opening writes 12 = 13 = 50 at once, also on a dark phone | PMIC trace of the stock run | verified (emulator) |
| 16 | In the dark, closed and locked: a digit writes nothing to the light; END writes 12 = 50, 13 = 00 and shows the question at once | PMIC trace of the stock run | verified (emulator) |

## FW89

- `tools/boardgen/r65_stock.py` `R65_SLIDER` gives the SL65 its two pins and no debounce time
  (facts 1, 8). The other phones of the image have none; the SK65 keeps its polled pair.
- `platform/input/input.c` drives both phones' sliders with the same code. `hal/src/gpio/gpio.c`
  maps GPIO 18 to EXTI0 and GPIO 6 to CAPCOM1 channel 4 (facts 2, 3) and writes the stock's values.
  Channel 5 of the same CAPCOM belongs to the ringer ([srt.md](srt.md)): only channel 4's mode is
  changed.
- The position at the start is read at once, not after 3.5 s (fact 9).
- The keypad's light goes out at once instead of fading (fact 15), as on the EL71
  ([backlight.md](backlight.md) fact 12).
- Lock, hint and question: [ui/README.md](../ui/README.md#keypad-lock).

`test/host/hal/fake/test_slider_lines.c` checks the register writes of facts 2 and 3 and that the
ringer's channel stays as it was. On the emulated SL65 with a slider, its interrupts raised by hand, the
image writes the same values. `test/emu/slider_test.py --board sl65` moves the slider through the three
settings as on the EL71, with the same results. By hand before that: it locks on closing with 13 = 00 while 12 = 40, unlocks with END and OK, and
unlocks on opening.

## Open questions

- Whether the switches bounce. The levels are right on an owner's phone (log of 2026-12-29: closed,
  between and open as moved).

## To test on a phone

- `fw89 key-log` on the serial console while the slider moves: levels 1 open, 2 closed, 3 between.
- Close the slider on the idle screen: "Keypad locked", no light under the slider, the screen dark
  after 3 s. A key lights the screen, the next one shows how to unlock. END, then the left softkey:
  unlocked.
- Open it: lit and unlocked.
- A ringtone, then the slider again: the ringer shares CAPCOM1 with one of the switches.
