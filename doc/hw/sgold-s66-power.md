# S66 battery reading, the SGOLD phones' restart, and RAM shutdown

How the stock S66 turns the battery ADC into a voltage and a level, how the SGOLD phones restart,
and what FW89's RAM-build switch-off does.

The S66 Cingular stock image was imported as ARM little endian at A0000000 in
Ghidra 12.1.3. The addresses below refer to that image only. The check used
disposable emulator copies, SIM absent, no charger. For the other voltages a
temporary board extending siemens-s66 changed only the M_1 divider input
(330 kΩ / 220 kΩ). No charging, battery protection or restart policy follows
from these display measurements; charging is in [sgold-s66-charging.md](sgold-s66-charging.md).

## Conversion

* A105AEF8–A105AF48 clears DISR in the PMB8875 ADC clock control at F4C00000,
  sets 0114 (RMC 1, SPEN and SBWE) and sets K 4 / L 13 at +40. The bandgap
  switch (+14 bit 1, A0AEF7A0–BC) comes before ADCON (+18 bit 29) and a
  150 µs wait. A13A72DC–F4 also sets bit 1 in the halfword of bandgap users
  at A86CD4D0. On shutdown A105AF4C–64 clears ADCON first, then
  A13A72F8–A13A7308 drops the ADC's user bit. A1076628–44 clears the
  bandgap switch only if the user halfword is now zero. Finally A1257AA0
  clears the ADC's sleep veto (bit 26, [sgold-sleep.md](sgold-sleep.md) fact 4).
  FW89 disables ADCON after each sample and releases the bandgap if the
  sample powered it up. The same release runs when a sample times out.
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

## Restart

An SGOLD phone restarts with a hardware reset through the SCU, as the SGOLD2 phones do
([watchdog.md](watchdog.md) facts 24-30). Addresses are the S66v34's unless a fact names another phone.

| # | Fact | Source | Confidence |
|---|---|---|---|
| R1 | **The way down is the switch-off's.** The mode manager (A1392CA4) takes every start-up level down, 13 to 0, and calls each level's agents (A0B44CA8): Bluetooth and charger, vibration and light, I2C, the EEPROM, the card, the audio route, the watchdog's service, the hardware. Then a switch-off asks the PMIC (A126F578), and a restart stores its record (A126F3D0) and resets (A126F594). Both ways are the same up to there. | Ghidra | from stock code |
| R2 | **Before the reset** the traces show, between the key and the reset: the SIM's supply off (06 bit 4 clear) on the 15 phones that ran with a SIM; GPIO 13 = 0x100; GPIO 52 (the panel's reset) low on the S66, S65, SP65, M65, CX65, CX70, CX75 and SK65; GPIO 44 (the charging pulse) low where it wasn't already. On 13 phones the PMIC's audio registers end off (50 and 53 = B9, 42, 43 and the volumes 0, 07 = 0D); the CX75 ends with 42 = 02 and 50 = 90, the M75 with 42 = 02, and the C6V hardly touches them. No phone asks the PMIC to switch off (0E). None turns the light off: only the M75 writes its PWM registers (24, on), so the screen stays lit. | traces, all 16; the SP65 without a SIM | verified (emulated) |
| R3 | **The record** in SRAM at 0x80000 has the EL71's form (watchdog.md facts 31, 32): `01 04 05`, the previous mode with the next one's low bit in bit 7, the next one's other bits with 0x40, the argument, the xor of the last three. A restart into normal mode asks for mode 0x12, argument 0. | A126F330, A126F3D0; executed | verified (executed) |
| R4 | **CPU** (A1562044): IRQ and FIQ masked, the 123 VIC_CON registers from F2800030 cleared, data cache cleaned and off, instruction cache off, MMU off, DTCM off. | executed | verified (executed) |
| R5 | **The PMIC's watchdog** (A140C788): PM_WADOG is left low, and at least **600 000 us** pass after its last edge (constants 0x90000 + 0x27C0; the wait is A140C8F0). A pin that is low with an edge older than that is first set high, 600 ms later low, and 600 ms more pass. SGOLD2 has 450 ms (watchdog.md fact 17). 600 ms is also the shortest gap of the normal service. | executed; S66 trace: last edge 111.7203 s, reset 112.3203 s | verified (executed, emulated) |
| R6 | **Flash bus** (from flash A0095040, runs at 0x8775C): GPIO 59 (RF_CLK) = 0x100, 0x500; EBU_BUSCON0 = 0x80520600, EBU_BUSAP0 = 0x88F21000; the same for CS2 only if the start found a second die (byte 0x81550, set in A082C37C); GPIO 59 = 0x2100, 0x100; a wait of 100 loops. | executed, traces | verified (executed, emulated) |
| R7 | **Clocks** (A082DCCC): CGU_OSC = 0x01070001, CGU_CON0 = 0x22000012, CGU_CON1 = 0, CGU_CON2 = 0: everything on the 26 MHz oscillator. | executed, traces | verified (executed, emulated) |
| R8 | **Reset** (A0838574 through A1042D20): ENDINIT cleared, SCU_BOOT_FLAG (F4400078) = 0, SCU_RST_CON (F4400014) = 0. | executed, traces | verified (executed, emulated) |
| R9 | After it SCU_RST_SR reads 0x10000003 in the emulator (HDRST), the boot ROM and the bootcore run, and the stock takes PM_WADOG over again (0xD00, 0xF00). | trace | verified (emulated) |
| R10 | If the PMIC refuses the switch-off, A126F578 toggles PM_WADOG every 150 ms without end (0x24000 + 0x9F0; 112.5 ms on SGOLD2, watchdog.md fact 18). | Ghidra | from stock code |
| R11 | **The radio is off before the reset.** Registered on the emulator's cell, the stock first signs off from the network. Then TGER is 8000C000 (every window closed) 5.11 s before the reset on the S65v58, 9.85 s on the CX70v56 and 80004000 1.1 and 1.7 s before it. The frame interrupt runs until interrupts are masked; the timing unit isn't stopped, and VRF1 and VRF2 (0B, 08) stay on. The EL71 does the same ([watchdog.md](watchdog.md) fact 36), and so does FW89 (`wind_down()` in `services/powerd/src/sgold_powerd.c`). If layer 1 doesn't stop in its time, `power_restart()` closes the windows itself. | traces S65v58, CX70v56 | verified (emulated) |

