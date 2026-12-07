# EL71: first hardware runs (2026-12-06)

## Summary

The owner ran FW89 on their EL71 (SCU_CHIPID **1B11**, revision r17 without secure boot, Dialog PMIC
0x85) over the same FTDI FT232R cable as the S75 ([s75-hardware-run-1.md](s75-hardware-run-1.md)),
RAM boot only (D38). Everything the EL71 RAM build does worked on the first full run: the UI with a
working display, the DSP, sound from the speaker, and `fw89 poweroff`, which switched the phone off.
Two log lines needed explaining; neither is a fault. A second session showed FW89's clock running
four times fast (run 4): the tick's GPTU0 rate had been assumed, and is now measured.

## The runs

1. `chip_id` (115200): `SCU_MANID=1823`, `SCU_CHIPID=1B11` ([uart-boot.md](uart-boot.md) fact 19).
2. Bare payload 8d0e494 (115200): `FW89 8d0e494c board=el71 hwid=408 cpu=104 sdram=16 ram-boot
   (flash read-only)`, `SDRAM OK 15`, heartbeats HB 1 to 16 and on.
3. Full FW89, debug RAM payload bd228cd at 921600 (with the 20 ms host pause), abridged:

```
pmic: id 0x85 (Dialog model 5 revision 0), last turn-off 0x10 undervoltage-reg1
power: battery calibration v1 gain 2904 offset 6218
storaged: no card (cd low)
dsp: booted mask 0x0801 ... in 3688 us
display: jbt6k71 id 0x0000, expected 0x7114
fw89_main: ui 0
```

The owner: "It turned on and is working". `fw89 tone 1000 2` was heard from the speaker. No light
from the camera flash or the slider LED was reported. `fw89 poweroff` printed `power: off`, then
`dsp: PW_DOWN refused (-5, D:7CA6 = 0xffff), clock gated instead`, and the phone switched off.

4. Session 2, the RAM payload with samples from 7cc0fbd at 1625000 baud (reported by the
   coordinator): `fw89 time` twice about a minute apart gave `time: now=1142073330
   rtc=1142072872`, then `now=1142073577 rtc=1142072934`; during an MP3 `underruns=0 blocks=803
   ring_min_ms=1098 decode_us=13150000 output_us=60000 decoded=352256 output=256960`; the Music
   app's 3 s call to mediad timed out.

## Verified (hardware)

| # | Fact | Source |
|---|---|---|
| 1 | The owner's EL71 is an r17 PMB8876 (SCU_CHIPID 1B11) whose boot ROM takes the bsp's unsigned preloader: no secure boot. | run 1; [uart-boot.md](uart-boot.md) fact 19 |
| 2 | The bare payload runs (hardware ID 408, 104 MHz, 16 MiB SDRAM tested) and serves the PMIC watchdog. | run 2 |
| 3 | Full FW89 boots to the UI from RAM; the JBT6K71 panel shows the UI through the DIF with pixel DMA. | run 3 |
| 4 | The PMIC is the Dialog part (0x85, model 5 revision 0) that the emulator models and the allow-list was traced on; no `pmic: refused` line. | run 3; [pmic.md](pmic.md) |
| 5 | The DSP boots with the stock stream at the overlay's address (EL71v45) in 3.7 ms. | run 3 |
| 6 | PCM through I2S to the PMIC reaches the loudspeaker: a tone at step 2 was heard. | run 3 |
| 7 | `fw89 poweroff` switches the phone off with the stock sequence (POWER = 0x14 allow-listed for the EL71, [../ramboot.md](../ramboot.md), "Ending a session"). | run 3 |
| 8 | With the backlight on and the flash and slider LED switches at the stock's rest state ([board-el71.md](board-el71.md) fact 63), no light from the camera flash or the slider LED was reported. | run 3 |
| 9 | Battery calibration from EELITE: gain 2904, offset 6218 (the S75's: 2987 / 6419). | run 3; [battery.md](battery.md) |
| 10 | FW89's NuttX tick ran about four times fast: CLOCK_REALTIME +247 s while the RTC advanced +62 s. | run 4; [timers.md](timers.md) fact 9 |

## Explanations

- **`display: jbt6k71 id 0x0000, expected 0x7114` with a working display.** The id read is FW89's
  own check: the stock EL71 never reads the panel ([display.md](display.md) fact 6). The read
  strobe is wired (DIF_RD → DISP_RD, [board-el71.md](board-el71.md) facts 41, 42). The emulator's
  JBT6K71 answers 71 14 (display.md fact 18), but the read timing and protocol come from the bsp
  (`lcd-transport.c`, `jbt6k71.c` `jbt_probe`), which doesn't claim a hardware test. So the read
  path, not the panel, is unproven on hardware: the bus timing for reads (LCDTIM1/2, fact 6) may
  be too fast for the real panel, or the panel may need another read sequence. A third
  candidate came with run 4: the 110 ms settle after the panel reset is a hal_msleep(), which
  ran about four times short ([timers.md](timers.md) fact 9), so the panel had about 28 ms. Why
  it reads 0 is open. It's harmless: FW89 only logs the mismatch and goes on, as here.
- **`dsp: PW_DOWN refused (-5, D:7CA6 = 0xffff), clock gated instead` at switch-off.** Expected:
  after a boot without the stock's modem set-up the DSP stream refuses PW_DOWN while D:7CA6 is
  negative, and FW89 gates the DSP clock instead, as the stock does ([dsp-boot.md](dsp-boot.md)
  fact 20). The emulator shows the same line.
- **Time four times fast, decode_us too large, mediad's timeout (run 4).** NuttX's tick took
  GPTU0 to count 26 MHz; on this EL71 its 10 ms reload period lasted about 2.5 ms, so every
  tick-based time ran about four times fast ([timers.md](timers.md) facts 9-11). decode_us is
  CLOCK_MONOTONIC time, so the 13.15 s are about 3.3 s of real decoding for 7.99 s of audio
  (352,256 frames at 44.1 kHz, about 41 % of the CPU); the 3 s timeout lasted about 0.75 s. STM,
  which hal_udelay() and the PMIC watchdog use, was right (fact 10). Fixed in H1: the tick now
  measures GPTU0 against STM and follows STM; the next run's two `tick:` lines say which of the
  two explanations holds.
- **`last turn-off 0x10`:** a single bit, which the stock decodes as reason 5, "undervoltage
  reg1" ([pmic.md](pmic.md), the TURNOFF_REASON facts). What ended the previous session isn't known.

## Open questions

- Why the JBT6K71 id read returns 0 on hardware (above); the next run has the full 110 ms settle.
- Why GPTU0's period was a quarter of the expected (timers.md fact 9): the `tick:` lines.
- Whether the bare payload's watchdog stop (192a18b) and `fw89 poweroff` end every session
  without a battery pull: the next start's `last turn-off` value tells which path switched off.
