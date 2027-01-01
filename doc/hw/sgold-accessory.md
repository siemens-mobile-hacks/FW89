# Accessory detection on the SGOLD phones

How the PMB8875 phones' stocks tell what is plugged into the system connector, and what FW89 does.
The SGOLD2 phones: [accessory.md](accessory.md).

## Summary

There is no headset-detect pin. Three lines (AC_RTS, AC_CTS, AC_DCD) interrupt when something pulls
them low; the stock then reads all lines twice, with AC_TX high and with it low, and looks the two
readings up in a table. All 16 stocks have the same codes for a stereo headset, a mono headset and
the serial cable, and the same pins, order and waits. FW89 does the same for headsets
(`platform/accessory/accessory_sgold.c`). A serial cable keeps the UART: FW89's console and OBEX use it.

Addresses are S66v34 (Ghidra project `S66`, program `s66.bin`), numbers hexadecimal unless they are
times. "Trace" is `tools/re/stock_accessory.py --run`, "table" the same tool without it.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Lines.** AC_RX GPIO 11 (ALT3 input, 0004: EXTI2), AC_TX GPIO 12, AC_RTS GPIO 13 (CAPCOM0 CC6), AC_CTS GPIO 14 (CAPCOM1 CC2), AC_DCD GPIO 15 (CAPCOM1 CC6); the last three ALT2 inputs, 0003. Nothing plugged in: AC_RX low, the three high. AC_CTS and AC_RTS sit on the pins the other way round than on SGOLD2 | all 16 | `acc_line_is_active` A095E0AC, `acc_line_irq_register` A095DFB0; traces; bsp aliases | verified (emulated) |
| 2 | **Code.** Four bits a reading: 1 AC_RTS low, 2 AC_DCD low, 4 AC_CTS low, 8 AC_RX high. The low digit is the reading with AC_TX high, the high digit the one with it low | all 16 | `acc_detection_read_line_code` A0C8A0CC; table | verified (code, run) |
| 3 | **Headset codes.** Stereo 39, with its button held 7D; mono 5C, held 7E. **Serial cable** CC (also EE and FF while the PMIC reports power) | all 16 | `acc_detection_code_to_type` A0C89F38 and its counterparts below; table | verified (code, run) |
| 4 | **The other codes** come in two tables. The C72, C75, ME75, CF75, CX75 and M75 know two more types (codes 2A and 22) and number the later ones differently. FW89 needs neither | per group | table | verified (code, run) |
| 5 | **Detection.** Nothing plugged in: the three lines interrupt on their falling edge, AC_RX on its rising one. After an edge the interrupts go off, AC_TX leaves the UART and is driven high (0700); 100 ms; the PMIC is asked whether there is power; 100 ms; 10 ms; first reading; AC_TX low (0500); 10 ms; second reading; AC_TX high. A code of nothing starts again. | all 16 | `acc_detection_process` A0C8A130; traces: AC_TX low 210-211 ms after the edge, for 10.2-10.5 ms | verified (emulated) |
| 6 | **A headset that is in.** AC_TX stays high (0700), AC_RX and the line the headset doesn't use are released (0100): the UART has neither pin. Stereo: gone when AC_RTS rises, button on AC_CTS. Mono: gone when AC_CTS rises, button on AC_DCD. The unplug counts at once; the button on both edges, read again after 50 ms, low is pressed | all 16 | `acc_phy_headset_create` A0B64A40, `acc_phy_headset_lines_register` A0B64CCC, handlers A0B64DC0 (button), A0B64E18 (gone), A0B648C4 (50 ms); traces | verified (emulated); the 50 ms from the S66's code |
| 7 | **A serial cable** gets the UART's pins back, AC_RTS is watched for its end, and AC_CTS and AC_DCD become outputs (4510, 4710) | S66 | trace with the data cable | verified (emulated) |
| 8 | **PMIC.** Nothing in the PMIC is switched for a headset's detection. The detector asks the charging code to hold the charge supply on while it reads (`PASIC_SetChargeEnabled`, messages B and A), because a charger is one of the accessories it tells apart | S66 | A0C8A130 | verified (code) |

## Sequence (FW89)

As facts 5 and 6, in interrupts and one timer, so nothing polls while nothing is plugged in.
`accessory_init()` starts it; `accessory_detect()`, `accessory_headset_type()` and
`accessory_headset()` of `platform/accessory.h` answer from its state and the headset's own two lines,
as on SGOLD2, and never wait. An edge that a deep sleep hides is found when the phone next wants to
sleep and at the next question: `accessory_uart_peer()` and `accessory_detect()` compare the lines with
the state, except while the detection runs.

Deliberate differences from the stock:

- **AC_TX is taken only when the three lines can be a headset's** (AC_RTS alone low, AC_CTS alone low,
  or one of those with the button's line). A data cable pulls all three low, so the console stays.
