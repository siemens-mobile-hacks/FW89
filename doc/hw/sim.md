# SIM card: supply, activation, retries

## Summary

The card's supply is the PMIC's SUPPLY_ENABLE_1 bit 4 (with SUPPLY_MODE bit 1), the regulator
the bsp names `VAUDREGA`: the stock switches it on and off only around the card, never for audio.
The stock activates the card in a fixed order with fixed waits (supply, 0.26 ms, I/O, clock,
0.1 ms, UART, 13.8 ms with reset low, a receiver restart, reset high), waits 13.8 ms for the
ATR, and without one deactivates in the reverse order, waits 92 ms and tries again: three
attempts, then the card counts as absent. There is no card-detect input: the stock never reads
SIM_STAT without a card, so the ATR alone decides "SIM present". There is one supply voltage
setting (voltage code 10); the stock never switches classes. The SIM pins (CC_IO, CC_CLK,
CC_RST) are the module's own pads, with no GPIO set-up. Register layout and the PPS:
[gsm-l1-calibration.md](gsm-l1-calibration.md) facts 10–17.

Traces (2026-12-11): **T-SIM-ON** `tools/emu/emu.py start si-stock-sim --device siemens-el71
--flash EL71v45.bin --accessory data-cable --trace-io PMIC,SIM --trace-time --gsm off`;
**T-SIM-NONE** the same with `--sim none`; **T-SIM-IO** the same as T-SIM-ON with
`--trace-io SCU,CGU,GPIO,SIM,PMIC,STM`. Ghidra: `/es89/EL71`, read headless on a copy.

## Facts