R4 to R8 are the same on every phone. `tools/re/stock_restart.py --code` executes each stock's routine
from eight states (PM_WADOG low or high, its last edge 0.1 or 0.7 s old, one or two dies) and
compares every register write, its order and its value. Without `--code` it runs the whole stock in the
emulator, holds End with a charger in, which makes the stock restart into its charging mode, and
checks the steps before the reset.

| Phone | Firmware | Reset routine | Hand-over (R5) | Compared with the S66v34 | In the emulator |
|---|---|---|---|---|---|
| S66 | v34 | A126F594 | A140C788 | is the reference | traced |
| S65 | v58 | A12B33FC | A125424C | executed: the same | traced |
| CX70 | v56 | A11AD798 | A1163820 | executed: the same | traced |
| SL65 | v53 | A1284114 | A123DBFC | executed: the same | traced |
| SK65 | v50 | A09E68D0 | A0973138 | executed: the same | traced |
| CX65 | v50 | A1278874 | A1234D54 | executed: the same | traced |
| M65 | v58 | A1279144 | A1235604 | executed: the same | traced; the dump lacks the start mark `CJKT` at A008003C, which was set in the copy |
| C65 | v56 | A119F4D0 | A1152598 | executed: the same | traced |
| C72 | v22 | A11A6CE0 | A115C010 | executed: the same | traced |
| C75 | v24 | A08931B4 | A07DE960 | executed: the same | traced |
| ME75 | v22 | A0892724 | A07DE638 | executed: the same | traced |
| CF75 | v23 | A0898224 | A07E5E8C | executed: the same | traced |
| CX75 | v25, v13 | A0AD3568, A0AD0F58 | A0A89DF8 (v25) | executed: both the same | v25 traced |
| M75 | the Ghidra export, v25 | A0ACEE50, A0AD2C14 | A0A855E0 (export) | executed: both the same | the export traced |
| SP65 | the Ghidra export | A12AD938 | A124D1FC | executed: the same | traced |
| C6V | the Ghidra export | A1352340 | A1317F6C | executed: the same | traced, on the C65's hardware |

### FW89's restart

`power_restart()` (`platform/power/sgold_power.c`) and, after an update, the updater do R4 to R8 with
the same writes in the same order, on every phone alike: `tools/re/stock_restart.py --code --fw89 ELF`
executes `hal_scu_reset()` of the image and of the updater from the same states, and the writes are the
stock's. `test/emu/sgold_restart.py` checks the trace of a whole restart. What differs, on purpose:

- **Light and panel** go off first, as in FW89's switch-off. The stock leaves the light on (R2).
- **208 MHz:** the stocks come to R7 at 104 MHz. FW89 can be at 208 MHz; then one more write to
  CGU_CON1 puts the bus back on the PLL before R7.
- **The record** (R3) is cleared, not written: only the stock reads it, and FW89 starts next.
- **PMIC audio registers and the parked pins** of R2: FW89 has stopped playback, which switches its
  amplifier off, and leaves the other pins as they are. The reset sets them back.
