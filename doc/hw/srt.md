# SRT tones (the stock's tone player)

## Summary

SRT is the stock firmware's own tone format and the player for it: a stream of 16-bit words with
up to three voices per note, played to the DSP's synthesizer, to the PMIC's RINGIN input, or to
both. The module lives at A06E4800..A06E9000 in EL71v45 (Ghidra project fid-EL71, program `/EL71`,
decompiled read-only on 2026-12-15; nothing below comes from transcription, only facts). The
audio type 7 of the routing script's selectors is "SRT" ([audio-scripts.md](audio-scripts.md)
fact 24), and the `45` on pipe 1 and the later `40` write and `FFF7` JTAB that the stock sends
around its system tones come from this player (fact 27).

Only targets 2 and 3 reach hardware outside the DSP: `pasic_RingerControl` (A04FC544) drives
CAPCOM1 CC5 on PM_RINGIN, the PWM pair that bit 2 of MONO_CONTROL holds (audio-scripts.md facts
51, 62), with `MONO_CONTROL = 0x04` and `AMPLIFIER_GAIN_0` as the level. That is the stock's
RINGIN tone at boot ([board-s75.md](board-s75.md) fact 50: `42 = 04`, `40 = 1C` then `24`).

**FW89 has no SRT player yet.** This document is the write-up the code is to come from; what
exists is the RINGIN primitive (`hal/ringin.h`, D104) and a tokenizer for the word stream
(`lib/srt`, host-tested on synthetic streams only).

Unless stated otherwise, "the player" is the state at `PTR_DAT_a06e66b0 + channel * 0xA0`, one
record per channel (`FUN_a06e1b14()` gives the channel).

## Facts

