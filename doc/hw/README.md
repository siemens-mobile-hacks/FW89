# Hardware facts

What FW89 knows about the hardware, one file per topic, written while working. Code that depends on
a fact cites the file it comes from. [driver-status.md](driver-status.md) sums up, per phone and
driver, where FW89 stands against the stocks and what is left.

## Rules

- **Facts only** ([../decisions.md](../decisions.md) D14).
  - Write down what the hardware needs: register order, values, delays, command formats, which
    pins do what.
  - Never write how the stock firmware's code is structured, and never copy decompiled code.
- **Every fact names its source:**
  - Ghidra (program `/es89/EL71`, function and address);
  - a disassembly (file and address);
  - a bsp file (path and line);
  - a datasheet (title and page);
  - an emulator trace (command line).
- **Say how sure you are:**
  - *verified* — seen working, in the emulator or on hardware;
  - *from stock code* — read in the stock firmware, not yet tried;
  - *inference* — concluded, not seen.
- **Board differences:** a fact that differs between phones gets a row per phone (`el71`, `s75`).

## Template

```markdown
# <Topic>

## Summary
One paragraph: what FW89 has to do.

## Facts
| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | … | el71, s75 | Ghidra /es89/EL71 FUN_a07fd628 @ A07FD640 | from stock code |

## Sequence
Step-by-step, where order matters.

## Open questions
```

## Expected files

| File | From task |
|---|---|
| `boot-handover.md`, `clocks.md`, `watchdog.md`, `ebu-sdram.md` | T0.4 |
| `board-el71.md`, `board-s75.md` (service-schematic facts and pin cross-check) | schematics research |
| `dsp-boot.md`, `dsp-audio-el71.md`, `dsp-audio-s75.md`, `dsp-memory-map.md` | S0.2 |
| `dsp-aac-el71.md` (where the stock firmware decodes AAC, and its ADIF files) | AAC on the DSP |
| `audio-scripts.md` (the stock audio routing scripts and their interpreter) | S-audio-scripts |
| `interrupts.md`, `timers.md`, `usart.md` | T2.1 |
| `usart-speed.md` (`AT+IPR` and the port's speed on the stock firmware) | fw89-obex-speed (D128) |
| `nor-flash.md` | T3.1 |
| `display.md` | T3.2 |
| `w2182.md` (the S75's W2182: power, host bus, GPIO set-up) | T3.2c |
| `camera-stock.md`, `camera-sensors.md` (the sensors' frame timing for video, from datasheets) | D138, D140 |
| `keypad.md` | T3.3 |
| `mmci.md` | T3.4 |
| `pmic.md`, `battery.md`, `rtc.md` | T3.5 |
| [bluetooth-stock.md](bluetooth-stock.md) | Stock Bluetooth board, controller and profile survey across 31 SGOLD-family images |
| [irda.md](irda.md) | Stock infrared hardware, SIR transport and Ghidra index for 31 SGOLD-family images |
| [vibra.md](vibra.md) | Stock vibration driver, calibration and PMIC coverage on EL71, S75, E71 and S66 |
| `radio-capabilities.md` (what the stock firmware announces to the network) | S8.1 |
| `gsm-l1.md` (TPU, interrupts, sequence), `gsm-l1-rf.md`, `gsm-l1-rf-bright6pla.md` (the E71's transceiver), `gsm-l1-dsp.md`, `gsm-l1-calibration.md` (also IMEI and SIM) | S8.2 |
| `sim.md` (the card's supply, activation, retries; all three phones) | SIM on hardware |
| `exit-crashlog.md` (the stock's EXIT region: crash and turn-off record format, writers, readers) | EXIT research |
| `imei.md` (the IMEI in the flash's OTP: where, how the stock reads it, FW89's read) | IMEI, About |
| `eefull-write.md` (a new EEFULL block copy the stock's way: the NSG layout, the write order, the stock's reclaim and duplicate rule, FW89's one write, EEFULL 5436's sub-range; the whole format is in sieeeprom's `doc/format.md`) | D130, D132 |
| `uart-boot.md`, `s75-hardware-run-1.md`, `el71-hardware-run-1.md` (the owner's hardware runs) | T7.5, H1 |