Facts 1–12 are the EL71's; fact 13 shows the S75 and S68 run the same sequence.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The card's supply is SUPPLY_ENABLE_1 (0x06) bit 4.** The SIM driver's supply hook is `PASIC_SetSupply` (A04F9274; state 1 on, 2 off), which asks `PASIC_SetVoltage` (A04FB3E4) for supply 9 with voltage code 10 (on) or 0 (off). Supply 9 sets or clears shadow 0x06 bit 4 and, for code 10, sets SUPPLY_MODE (0x0A) bit 1 by read-modify-write (code 4 would clear it); it is refused unless the caller is the supply's registered owner. The only caller of `PASIC_SetSupply` is the SIM power-off routine (A0578EC8); the power-on routine (A0578E2C) calls it through the same pointer. | el71 | Ghidra A04F9274, A04FB3E4 (case 9), A0578E2C, A0578EC8 | from stock code |
| 2 | In the traces the only writes of 0x06 = 0x1D (bit 4 set) are the card's activations, and 0x0D (bit 4 clear) its deactivations: T-SIM-ON 0x0A read 06, written 06, then 0x06 = 0x1D at 2.0653 s, between SIM_CON = SIMEN (2.06510 s) and SIMIOL (2.06557 s). The bsp's real-card test powers the card with the same bit (`unit/sim/test-card.c` `sim_supply_set`). The bsp's name `VAUDREGA_EN` and pmic-stock-writes.md's "audio regulator A" for this bit are wrong for these phones. | el71, s75, s68 | T-SIM-ON, T-SIM-NONE; [pmic-stock-writes.md](pmic-stock-writes.md) (0x1D on all three phones) | verified (emulated) |
| 3 | The SUPPLY_ENABLE_1 bits 2 and 3 (`VSIMREGA/B` in the bsp) are on from boot (0x0D at 0.27 s) whether or not a card answers; they are not the card's switch. | el71 | T-SIM-ON, T-SIM-NONE | verified (emulated) |
| 4 | **One supply setting.** Every activation writes the same values (0x0A = 06, 0x06 = 1D), with and without a card, over all three attempts: no 1.8 V / 3 V class selection by retry. Which voltage code 10 gives is not known. | el71 | T-SIM-NONE; fact 1 | verified (emulated) |
| 5 | **Activation order** (A0578E2C, then the PMIC completion A04F9268 for the supply request, then the timer A057A1DC): CLC DISR cleared with RMC 4; CON SIMEN, INCON and SIMRST cleared; BRF 0x5D; the supply request (fact 1); when the PMIC write completes a busy-wait of 0xFF µs; CON + SIMIOL, + ERROFF (INCON and SIMT0 clear), IRQEN = ENOKINT\|ENPAR\|ENOVR, IMSC = ERR\|OK; CON + SIMON (clock on); 100 µs; CON + UARTON; a 3-tick timer (13.8 ms); then UARTON off, the receiver's events re-armed, UARTON on, and SIMRST high (0x246C). | el71 | Ghidra A0578E2C, A04F9268, A057A1DC, A06291D8; T-SIM-ON 2.065101–2.079368 s | from stock code; verified (emulated) |
| 6 | The waits measured: 0x06 write to SIMIOL 0.27 ms; SIMON to UARTON 99.5 µs; UARTON to SIMRST 13.80 ms (3 ticks of 4.615 ms; about 44 800 card clocks with reset low and the clock running). | el71 | T-SIM-ON | verified (emulated) |
| 7 | **ATR wait:** a 3-tick timer (13.8 ms) from SIMRST high. In T-SIM-ON the first ATR byte's event came 5.05 ms after SIMRST. ERROFF stays set through the ATR and the PPS and is cleared when the stock enters T=0 (0x242E). | el71 | Ghidra A057A1DC; T-SIM-ON 2.079368, 2.084422 s; gsm-l1-calibration.md fact 12 | verified (emulated) |
| 8 | **Deactivation** (A0578EC8): UARTON off and the receiver's events masked (A06292A0); SIMRST low; 10 µs; SIMON off (clock); 10 µs; SIMIOL off; the supply off (fact 1, 0x06 = 0x0D); SIMEN off; CLC DISR. T-SIM-NONE: CON 0x46C → 0x44C → 0x4C → 0x48 → 0x40, CLC 0x401, then 0x06 = 0x0D 6.5 ms later. | el71 | Ghidra A0578EC8, A06292A0; T-SIM-NONE 2.093175–2.099724 s | from stock code; verified (emulated) |
| 9 | **Retries:** without an ATR the stock deactivates (fact 8), waits 20 ticks (92 ms) and activates again, three attempts in all (attempt counter in A0578FB0); after the third it reports the card absent and stops. T-SIM-NONE: SIMRST high at 2.0794, 2.2039, 2.3239 s, 0x06 = 0x0D after each, nothing more. | el71 | Ghidra A0578FB0; T-SIM-NONE | from stock code; verified (emulated) |
| 10 | **No card detect.** Without a card the stock reads neither SIM_STAT nor SIM_RIS (T-SIM-NONE: no access); STAT SIMDET is not used to decide presence. With a card it reads STAT only in T=0 (T0END). | el71 | T-SIM-NONE, T-SIM-ON | verified (emulated) |
| 11 | **No pin set-up.** Around the activation (2.064–2.080 s) the stock writes no GPIO, SCU or CGU register for the card: the GPIO writes are the display's (DIF_CD, DIF_RD) and PM_RF2_EN, the CGU writes the DSP's clocks. FPI1 stays PLL / 2 = 52 MHz (CGU_CON1 0x00420002), so the card clock is 3.25 MHz. The SIM signals are the module's own pads (board-s68.md fact 62: CC_IO, CC_CLK, CC_RST through an ESD filter). | el71 | T-SIM-IO | verified (emulated) |
| 13 | **The S75 and the S68 do the same.** Stock S75v40 and S68v52: CLC 0x403 then 0x402 at boot; at the activation CLC RMC 4, CON SIMEN, BRF 0x5D, 0x0A read 06 and written 06, 0x06 = 0x1D, then SIMIOL 0.27 ms after the PMIC write, ERROFF, SIMON, UARTON 99.5 µs later, the receiver restart and SIMRST (0x246C) 12.56 ms (S75) and 12.68 ms (S68) after UARTON. One driver serves all three boards. | s75, s68 | **T-SIM-S75** / **T-SIM-S68**: as T-SIM-ON with `--device siemens-s75 --flash S75v40lg1.bin` / `--device siemens-s68 --flash S68v52.bin` (S75 1.8419–1.8550 s, S68 3.2694–3.2826 s) | verified (emulated) |
| 12 | SIM_CON SIMVCC (bit 4) is never set by the stock, though the bsp's card test sets it after the supply. | el71 | T-SIM-ON; bsp `unit/sim/test-card.c` | verified (emulated) |