- **AC_RX isn't watched**, because the UART owns it. An accessory that moves only AC_RX (a boot box)
  isn't noticed until something reads the lines.
- **Types.** Only the headsets are told apart; anything else is "other", without the stock's extra
  steps for a TTY or a USB cable.
- **The charge supply is left alone.** FW89's charging code decides about it
  ([sgold-s66-charging.md](sgold-s66-charging.md)).
- **After five readings without a headset's code** FW89 waits for the accessory to go. The stock reads
  on for as long as it is in.
- **The button** is read by audiod with its other polling, not by an interrupt with 50 ms. It does
  nothing while audiod is idle, as on SGOLD2.
- FW89 leaves AC_CTS and AC_DCD as inputs with a data cable in (fact 7: outputs in the stock).

While a headset is in there is no console and no OBEX over the cable's pins, as in the stock.

A change is logged when it is next asked about, by audiod or by `fw89 audio lines` (which also prints
the levels now): `accessory: stereo headset, code 39, lines …`. A headset with a code of its own is logged as `accessory: other, code …`.

## Per phone

The headset codes come from running each stock's own table routine for all 256 codes (`--check`), the
pins, edges and waits from the recorded stock. Every phone is the same as the S66 in facts 3, 5 and 6.

| Phone | Firmware | Code table | Same as | Proof | Note |
|---|---|---|---|---|---|
| S66 | v34 | A0C89F38 | the reference | 1 and 2 |  |
| S65 | v58 | A12DB6FC | S66 | 1 and 2 |  |
| CX70 | v56 | A120EFF8 | S66 | 1 and 2 |  |
| SL65 | v53, v49 | A12B60E8 | S66 | 1 and 2 |  |
| SK65 | v50 | A0A6FF64 | S66 | 1 and 2 | the emulator's board has no connector: a scratch board file adds the S66's |
| CX65 | v50 | A12AE414 | S66 | 1 and 2 |  |
| M65 | v58 | A12AE07C | S66 | 1 and 2 | start mark `CJKT` set in the scratch copy so that it boots |
| C65 | v56 | A11D5574 | S66 | 1 and 2 |  |
| SP65 | the dump at hand | A12DB634 | S66 | 1 and 2 | recorded without a SIM |
| C6V | the dump at hand | A1376054 | S66 | 1 and 2 | recorded without a SIM |
| C72 | v22 | A11DF4E4 | S66; other codes as the C75 | 1 and 2 |  |
| C75 | v24 | A099C6E4 | S66; other codes as the C75 | 1 and 2 |  |
| ME75 | v22 | A099AF70 | S66; other codes as the C75 | 1 and 2 |  |
| CF75 | v23 | A09A2620 | S66; other codes as the C75 | 1 and 2 | **refuses a stereo headset**, below |
| CX75 | v25, v13 | A0BA5EC4 | S66; other codes as the C75 | 1 and 2 |  |
| M75 | the dump at hand, v25 | A0BA1F24 | S66; other codes as the C75 | 1 and 2 |  |

Proof 1: the stock and FW89 recorded in the emulator, each compared with the same table of pins, edges
and times (`stock_accessory.py --run --check`, emulator tests `sgold-accessory` and
`sgold-accessory-<phone>`). Proof 2: the stock's code run or read. The address is of the first version
named; a second version was checked for its codes only.

**The CF75** (v23) knows a stereo headset's code, but the switch that creates an accessory's client
(A088A784) has no case for it, where the C75's (A088178C) has one: the stock reads the code, releases
the lines and starts again every 230 ms while the headset is in. FW89 takes the headset on the CF75
too. **Not proven on the CF75: whether a stereo headset sounds right there**; a tester's log shows
`accessory: stereo headset, code 39`.

## Open questions

- Whether an edge on AC_RTS, AC_CTS or AC_DCD in the deep sleep wakes the CPU or stays pending in its
  CAPCOM channel's SRC register (HWWAKEUP has EXT and ICU set, [sgold-sleep.md](sgold-sleep.md) fact
  1), and if neither, where the stock reads the lines again after a sleep. FW89 reads them itself.
- The levels come from the emulator's board files and the stocks' own tables; no SGOLD phone was
  measured. A real headset whose log line isn't `code 39`, `7D`, `5C` or `7E` answers it.
- Why the CF75 refuses a stereo headset: its hardware or a choice of the maker.
- What an accessory with a charger behind it reads as while the phone charges (the stock looks at
  the PMIC's supply for the codes EE and FF only).

## To check on a phone

1. Plug a stereo headset in and out, then a mono one. The log (console after unplugging, or the
   saved log) has a line for each with the codes of fact 3, and `accessory: none` after each.
2. Press and hold the headset's button while plugging it in: code 7D or 7E.
3. With the data cable, the console and a file transfer work as before; after the cable was out and
   in again, the port is at 115200 baud.
