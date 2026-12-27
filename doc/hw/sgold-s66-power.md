# S66 battery reading, restart boundary and RAM shutdown

How the stock S66 turns the battery ADC into a voltage and a level, and what FW89's S66 restart and
RAM-build switch-off do.

The S66 Cingular stock image was imported as ARM little endian at A0000000 in
Ghidra 12.1.3. The addresses below refer to that image only. The check used
disposable emulator copies, SIM absent, no charger. For the other voltages a
temporary board extending siemens-s66 changed only the M_1 divider input
(330 kΩ / 220 kΩ). No charging, battery protection or restart policy follows
from these display measurements; charging is in [sgold-s66-charging.md](sgold-s66-charging.md).

## Conversion

* A105AEF8–A105AF48 clears DISR in the PMB8875 ADC clock control at F4C00000,
  sets 0114 (RMC 1, SPEN and SBWE) and sets K 4 / L 13 at +40. The bandgap
  switch (+14 bit 1, A0AEF7B0–B8) comes before ADCON (+18 bit 29) and a
  150 µs wait. A105AF4C–54 clears ADCON on shutdown.
* A105B010–38 selects the multiplexer and buffer. A0AB983C–5C waits 40 µs,
  starts a conversion (A105AED4–E4) and waits for BUSY (+1C bit 30) to
  clear. A105AF84 reads DATA0 (+20). In the ADC trace the first single
  battery conversion at 0.65013 s uses M_1, buffer 7, normal polarity,
  control A0300002 including START, result 0D37. The inverted readings
  of the temperature input are the battery's too: they give the ADC's zero offset, which the stock
  subtracts from the battery's codes ([sgold-s66-charging.md](sgold-s66-charging.md) facts 18–20).
* Read-only EELITE A0FE0000, size 20000 hex, block 67, version 0, length
  20. The stock RAM calibration at A84B421C matches this block. A11E7900–
  A11E7958 requires a loaded calibration and distinct endpoint codes. The
  first four little-endian halfwords are lower code, upper mV, upper code
  and span in mV. Divide the signed product of the code difference from
  the upper code and the voltage span by the code span, truncating toward
  zero, then add the upper voltage. Per-device values stay in EEPROM.
* A109FF18 builds 29 voltage thresholds at A8471ABC from the reference at
  A0C1CE98. The uncharged startup profile observed on all five runs has
  upper endpoint 4150 mV, lower endpoint 3550 mV and 6 mV per normalized
  step. A10A0A78–AC selects the last entry whose threshold is strictly
  above the measurement, default 100. Equality steps up. A10A0150–16C
  also limits changes over time. FW89 only estimates the current idle
  level, without the stock load, charging or history adjustments.

Stock snapshots after 4.1 guest seconds, checking the raw and calibrated
halfwords at A8471CBC and A8471D5C and level at A8471A8C, gave these results.

| Divider input mV | ADC code | Calibrated mV | Percent |
| ---: | ---: | ---: | ---: |
| 3600 | 3346 | 3495 | 0 |
| 3700 | 3383 | 3604 | 5 |
| 3900 | 3455 | 3814 | 55 |
| 4000 | 3489 | 3913 | 75 |
| 4200 | 3563 | 4129 | 100 |

The model supplies 3700 mV by default. Its ideal divider and ADC give a
different result after the phone's own calibration. Display the calibrated
reading, without compensating for that difference. Real cell accuracy,
load response, charge detection and low-battery decisions remain untested.
See [PMIC stock writes](pmic-stock-writes.md) for user-requested power off.

## Restart boundary

The PMB8875 SCU peripheral reset register F4400018 appears as a literal at
A11315F8, near a peripheral driver. Its individual reset bits do not
establish how stock software restarts the phone or sustains the PMIC during
a reboot.

Both stocks have a reset through SCU_RST_CON (F4400014). In the S66's the routine at A0838574
masks interrupts (A0837EB4), clears ENDINIT (A08385B4, through SCU offsets 24 and 28), writes 0 to
SCU_BOOT_FLAG (F4400078, at A0838594) and its argument to SCU_RST_CON (A0838598), and sets
ENDINIT again. A1042D20 calls it with 0, from A126F5D0, after calls to A1562044 and A1562030 whose
purpose isn't known. The routine around them, A126F594, first stores a small record (A126F330,
A126F3D0); its callers are A1006830 and A1392F6C. The S65's stock has the same writes at
A0838660 and A0838664, and the bootcore has a reset at A0002F78–A0002F94. The emulator resets on any
write to SCU_RST_CON with ENDINIT clear, so it can't show whether these writes are enough on a
phone, with its PMIC and flash.

There is no verified user restart sequence here. The S66 UI
therefore keeps restart disabled. An emulator monitor reset would bypass
the firmware and cannot qualify that path.

## RAM shutdown

On an unlocked S66, hold the red End key for at least 700 ms on the
home screen or in an app without an open overlay. The power menu offers
Switch off. Back dismisses the menu, and the centre key confirms. A
short End press retains its navigation behavior.

The RAM build has no powerd. The UI requests audio stop, finishes the
shutdown screen and syncs the filesystems. The stock volumes remain
read-only. Under the PMIC lock the cable path restores the backlight,
disarms automatic wake and checks ID FC before the
[stock POWER transaction](pmic-stock-writes.md#sgold-user-requested-switch-off).
The external watchdog is then left unserviced even if the PMIC command
failed. An emulator trace can verify the request, not the loss of power.
No charging, radio or restart action is part of this menu.