## Sequence (FW89, `hal/src/sim/sim.c`, `platform/sim/card.c`)

1. CLC RMC 4; CON = SIMEN; BRF 0x5D.
2. Supply on: 0x0A bit 1 (read-modify-write), 0x06 bit 4 (RAM boot: 0x06 = 0x1D, the stock's
   value).
3. 255 µs; CON + SIMIOL + ERROFF; events cleared; CON + SIMON; 100 µs; CON + UARTON.
4. 13.8 ms; UARTON off, events cleared, UARTON on; SIMRST high.
5. ATR (first byte within 30 ms, the others within 9600 ETU), the PPS; ERROFF cleared. Every
   byte raises the OK interrupt (IMSC = ERR | OK); its handler moves a received byte to a ring.
6. On failure fact 8's deactivation, 92 ms, and again: three attempts.

## Differences found in FW89 before this change (2026-12-11)

| Step | Stock | FW89 before |
|---|---|---|
| Supply | switched on by the SIM driver before the I/O line (fact 1) | never switched by the SIM code; on only because `hal_pmic_audio_init` (DSP start) writes 0x1D |
| I/O, ERROFF | SIMIOL after the supply; ERROFF set for the ATR and PPS | SIMIOL with SIMEN; ERROFF clear |
| Clock to UART | 100 µs, then the UART on, warmed up 13.8 ms, restarted before reset | UART on together with SIMRST |
| Reset low | 13.8 ms | 15 ms |
| No ATR | deactivation, 92 ms, three attempts | one attempt; the card off with CON = 0; no retry |
| ATR byte gap | not limited by the stock's timer | 5 ms per byte (ISO 7816-3 allows 9600 ETU) |
| Inverse convention | INCON cleared at set-up | TS other than 3B refused |

## Open questions

- **Bit names against the schematic.** The schematic names the PMIC pins VSIMREGA → VDD_SIM and
  VAUDREGA → STEREO_VDD ([board-el71.md](board-el71.md) facts 38–39), and the bsp names
  SUPPLY_ENABLE_1 bit 4 `VAUDREGA_EN`. The stock's use contradicts that bit name: its SIM driver
  owns the regulator behind bit 4 and switches it at every activation and deactivation (facts
  1, 2, 9), while playback start and stop never write 0x06
  ([pmic-stock-writes.md](pmic-stock-writes.md)). So either the bsp's bit-to-pin map is wrong
  for bit 4, or the card is fed from that pin on these boards. A meter on VDD_SIM with FW89's
  `fw89 sim atr` (bit 4 on for about 45 ms per attempt) would settle it.

- The voltage that code 10 gives (1.8 V or 3 V), and SUPPLY_MODE bit 1's meaning.
- Whether the stock sets INCON for an inverse-convention card (FW89 sets it on TS 0x03; untested).
- Settled 2026-12-11: FW89 unmasks ERR and OK and takes the interrupt as the stock does (D70),
  instead of polling RIS with IMSC 0 as the bsp's tests do. The handler keeps the received bytes
  in a ring, and platform/sim lifts the CPU cap to 104 MHz for each ATR and APDU. FW89's `sim:`
  line still reports STAT and RIS.
- STAT SIMDET's meaning on hardware ([gsm-l1-calibration.md](gsm-l1-calibration.md) fact 17).
