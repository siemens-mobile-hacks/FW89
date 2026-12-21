# SRT tones (the stock's tone player)

## Summary

SRT is the stock firmware's own tone format and the player for it: a stream of 16-bit words with
up to three voices per note, played to the DSP's synthesizer, to the PMIC's RINGER input, or to
both. The module lives at A06E5E8A..A06E7114 in EL71v45 (Ghidra project `fid-EL71`, program
`/EL71`; the functions are named there, see "Functions"). The module also holds other players next
to it (a WAV player at A06E48C0.., a rhythm-sync player "RS" at A06E536C..); only the SRT player is
written up here.

Each fact below says how it was seen: **asm** (read from the disassembly), **decompile** (only from
the decompiler's C, the listing not read), **inference**.

**Status (2026-12-15): FW89 has the player.** `lib/srt` reads and plays a stream as the stock
does; audiod plays the stock's own tones from the image's bundled stock data through it to the ringer
(`AUDIOD_REQ_SRT`, D105). Tested on the host (synthetic streams and the stock's 42 tones) and in
the emulator (the PMIC writes and the note lengths, `test/emu/srt_test.py`). Open: the crescendo
table, the DSP command 7, the loader, and the sound itself on hardware
("Open questions").

For `0xFFF1` audiod requests [vibration](vibra.md) from powerd at strength 100 for the
converted note duration. Output stop cancels it early. The loader's event policy is still open.

The audio type 7 of the routing script's selectors is "SRT" ([audio-scripts.md](audio-scripts.md)
fact 24). Only targets 2 and 3 reach hardware outside the DSP: `pasic_RingerControl` (A04FC544)
drives CAPCOM1 CC5 on PM_RINGIN, the PWM pair that bit 2 of MONO_CONTROL holds (audio-scripts.md
facts 51, 62, D104).

Unless stated otherwise, offsets are byte offsets in the channel record: 0xA0 bytes per channel
at A8F046C0 in EL71v45 (the literal at A06E6B90; the literals at A06E66B0 and A06E6F68 hold the
same address), the channel number from FUN_a06e1b14(). **This revision corrects the earlier one**
where a listing showed otherwise: the doubles of fact 16, the direction of the crescendo (15), the
ringer's period and compare mode (21, 22), the first stock tone (S3), and FFF7/FFF9 (7).

## Where the stock's SRT tones are

| # | Fact | Source | Confidence |
|---|---|---|---|
| S1 | A stock SRT tone is stored as the four bytes `SRTF`, a 16-bit zero, a 16-bit little-endian **byte** length, then that many bytes of little-endian words. | raw bytes of `/workspace/es89/EL71v45.bin` at file offset 0x216414 (address A0216414) | read from the image |
| S2 | EL71v45 holds a table of 42 such tones, back to back, at file offsets 0x216414..0x21690C: 1272 bytes, 468 words, 8 to 44 words per tone. They contain the marker (0xFFFA), the loops (0xFFF8, 0xFFF9) and no 0xFFF6, 0xFFFB..0xFFFE: every tone ends in `FFF8 0000` (until stopped) or `FFF9 000N`. One voice throughout; words from 0x0020 to 0x2710. | `SRTF` byte search and a walk of the records by their lengths | read from the image |
| S3 | Examples (EL71v45), tone numbers from 1: **1** A0216414 `FFFA 0000 076C 0258 FFFF 0096 FFF8 0000` (a note of 600 ms and a pause of 150 ms, forever); **2** A021642C `FFFA 0000 03E8 0064 02E4 0064 ...` (a melody of 100 ms notes); **5** A02164EC `FFFA 0000 91F7 005A 92BF 005A ... FFFF 03E8 FFF8 0000`: its notes' words are above 0xFA0, which srt_play_note refuses, so the stock plays no sound for them (fact 18); **13** A02166B8 `FFFA 0000 01A9 2710 FFF9 0001` (one note of 10000 ms, then the end); **34** A0216834 `01B8 012C FFFA 0000 FFFF 25E4 01B8 0064 FFFF 0064 01B8 0064 FFF8 0000`. 0xFFFF is a pause of the length of its duration word. A duration word is a time in ms (fact 16). | hex dump; the records walked | read from the image. (The earlier revision's "A0216414 `FFFA 0000 01A9 00C8 ...`" was a misread.) |
| S4 | The same 42-tone table is in every flash of the family that was searched, at other offsets: S65 sw50 (file 0x13DE924), CX65 (0x13B0400), CX70 (0x1523E1C), M75 (0x4CD9A0), S75 (0x103358C), E71 (0x220E68), C1F0/CF130 (0x10283DC), S66 (0x9B9438). Walked and hashed in EL71v45, E71 and S75: the same 1272 bytes, sha256 `93800d6c...dd670` (the hash FW89's tools accept). The M55 and A65 flashes have no `SRTF` data. | `SRTF` search over `/workspace/fullflashes-untracked` | read from the images |
| S5 | No other `SRTF` data is in the EL71v45 image (the other two byte matches are in string tables at 0x1B1F64 and 0x12E3F80). Where a user's downloaded ringtone in SRT form would live is not known. **The loader is not found**: no code comparing `SRTF`, no data references in the project; the literal A0216414 at A0011AE9 lies in a literal pool of A0011AC0.., not in code that was followed. | `find32` searches; disassembly of A0011AC0..A0011B10 | open |
| S6 | The SRT code of EL71v45 is not the S65's or the S66's (the module A06E5E8A..A06E7114 has 110 of 2373 halfwords in common with both) and is the S75's (2025 of 2373, A0311BBA). The SGOLD players were not studied further. | `tools/re/locate.py` | read from the images |

So the SRT player and its tones are shared across the hardware family; FW89 supports the
EL71/E71 (PMB887x) boards and the S75/S68, where the tones of S2 are the stock's own.

## Format (the parser, srt_next_event A06E64F8..A06E6648)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | One call reads one event. The stream's address is +0x20, its length in words +0x24, the cursor +0x28. Cursor at length: +0x30 = 0 and return 0 (the tone ended normally). Returns 1 when a note is to play. | srt_next_event | asm |
| 2 | A note is the voice count (+0x50, 1, 2 or 3) frequency words into +0x14, +0x16, +0x18 (the unused ones 0) and one duration word into +0x1A. Fewer words left than voices + 1: +0x30 = 1, return 0 (error end). **So a lone end word at the stream's very end is an error end**, as any other cut note: a command always has its words after it. | srt_next_event at A06E651C..A06E65AC | asm |
| 3 | After the note is read, its **first** word decides: below 0xFF00 return 1. From 0xFF00 on it is `0xFFF1 + code`; code 0 (0xFFF1, the vibration motor) and 0xE (0xFFFF, nothing) return 1 as a note; codes 1..3 and 15: +0x30 = 1, return 0 (error end); codes 0xA..0xD (0xFFFB..0xFFFE): +0x30 stays 0, return 0 (normal end). The other codes are commands, followed in the same call until a note or an end. **A command is read like a note**: with v voices it takes v + 1 words and its argument is the last of them, the "duration" word (so `FFF6 x x n` with three voices). Jump table at A06E65D0 (bytes 3A 08 08 08 27 2C 1C 14 0C 09 1A 1A 1A 1A 3A 00, relative to A06E65D0). | srt_next_event | asm |
| 4 | **0xFFF6 is the voice count, not the target.** `FFF6 n` with n = 1, 2 or 3 sets +0x50 = n; other n: error end. The target (+0x31) comes from the routing (fact 11). | A06E6628 | asm |
| 5 | `FFFA` (code 9): the marker +0x2C = cursor after the command's words. | A06E65E2 | asm |
| 6 | `FFF8` (code 7): cursor = marker, always, whatever the counter (the loop runs until the tone is stopped). | A06E65E8..A06E65FC | asm |
| 7 | `FFF9 n` (code 8, A06E65E8) repeats the block **n times in all** and then ends the tone; `FFF7 n` (code 6, A06E6608) the same and goes on after the block. Counter +0x48, -1 = no block. First meeting with no block: counter = n - 2; n = 1 goes on at once (code 8 ends the tone there, code 6 plays the block's one pass, which is the current one) and n of 2 or more jumps to the marker at once (the pass in progress counts). Then, with a block: counter not 0: counter-- and jump to the marker; counter 0: counter = -1, code 8 ends the tone (normal end), code 6 goes on. So n = 3 plays the block 3 times; the words after the last `FFF9 n` (an end word, say) are never read. | srt_next_event | asm; corrects the earlier revision |
| 8 | `FFF5` (code 4): counter = -1 (a loop in progress is given up; the next FFF8 jumps once more, the next FFF7/FFF9 starts afresh). | A06E661E | asm |
| 9 | The stock tones use one voice and FFFA/FFF8/FFF9 only (S2); 0xFFF6, 0xFFF5, 0xFFF1 and 0xFFFB..0xFFFE were not seen in a stored tone. | S2 | read from the image |

## Playback

| # | Fact | Source | Confidence |
|---|---|---|---|
| 10 | Start: srt_set_buffers (A06E6ADE) takes the stream from buf1 (+8 pointer, +0xC length in bytes, halved into +0x24) or buf2; neither: error 0x1C. | srt_set_buffers | decompile |
| 11 | srt_apply_route_gain (A06E6C84) copies the route: target = param[0], +0x36 = param[2], +0x38 = param[4], +0x32 = param[6] (8000 when 0 for targets 1 and 2), target gain +0x68 = param[10] for targets 2 and 3 else param[8], +0x70 = param[12]; the DSP block's first word is 7; target 1: current gain +0x6C = target; +0x4C = the asic access id (0: error 0x16). A route change while a tone plays (its +0x94 set and +0x98 = 1) starts the crescendo again (A06E6D6C..A06E6E3A). | srt_apply_route_gain | decompile and asm |
| 12 | Init (srt_init A06E6EC0) sets +0x32 = 1, +0x34 = 7, the target gain +0x68 = table[0] (the word at A08707EC, the literal at A06E6FE0), the current gain +0x6C = config+0x48, with the config structure at A0870838 (the literal at A06E6B8C). | srt_init | asm |
| 13 | srt_start (A06E68AC): the outputs and timers off; +0x84 = 1; for a target other than 1 the crescendo's step +0x78 = 18 and the current gain = **table[18]** (the word at A0870834 = [A0870838 - 0x4C + 0x48]). The first note follows from the caller through the note handler. | srt_start | asm |
| 14 | A note (srt_on_timer_note, the message handler A06E6648 for the note timer, A06E6998..): when +0x84 is 0 the elapsed sum +0x7C is reset, else +0x84 is. The parser returns 0: end handling (fact 17). Otherwise PASIC registers 0x40 (index 0x1B, into +0x93) and 0x42 (index 0x1D, into +0x92) are read; unless the target is 1, the target gain is 0x39 or register 0x42 is already 0x04: AMPLIFIER_GAIN_0 = 0x39 (the mute code, fact 24) and MONO_CONTROL = 0x04. +0x94 = 1. | srt_on_timer_note at A06E6998..A06E6A16 | asm |
| 15 | The gain at a note: when the **current** gain (+0x6C) is **above** the target (+0x68), the crescendo starts: step = 18, current = table[18], PASIC_SetAmplifierGain(0, current), the crescendo timer +0x60 with 21 ticks; otherwise current = target and the gain is set once. So with every note: the gain is written, from the table's top or as the target. Crescendo tick (srt_on_timer_crescendo, the message A06E676C, A06E6678..): while the step is above 0 it goes down by one; current = table[step]; a value below the target becomes the target; the gain is set; while current is above target the timer is rearmed with 21 ticks, else +0x98 = 0. A note that begins while the current gain is still above the target starts the crescendo again. The stock's gain codes count the other way from loudness (0x39 is mute, fact 24), so the ramp goes from the quiet table[18] up to the target's loudness: a crescendo. **The table's 19 values are not known**: they are RAM at A08707EC..A0870838, no literal of that range is in the code but the ones named, and nothing was found that writes it. The same range lies inside the MIDI player's channel records (the table at A0870778, two records of 0x70 bytes, the literal at A06E41D0), so the two players may share that RAM; **stock-unverified**. | srt_on_timer_note A06E6A16..A06E6A56, srt_on_timer_crescendo | asm; the table open |
| 16 | The note's length: `(duration x 1300 / 6 / 1000)` as an integer (the doubles at A06E6B6C, A06E6B74, A06E6B7C are 1300.0, 6.0 and 1000.0: bytes `14 05 ..`, `06 00 ..`, `E8 03 ..`; the veneers A07FEB68..A07FEB78 are unsigned-to-double, multiply, divide and to-integer), at least 1, into the stock's timer (FUN_a0097B64, FUN_a0097AA2). **The stock's OS tick is one TDMA frame**, 60/13 = 4.615 ms ([clocks.md](clocks.md) fact 30, the "NUS-Tick" client), so the length is duration x 13/60 ticks = **duration in ms** to within a tick: 200 gives 43 ticks (198 ms), 10000 gives 2166 (9996 ms). The earlier revision read the second double as 1536 and the unit as open; both were wrong. | A06E6A5A..A06E6A7A; clocks.md fact 30 | asm; verified in the emulator by the note lengths of the stock's tones (FW89's player, `test/emu/srt_test.py`) |
| 17 | Note timer expiry (A06E6786): srt_stop_outputs (FUN_a06e5f30) stops the current outputs (the DSP block when +0x54, the ringer with pasic_RingerControl(0, 0, +0x4C) when +0x58, SetVibration(0) when +0x5C); elapsed (+0x7C and the caller's +0xC) += duration; the parser runs; a note: srt_play_note and the timer again. No note: srt_reset (A06E5FE6), and when +0x30 is 0: MONO_CONTROL restored from +0x90 for targets 2 and 3, +0x98 = 0, +0x94 = 0, a 4-byte message (id at A06E6B88) with the elapsed time; +0x30 not 0: +0x10 = 1 and event 0x17 (FUN_a07784d8) to the caller, MONO_CONTROL left as it is. Nothing in the module writes +0x90 (the register 0x42 read goes to +0x92): the intent is the MONO_CONTROL from before the tone; FW89 restores the value it read at its first note. | A06E6786..A06E6868 | asm; +0x90 stock-unverified |
| 18 | srt_play_note (A06E638A): +0x10 not 0: nothing. First word above 0xFA0 (`0x7D << 5`) and not 0xFFF1/0xFFFF: "Frequency too high", the event, no sound; the tone goes on. First word 0xFFF1: [vibra_accessory_locked](vibra.md#accessory-lock-on-el71) (A04B32AA) == 0, +0x5C = 1, SetVibration(100). First word 0xFFFF: nothing. | srt_play_note A06E63A4.. | asm |
| 19 | Target 1: +0x54 = 1, srt_build_dsp_block, `dsp_rf_adapt_legacy(-9, +0x34)`. Target 2: the same, then +0x58 = 1 and `pasic_RingerControl(freq1, 0, +0x4C)`. Target 3: +0x58 = 1 and `pasic_RingerControl(freq1, 0, +0x4C)`. Any other target: error. | srt_play_note at A06E645E..A06E64C0 | asm |
| 20 | The DSP block at +0x34 is 9 words: 7, +0x36, +0x38 (from the route), then for each voice a value and an amplitude: voice i value at +0x3A + 2i, amplitude at +0x40 + 2i. srt_build_dsp_block (A06E6064): k = volume(+0x80, 0..100, srt_set_volume) / 100.0; a frequency word at most 0x32 gives 0; otherwise value = `f((word / +0x32) x 2 pi) x k` as an integer, clamped to +/-0x7FFF (A06E6250, A06E66A8), where f = FUN_a0FBDADC (a fixed-point cosine or sine by its quadrant reduction: not identified by name), and both the value and the amplitude get that number. **The meaning of command 7 on the DSP is not written up**; FW89 has no model of it. | srt_build_dsp_block | asm; command 7 open |
| 21 | `pasic_RingerControl(freq, mode, owner)` (A04FC544, ARM): freq not 0 and mode not 1: pasic_pwm_period (A04D49C8) with the period `freq << 10` us (`lsl r1, r8, #10`), which calls capcom_pwm_set_period (A054D844), then pasic_pwm_duty (A04D4A64) with duty x 10, i.e. 500 permille, which calls capcom_pwm_set_duty (A054D9A0). freq 0 and mode not 1: FUN_a04d526c = pasic_pwm_duty(h, 0, 0): the duty 0. | A04FC544, A04D49C8, A04D4A64, A04D526C | asm |
| 22 | capcom_pwm_compute_period (A054D2AC, ARM): f = 26 000 000 (the literal at A054D814), divided by 8 when CLC has bits 16 and 17 (`tst r0, #0x30000`); prescale +0xC = 0; `n = period x f / 1e6` (the helper A0FBC694, `udiv`, with (period, f)); while `n << 10` is above 0x10000, f is halved, the prescale raised and n recomputed; the reload `0x10000 - (n << 10)` goes to T0REL and T0 (A054D304..A054D31C). A prescale above 7 with the CLC bits clear becomes prescale - 3 and CLC gets 0x30000. capcom_pwm_set_duty (A054D9A0): a duty above 990 (0x300 + 0xDE) is refused; the channel's single-event bits are cleared (SEM and SEE); the compare register = `0x10000 - duty x count / 1000` (A054DA10..A054DA58), where count = 0x10000 - T0REL; the channel's three mode bits get **7** when the duty is not 0 and 0 when it is (A054DA5C..A054DA8C). capcom_pwm_start_timer (A054D5C0): T0REL and T0 from the handle and T01CON bit 6 (T0R) for timer 0. capcom_pwm_set_period stops the timer first and, if a duty is given, calls capcom_pwm_rescale_duty (A054E1B8) after computing. The writes to base + 0x108 and + 0x10C (bits 14 and 12) are not in the CAPCOM register map of the bsp's header and were not followed. | A054D2AC..A054D354, A054D844..A054DB00, A054D5C0..A054D6C8 | asm; corrects the earlier revision (mode 3, "unclear quotient") |
| 23 | So by the stock's arithmetic a ringer note's period is `freq << 10` us: word 1 is 1.024 ms, word 0x76C (1900, tone 1's note) 1.946 s. With CLC bits 16 and 17 clear the same period comes out with a prescale 3 higher, and the driver's fallback (prescale - 3, bits set) keeps it so: the stock runs with the bits set and the module clock divided by 8. The emulator models the timer as its module clock / 2^T0I, divided by 8 unless IOC bit 2 is set, and the module clock as the input divided by the RMC field (bits 8-15): the stock's values give the stock's periods there with RMC = 1, which is what FW89's hold leaves (D104). **What the PMIC makes of a RINGIN square wave of 0.5 Hz to 30 Hz is a question for the hardware**: the stock's tones' words 0x20..0x20B4 are periods of 33 ms to 8.4 s by this arithmetic. | facts 21, 22; `qemu/hw/arm/pmb887x/capcom.c`, `mod.c` | inference; unverified on hardware |
| 24 | The PMIC's AMPLIFIER_GAIN_0 code 0x39 is mute: the stock's own boot mutes with it (HAL's `hal_pmic_audio_init` from the stock's init, [pmic.md](pmic.md)) and the larger codes are the quieter. | hal/src/pmic/pmic_audio.c, doc/hw/pmic.md | from stock code |
| 25 | Stop (srt_stop A06E6934): srt_reset, a message (id 0x25B6 + 2) with +0x88, MONO_CONTROL from +0x90 for targets 2 and 3. srt_stop_timers (A06E686A): the two timers stopped and the buffers freed. | A06E686A, A06E6934 | decompile and asm |

## Functions (named in the Ghidra project `fid-EL71`, program `/EL71`, saved)

| Address | Name | Evidence |
|---|---|---|
| A06E5E8A | srt_register_stream | the two-entry table at A8F046B0 (the literal at A06E6118) |
| A06E5EC4 | srt_set_volume | +0x70 = the level, 0..100 |
| A06E5EFA | srt_trace | the "SRT - ..." strings (A06E6110) |
| A06E5F08 | srt_clear_dsp_voices | zeroes +0x3A..+0x44 |
| A06E5F30 | srt_stop_outputs | fact 17 |
| A06E5FE6 | srt_reset | fact 17 |
| A06E6064 | srt_build_dsp_block | fact 20 |
| A06E638A | srt_play_note | facts 18-19 (named before) |
| A06E64F8 | srt_next_event | facts 1-9 |
| A06E6648 | srt_on_timer_crescendo | facts 14-17: the handler of both timers (named before) |
| A06E686A | srt_stop_timers | fact 25 |
| A06E68AC | srt_start | fact 13 |
| A06E6934 | srt_stop | fact 25 |
| A06E6998 | (inside srt_on_timer_crescendo's range in the project) | the note handler, fact 14 |
| A06E6ADE | srt_set_buffers | fact 10 |
| A06E6C84 | srt_apply_route_gain | fact 11 (named before) |
| A06E6EC0 | srt_init | fact 12 |
| A06E6F5C | srt_hisr | "SRT - HISR was called. Not used in this player" |
| A04D49C8 | pasic_pwm_period | fact 21 |
| A04D4A64 | pasic_pwm_duty | fact 21 |
| A04FC544 | pasic_RingerControl, A04FBE78 PASIC_SetAmplifierGain, A04FCBA8 PASIC_MonoControl | named before |

## FW89's code

- `lib/srt` (`lib/srt/include/srt/srt.h`): `srt_next()` is the parser of facts 1-9; `srt_record_at()`
  and `srt_table()` read a stored tone and the table (S1, S2); `srt_player_*` is the player of
  facts 13-25 as a state machine with a driven clock (`srt_player_clock()`, in ms of the stock's
  tick) and the outputs as callbacks (`struct srt_out`: the PMIC's 0x40 and 0x42 read and written,
  the ringer note, the motor, the DSP block of command 7, the end). No I/O, no `hal/`: the host
  tests drive it. No crescendo unless the route gives the table (the binding gives none, fact 15).
- `hal/ringin.h`: the bit 2's resource on CAPCOM1 CC5 (D104) with the stock's arithmetic of fact
  22 register for register.
- `platform/dsp/srt.c` (`audio_route_srt_table()`, `audio_route_srt_*()`): the image's own copy
  of the table and the outputs on the stock's paths: the PMIC's registers 0x40 and 0x42 through
  `hal_pmic_script_write()` and `hal_pmic_read()`, the ringer through `hal_ringin_note()`.
- `services/audiod`: `AUDIOD_REQ_SRT` plays one of the tones by number (D105, [audiod.md](../audiod.md));
  `fw89 audio srt N [TARGET]` from the console.
- The image carries the table (entry `srt-tones`, type 5, of its bundled index), which
  `tools/embedded_audio.py` copies from the base at build time when its hash is S4's (D105,
  D124); flash map 5 has no stock region in the flash (D136).

Tests: `test/host/lib/test_srt.c` (the parser on synthetic streams; the player's output sequences
and times; with `FW89_FULLFLASH_EL71`, all 42 stock tones read and played: every one ends or
loops, and tone 5 never sounds) and `test/emu/srt_test.py` (check.sh tier 4: the PMIC writes in
the stock's order and the stock's note lengths on the EL71 debug image).

## Open questions

- **The crescendo table** (fact 15): its 19 codes, and whether a stock ringtone uses the ramp at
  all. Until it is read out of a running stock (RAM at A08707EC), FW89 sets the target gain at
  once.
- **DSP command 7** (fact 20): the synthesizer's tone format behind the 9-word block. FW89's
  player builds the block (the route's words and each voice's frequency word, unshaped) and
  offers it to a callback that the binding leaves out: a tone for target 1 or 2 is silent on the
  synthesizer.
- **The loader** (S5): which code selects a tone from the table for which event (an incoming
  call, the alarms, the key tones). FW89's request takes the number.
- **The ringer's pitch on hardware** (fact 23): the emulator does not trace the PWM and does not
  model what the PMIC's ringer does with so slow a square wave; only a phone can tell.
- The S68's base was not checked for the table (S4); the E71, S75 and S68 images were not built
  with the player.