- **A SIM that doesn't shut down** within 2 s ends in a switch-off instead of the restart, as on the
  SGOLD2 phones.
- **A reset that doesn't come** leaves PM_WADOG unserved, so the PMIC should switch the phone off after
  about 3 s. The stock is in the same position there.
- **A RAM boot** has no restart: it would come back in the stock firmware, and the cable loader isn't
  there. It switches off.

**Not proven on any SGOLD phone:** that the real PMIC lives through the reset with these steps, and that
the boot ROM then starts the flash. The emulator can't show it
([emu gap](../emu-gaps/2026-12-11-restart-hides-pmic-window.md)). A tester sees it in the log of the start
after a restart: `powerd: restart worked, reset status ........`, or, if the phone went off and was
switched on by hand, `powerd: restart FAILED: the phone went off and was switched on, reset status ...`
(bit 27 or 31 set: a power-on or a wake-up). The emulator reports a hardware reset (bit 28); which bit a
phone sets isn't known.
The line before the reset is `power: restart: SCU reset as the stock's (...)`.

## The start

Read in the S66v34 in Ghidra and from the disassembly; the other stocks compared by
`tools/re/locate.py` with S66v34's bytes (S65v58, CX65v50, CX70v56, C65v56, C72v22, SL65v53, C75v24,
CF75v23, CX75v25, M75v25, M65v58, SK65v50, ME75v22, SP65, C6V).

| # | Fact | Phones | Source |
|---|---|---|---|
| S1 | **The decision.** `MODEMAN_SelectNextMode` (A12FC118): the alarm → mode 4; else the END key or an accessory → 2, normal; else external power → 3, charge-only; else 0, off. Mode 2 then needs source 4, else it becomes 3 with external power and 0 without. It is the EL71's ([charging.md](charging.md) facts 23 and 25). The other 15 stocks have the same code: 98 of 100 halfwords, the two others are addresses. | all | from stock code |
| S2 | **The sources.** `MODEMAN_IsModeSelected` (A12FC0AC) asks the check registered for a number: 0 the END key (A1499A3C), 1 and 2 the accessory manager (A0A8E38C, registered at A0A8E6C4–A0A8E6DC; 2 is the charger's flag, 1 an accessory's state), 3 the RTC's alarm (A11BCAA8), 4 the battery (A11290AC). Without a check 0 and 4 count as true, the others as false. The accessory manager's check is the same 44 halfwords in all 16. | all | from stock code |
| S3 | **The battery's limit** is 3200 mV: `pwcs_is_vbat_above_3200mV` (A109FE68) is 0xC7F < GetAkku(0, 3), so 3200 mV still starts. In all 16 stocks. | all | from stock code |
| S4 | **Modes 3 and 4 run one process** (A0C41948), started as "ChargeOnlyModeModeMMI" (A0C41B78) or "AlarmModeMMI" (A0C41C2A), with 2 or 1 in the byte at A843A658. When the last screen has closed (message 0x93), the charge-only one goes back to its charging screen, and the alarm's switches the phone off (`SwitchPhoneOff`, A0C41ACE), also with a charger in. The other stocks have the process with other addresses in it. | all | from stock code |
| S5 | **The charger's going in charge-only mode:** the process switches off (A095E3FC) on message 0x9B or 0x195 with the value 12 (A0C41A2C). That this is the accessory manager's "no charger" is taken from the EL71, whose process does the same on it (charging.md fact 26); the S66's sender wasn't traced. | s66 | from stock code; the sender: inference |

**FW89** (`services/powerd/src/sgold_powerd.c`, the decision in `policy.c`, shared with SGOLD2). A
tester's log has `powerd: start mode=<normal|charge|alarm|off> reason=<key|charger|alarm|none> mv=…`.
What differs, on purpose:

- **No source at all** (END let go before FW89 looks, a reset) is a normal start. The stock switches off.
- **An accessory** isn't a source of its own: with the charger's bit it is a charge-only start.
- **An alarm** doesn't start a phone whose battery is empty (3450 mV): it would ring, go off empty and
  start again for the snooze. The stock's decision doesn't ask for the voltage there.
- **After the alarm with a charger in** FW89 goes to charge-only mode, as on SGOLD2.
- **A low battery** is read five times over 2 s before the phone goes off again; the stock takes its
  last cycle's mean.
- **The supplies stay as at a normal start** in charge-only mode. No write of its own by an SGOLD stock
  is known there, so FW89 makes none; the DSP isn't started.
- **A restart** counts as the END key, by its mark in /data. Where /data can't be written there is none, and
  the reset status decides.

**Not proven on any SGOLD phone:** all of it. The restart into charge-only mode rests on
[the restart](#restart), and what the reset status is after a start by the charger isn't known.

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