### Format (the parser, FUN_a06e64f8)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | The stream is an array of 16-bit words (the record's +0x20 is its address, +0x24 its length in words, +0x28 the cursor). FUN_a06e64f8 reads one event per call and returns 1 when a note is to play, 0 otherwise. | FUN_a06e64f8 | from stock code |
| 2 | A note begins with its voice count, 1, 2 or 3 (the byte at the record's +0x50, set by command 4006), followed by as many frequency words and one duration word (+0x14, +0x16, +0x18 and +0x1A). Missing words end the tone (+0x30 = 1). | FUN_a06e64f8 | from stock code |
| 3 | A word from 0xFF00 on is not a frequency. 0xFFF1 and 0xFFFF are skipped; 0xFFFB..0xFFFE end the tone (return 0); anything else in that range ends it as an error. | FUN_a06e64f8 (`freq1 - DAT_a06e66b4`, DAT_a06e66b4 = 0xFFF1 in EL71v45 at file offset 0x6E66B4) | from stock code |
| 4 | Commands take the next word as their argument: 0xFFF6 sets the target (+0x31: 1 DSP, 2 DSP and ringer, 3 ringer; other values end the tone); 0xFFF7 starts a repeat block (the argument is the count, 1 and 0xFFF1 mean "forever": +0x48 = -1, else count - 2); 0xFFFA sets a marker (+0x2C = cursor); 0xFFF8 and 0xFFF9 go back to the marker (+0x28 = +0x2C), 0xFFF8 counting the repeats down and giving up at 0; 0xFFF5 ends the block (+0x48 = -1). | FUN_a06e64f8 | from stock code; the decompiler's control flow around 0xFFF7..0xFFF9 is partly unclear |
| 5 | The first frequency decides what plays (srt_play_note A06E638A): below 0xFF00 it is a tone, when all three frequencies are; 0xFFF1 is the vibration motor (SetVibration(100)); 0xFFFF plays nothing. | A06E638A; the decompiler shows the tone's bound as `0xFA1`, which contradicts fact 3: open | from stock code |

### Playback (FUN_a06e6998, the timer FUN_a06e6934, srt_play_note A06E638A)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 6 | On a note FUN_a06e6998 reads back PASIC registers 0x40 and 0x42 (indices 0x1B and 0x1D), and unless the target is 1, the gain is 0x39 or 0x42 is already 0x04, sets AMPLIFIER_GAIN_0 to 0x39 and MONO_CONTROL to 0x04 (RINGIN). | FUN_a06e6998 | from stock code |
| 7 | The ringer gain comes from a crescendo: the record's +0x68 is the level, +0x6C the one in hand; when the level is above it, a timer (0x12 ticks, callback PTR_DAT_a06e6bc4) raises it one step at a time (srt_on_timer_crescendo A06E6648); then PASIC_SetAmplifierGain(0, gain). | FUN_a06e6998, A06E6648 | from stock code |
| 8 | The note's length: the duration word goes through a float product (DAT_a06e6b6c..a06e6b80, `thunk_FUN_a0fbb6e8`) into a timer (thunk_FUN_a0097b64, callback A06E6B84). On expiry FUN_a06e6934 posts a MOPI message (8 bytes) and, for targets 2 and 3, restores MONO_CONTROL from the record's +0x90. The unit of the duration word is **not known**: the four DAT words read as 0.0 from the flash, so they are initialised at run time. | FUN_a06e6998, FUN_a06e6934 | from stock code; unit open |
| 9 | Target 1 (DSP): FUN_a06e6064 computes each voice's value from the frequency word and a fixed-point factor (DAT_a06e6238, the record's +0x80) and clamps to ±0x7FFF, then `dsp_rf_adapt_legacy(-9, words at +0x34)` sends it. Targets 2 and 3 call `pasic_RingerControl(freq1, 0, owner, gain)` as well (3 with a further 0xA0 argument). | A06E638A, A06E6064 | from stock code; the DSP command's words not decoded |
| 10 | `pasic_RingerControl(freq, mode, owner)` (A04FC544), freq not 0 and mode not 1: the PWM's period becomes `freq << 10` us (FUN_a04d49c8 -> capcom_pwm_set_period A054D844) and, from state 3 on, the duty 0x32 = 50 % (FUN_a04d521c -> FUN_a04d4a64 -> capcom_pwm_set_duty(h, 500, 0) A054D9A0); then the registered callback gets 0x19. freq 0 stops the tone (duty 0). | A04FC544, A04D49C8, A04D4A64, A054D9A0 | from stock code |
| 11 | So a ringer note's pitch is `freq << 10` us of period: word 1 is 1.024 ms (977 Hz), word 4 is 4.096 ms (244 Hz). Whether the words are meant as such a period index was not checked against a real SRT. | fact 10 | inference |
| 12 | capcom_pwm_set_duty takes per mille (0x300 = 100 %), capcom_pwm_compute_period halves the 26 MHz module clock (DAT_a054d814 = 26000000) until the period fits 256 ticks of 1024 counts, and counts the prescaler; above 7 it drops by 3 and sets bits 16 and 17 of CLC. | A054D2AC, A054D9A0 | from stock code; the exact register result not reproduced |

## Open questions

- Where SRT streams live. None was found in EL71v45's code: a scan for the target command 0xFFF6
  (and 0x0FA6) followed by 1..3 found only ARM literal pools near A0883128. The stock's tones may
  be in the FFS (its flex memory), in a package loaded into RAM, or built on the fly by the
  callers that fill the record's +0x20 (the module's callers were not decompiled). The stock's
  boot tone is at 9.85 s on the S75 and about the same on the EL71; a RAM dump of a stock boot
  at that moment would show the stream.
- The duration word's unit and the crescendo's timer period (fact 8, 7).
- The bound in fact 5, and the repeat semantics of 0xFFF7..0xFFF9.
- The DSP command of target 1.

## FW89's code

- `hal/ringin.h`: `hal_ringin_hold()`, `hal_ringin_release()` (bit 2's resource, D104) and
  `hal_ringin_note(note)` (facts 10, 11; compare mode stock-unverified).
- `lib/srt` (`lib/srt/include/srt/srt.h`): the tokenizer of facts 1..5 to events; host tests in
  `test/host/lib/test_srt.c` on synthetic streams, as no stock stream is known.
