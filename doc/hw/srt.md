# SRT tones (the stock's tone player)

## Summary

SRT is the stock firmware's own tone format and the player for it: a stream of 16-bit words with
up to three voices per note, played to the DSP's synthesizer, to the PMIC's RINGER input, or to
both. The module lives at A06E5E8A..A06E7114 in EL71v45 (Ghidra project `fid-EL71`, program
`/EL71`, read-only headless runs on 2026-12-15). The module also holds other players next to it
(a WAV player at A06E48C0.., a rhythm-sync player "RS" at A06E536C..); only the SRT player is
written up here.

Each fact below says how it was seen: **asm** (read from the disassembly), **decompile** (only
from the decompiler's C, the listing not read), **inference**.

**Status: FW89 has no SRT player.** What exists is the RINGIN primitive (`hal/ringin.h`) and a
tokenizer (`lib/srt`) whose command meanings are partly wrong (see "FW89's code"). The work
stopped after the reverse engineering below; what a follow-up has to do is in "Remaining work".

The audio type 7 of the routing script's selectors is "SRT" ([audio-scripts.md](audio-scripts.md)
fact 24). Only targets 2 and 3 reach hardware outside the DSP: `pasic_RingerControl` (A04FC544)
drives CAPCOM1 CC5 on PM_RINGIN, the PWM pair that bit 2 of MONO_CONTROL holds (audio-scripts.md
facts 51, 62).

Unless stated otherwise, offsets are byte offsets in the channel record: 0xA0 bytes per channel
at A8F046C0 in EL71v45 (the literal at A06E6B90; the literals at A06E66B0 and A06E6F68 hold the
same address, the one at A06E6118 holds A8F046B0, which the code adds 0x10 to), the channel
number from FUN_a06e1b14().

## Where the stock's SRT tones are

| # | Fact | Source | Confidence |
|---|---|---|---|
| S1 | A stock SRT tone is stored as the four bytes `SRTF`, a 16-bit zero, a 16-bit little-endian **byte** length, then that many bytes of little-endian words. | raw bytes of `/workspace/es89/EL71v45.bin` at file offset 0x216414 (address A0216414) | read from the image |
| S2 | EL71v45 holds a table of 42 such tones, back to back, at file offsets 0x216414..0x21690C: 468 words in all, 2 to 44 words per tone, words from 0x0020 to 0x2710. They contain the marker (0xFFFA), the loops (0xFFF8, 0xFFF9) and no 0xFFF6, 0xFFFB..0xFFFE: every tone ends in `FFF8 0000` (until stopped) or `FFF9 000N`. | `SRTF` byte search and a structural walk of the table (`srtf_walk.py`, handoff) | read from the image; the per-tone classification of the walk script is unreliable, the content was read from hex dumps |
| S3 | Examples (EL71v45): A0216414 `FFFA 0000 01A9 00C8 FFFF 00C8 FFF8 0000` (one note and a pause, forever); A02166B8 `FFFA 0000 01A9 2710 FFF9 0001` (note, end at once); A02165AC: `07B8 0029 08A9 0027 0749 0033 07B8 0087 FFFF 00D2 07B8 002D 08A9 0034 0749 0028 07B8 00C7 FFFF 0320 ...`, then `FFFF 1388 FFF8 0000` (a melody). 0xFFFF is a pause of the length of its duration word. | hex dump | read from the image |
| S4 | The same 42-tone table is in every flash of the family that was searched, at other offsets: S65 sw50 (file 0x13DE924), CX65 (0x13B0400), CX70 (0x1523E1C), M75 (0x4CD9A0), S75 (0x103358C), E71 (0x220E68), C1F0/CF130 (0x10283DC), S66 (0x9B9438); the table was walked in S65 sw50, S65 25.10, CX65, S75 and E71 and is the same 42 tones there (same sizes and word range), the others were not walked. The M55 and A65 flashes have no `SRTF` data (only five occurrences of the bytes in code). | `SRTF` search over `/workspace/fullflashes-untracked` | read from the images; per-device offsets are the first of a run, the exact one for a given flash is the first `SRTF` above 0x100000 |
| S5 | No other `SRTF` data is in the EL71v45 image (the other two byte matches are in string tables at 0x1B1F64 and 0x12E3F80): the image's FFS area holds no further SRT tones. Where a user's downloaded ringtone in SRT form would live (the stock's flex memory, written at run time) is not known. | `SRTF` search | read from the image |
| S6 | The table is preceded by a list of 32-bit pairs (size, address) at A02163A0.. (e.g. `0x1AC, A01E3402`), whose addresses are odd and unresolved; one code literal A0216414 sits at A0011AE9 and one at A0216ABC (inside the table region). **The loader is not found**: no code comparing `SRTF`, no data references in the project. | `find32` searches (handoff `el71-xrefs.txt`) | open |

So the SRT player and its tones are shared across the hardware family (SGOLD and later); FW89
supports the EL71/E71 (PMB887x) boards, where the tones of S2 are the stock's own. The S65/S66
(SGOLD) comparison of the player code itself was **not done** (the S66 project was not opened);
the tones are the same data (S4). Reference only for the S65/S66 family.

## Format (the parser FUN_a06e64F8, A06E64F8..A06E6648)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | One call reads one event. The stream's address is +0x20, its length in words +0x24, the cursor +0x28. Cursor at length: +0x30 = 0 and return 0 (the tone ended normally). Returns 1 when a note is to play. | FUN_a06e64f8 | asm |
| 2 | A note is the voice count (+0x50, 1, 2 or 3) frequency words into +0x14, +0x16, +0x18 (the unused ones 0) and one duration word into +0x1A. Fewer words left than voices + 1: +0x30 = 1, return 0 (error end). | FUN_a06e64f8 | asm |
| 3 | After the note is read, its **first** word decides: below 0xFF00 return 1. From 0xFF00 on it is `0xFFF1 + code`; code 0 (0xFFF1, the vibration motor) and 0xE (0xFFFF, nothing) return 1 as a note; codes 1..3 and 15 and up: +0x30 = 1, return 0 (error end); codes 0xA..0xD (0xFFFB..0xFFFE): +0x30 = 0, return 0 (normal end). The other codes are commands, processed in the same call until a note or an end. Jump table at A06E65D0 (halfwords, relative to A06E65D0). | FUN_a06e64f8 | asm |
| 4 | **0xFFF6 is the voice count, not the target.** `FFF6 n` with n = 1, 2 or 3 sets +0x50 = n; other n: error end. The target (+0x31) comes from the routing (fact 20). | FUN_a06e64f8 at A06E6628 | asm; corrects the earlier fact 4 and the tokenizer |
| 5 | `FFFA` (code 9): the marker +0x2C = cursor after the command word. | A06E65E2 | asm |
| 6 | `FFF8` (code 7): cursor = marker, always (the loop runs until the tone is stopped). | A06E65F8 | asm |
| 7 | `FFF9 n` (code 8) repeats the block **n** times and then ends the tone; `FFF7 n` (code 6) the same but goes on after the block. Counter +0x48, -1 = no block. With no block: counter = n - 2; n = 1: code 8 ends the tone at once (return 0), code 6 goes on without looping. With a block: counter not 0: counter--, jump to the marker; counter 0: counter = -1 and code 8 returns 0 (normal end), code 6 goes on. So n = 3 plays the block 3 times. | A06E65E8 (code 8), A06E6608 (code 6) | asm; corrects the earlier fact 4 |
| 8 | `FFF5` (code 4): counter = -1 (a loop in progress is given up; the next FFF8 jumps once more, the next FFF7/FFF9 starts afresh). | A06E661E | asm |
| 9 | The stock tones use one voice and FFFA/FFF8/FFF9 only (S2); 0xFFF6, 0xFFF5, 0xFFF1 and 0xFFFB..0xFFFE were not seen in a stored tone. | S2 | read from the image |

## Playback

| # | Fact | Source | Confidence |
|---|---|---|---|
| 10 | Start: FUN_a06e6ade(buf1, buf2) takes the stream from buf1 (+8 pointer, +0xC length in bytes, halved into +0x24) or buf2; neither: error 0x1C. | FUN_a06e6ade | decompile |
| 11 | srt_apply_route_gain(param) copies the route: target = param[0], +0x36 = param[2], +0x38 = param[4], +0x32 = param[6] (8000 when 0 for targets 1 and 2), target gain +0x68 = param[10] for targets 2 and 3 else param[8], +0x70 = param[12]; the DSP block's first word is 7; target 1: current gain +0x6C = target; +0x4C = the asic access id (0: error 0x16). | srt_apply_route_gain A06E6C84 | decompile |
| 12 | Init (FUN_a06e6EC0) sets +0x32 = 1, +0x34 = 7, the current gain +0x6C = config+0x48 and the target gain +0x68 = config+0, with the config structure at A0870838 (RAM). | FUN_a06e6EC0 | asm |
| 13 | A note (FUN_a06e6998): when +0x84 is 0 the elapsed sum +0x7C is reset, else +0x84 is. The parser returns 0: end handling. Otherwise PASIC registers 0x40 (index 0x1B, into +0x93) and 0x42 (index 0x1D, into +0x92) are read; unless the target is 1, the target gain is 0x39 or register 0x42 is already 0x04: AMPLIFIER_GAIN_0 = 0x39 and MONO_CONTROL = 0x04. +0x94 = 1. | FUN_a06e6998 at A06E6998..A06E6A16 | asm |
| 14 | Crescendo start: when the target gain (+0x68) is above the current one (+0x6C): step +0x78 = 18, current = config+0x48, PASIC_SetAmplifierGain(0, current), timer +0x60 rearmed with 21. Otherwise current = target and the gain is set once. Then srt_play_note and the note timer (+0x04, callback A06E6B84) with the note's length. | FUN_a06e6998 at A06E6A16..A06E6A7A | asm |
| 15 | Crescendo tick (srt_on_timer_crescendo A06E6648, message A06E676C): while +0x78 is above 0 it goes down by one; current = table[+0x78], the table of 19 32-bit values at A08707EC (RAM; `A0870844 - 0x58`); a value below the target becomes the target; the gain is set; while current is above target the timer is rearmed with 21, else +0x98 = 0. **The table's values and the unit of 21 are not known** (RAM, run time). | A06E6648 at A06E6678..A06E6784 | asm |
| 16 | The note's length: `(duration x 1300.0 / 1536.0 / 1000.0)` as an integer (doubles at A06E6B6C, A06E6B74, A06E6B7C; the helpers A0FBB6E8 and A0FBB9B4 have the shape of uint-to-double and double division), at least 1, into NU_Reset_Timer (FUN_a0097B64, FUN_a0097AA2). With duration 0xC8 = 200 this is 0, i.e. 1 tick, which cannot be a note; **the unit is open** (the decompiler shows no other factor; whether the stock's timer tick or the doubles differ at run time was not checked). | A06E6A5A..A06E6A7A | asm; unit open |
| 17 | Note timer expiry (message A06E6768): FUN_a06e5f30 stops the current outputs (the DSP block when +0x54, the ringer with pasic_RingerControl(0) when +0x58, SetVibration(0) when +0x5C); elapsed (+0x7C and the caller's +0xC) += duration; the parser runs; a note: srt_play_note and the timer again. No note: FUN_a06e5fe6, and when +0x30 is 0: MONO_CONTROL restored from +0x90 for targets 2 and 3, +0x98 = 0, +0x94 = 0, a 4-byte message (id at A06E6B88) with the elapsed time; +0x30 not 0: +0x10 = 1 and event 0x17 (FUN_a07784d8) to the caller. | A06E6786..A06E6868 | asm |
| 18 | srt_play_note (A06E638A): +0x10 not 0: nothing. First word above 0xFA0 and not 0xFFF1/0xFFFF: error path (event, no sound). First word 0xFFF1: FUN_a04b32aa() == 0 (vibration allowed), +0x5C = 1, SetVibration(100). First word 0xFFFF: nothing. Otherwise the three words must be at most 0xFA0 (4000): | srt_play_note | asm |
| 19 | Target 1: +0x54 = 1, FUN_a06e6064, `dsp_rf_adapt_legacy(-9, +0x34)`. Target 2: the same, then +0x58 = 1 and `pasic_RingerControl(freq1, 0, +0x4C)`. Target 3: +0x58 = 1 and `pasic_RingerControl(freq1, 0, +0x4C)` (a fourth argument of 0xA0 in the decompile is not in the asm). Any other target: error. | srt_play_note at A06E645E..A06E64C0 | asm |
| 20 | The DSP block at +0x34 is 9 words: 7, +0x36, +0x38 (from the route), then for each voice a value and an amplitude: voice i value at +0x3A + 2i, amplitude at +0x40 + 2i. FUN_a06e6064: k = volume(+0x80, 0..100, FUN_a06e5ec4) / 100.0; a frequency word at most 0x32 gives 0; otherwise value = `f((word / +0x32) x 2 pi) x k` as an integer, clamped to +/-0x7FFF (A06E6250, A06E66A8), where f = FUN_a0FBDADC (**not identified**; the shape of a sine), and both the value and the amplitude get that number. | FUN_a06e6064 | asm; f unidentified. The meaning of command 7 on the DSP is not written up |
| 21 | `pasic_RingerControl(freq, mode, owner)` (A04FC544), freq not 0 and mode not 1: period `freq << 10` us (FUN_a04d49c8 -> capcom_pwm_set_period A054D844) and duty 0x32 (FUN_a04d4a64 -> capcom_pwm_set_duty(h, 500, 0) A054D9A0). freq 0: duty 0. | A04FC544, A04D49C8, A04D4A64, A054D9A0 | decompile |
| 22 | capcom_pwm_compute_period (A054D2AC): f = 26000000, divided by 8 when CLC already has bits 16 and 17; then while `n x 1024` is at least 0x10001, f is halved and the prescale (+0xC) raised, n being the period's ticks at f; the reload is `0x10000 - n x 1024`; a prescale above 7 with CLC lacking the bits becomes prescale - 3 and CLC gets 0x30000. capcom_pwm_set_duty: the compare register = reload + `1000 / (duty x n x 1024)`-style quotient (decompile unclear), and the compare mode of the channel is 7 when the duty is not 0, else 0. | A054D2AC, A054D9A0 | decompile only; the listing was not read. **Not reproduced**; FW89's `hal_ringin_note` uses mode 3 and a fixed prescaler (stock-unverified) |
| 23 | So a ringer note's pitch follows `freq << 10` us of period: word 1 is 1.024 ms, word 4 is 4.096 ms. The stock tones' words are 0x20..0x20B4 for the scales and up to 0x9C4 (2500) for melodies. | facts 21, S2 | inference |

## FW89's code

- `hal/ringin.h`: `hal_ringin_hold()`, `hal_ringin_release()` (bit 2's resource, D104) and
  `hal_ringin_note(note)` (facts 21, 22; compare mode and prescaler stock-unverified).
- `lib/srt` (`lib/srt/include/srt/srt.h`, `lib/srt/src/srt.c`): the tokenizer, host-tested on
  synthetic streams only (`test/host/lib/test_srt.c`). **Known wrong against facts 4, 7, 8**: it
  takes 0xFFF6 as the target command (it is the voice count), reports 0xFFF8/0xFFF9 as jumps for
  the caller to count, and does not implement the counter of fact 7. It was left as it is, as a
  change could not be tested before the work stopped.

## Remaining work (the player)

1. Correct `lib/srt` to facts 4..9 (voice count, the loop counter inside the reader: one call
   yields a note or an end, as the stock's parser does) and its host tests.
2. Resolve, or mark stock-unverified: the note length's unit (fact 16), the crescendo table and
   its tick (fact 15), the ringer PWM's compare mode and prescaler (fact 22), and the DSP
   command 7 (fact 20). The length can be measured on the stock in the emulator from a tone of
   S2: A02166B8 and its neighbours have known durations.
3. Write the player (a state machine with a fake clock, in `lib/`): start(stream, route), the
   note timer, the crescendo steps, loop/repeat/end, vibra, the three targets; the output through
   callbacks (ringer note on/off, gain, mono control, vibra, DSP block) so that it stays free of
   `hal/` (services may not include `hal/`, commit cdbc9d52).
4. Bind the outputs on the stock's paths: `hal_ringin_note` for the ringer (and make it
   stock-exact, fact 22), `hal_pmic_script_write` for registers 0x40/0x42, the vibration motor,
   and the DSP pipe for command 7 where FW89 has the equivalent (`platform/dsp`).
5. Get the tones: no Siemens data is committed (AGENTS.md); a test reads the table of S1/S2 from
   the user's fullflash at run time (`FW89_FULLFLASH_EL71`, offset 0x216414 for v45) with the
   walk script, as other tests read the DSP streams.
6. Wire the player into FW89's tone entry point (the key click's path in `services/audiod`, commit
   cdbc9d52) so that a stock tone plays end to end; find the loader (S6) to learn which tone the
   stock plays for which event.
7. Tests: host tests of parser and player on synthetic streams and on the real table; an emulator
   test of the RINGIN PWM if the emulator's `bsp/unit/pmic-d1094xx/ringer.c` observes it (not
   checked); registered in `scripts/check.sh`.

## Handoff (on disk, not committed)

Under `/workspace/FW89/tmp/gh-readonly/`:

- `el71-srt.txt`, `el71-srt-a.txt`, `el71-srt-c.txt`, `el71-pasic.txt`, `el71-pwm.txt`,
  `el71-pwm-low.txt`, `el71-capcom.txt`: the earlier decompiles.
- `mine/SrtDump.java` (read-only headless script: `func:`, `callers:`, `xrefs:`, `data:`, `asm:`,
  `find32:` requests), `mine/gh.sh` (its runner; the script directory must be a directory of
  its own, as Ghidra compiles a whole script directory into one bundle, and `-process` takes the
  bare program name `EL71`), `mine/x*.args` (the requests), `mine/el71-xrefs.txt`,
  `mine/el71-asm1.txt`..`mine/el71-asm6.txt` (the listings and decompiles the facts come from),
  `mine/el71-srtf-walk.txt`.
- `mine/srtscan/scan.py` (the first command-word scan), `mine/srtscan/srtf_walk.py` (walks an
  `SRTF` table; its end classification per tone is still wrong for notes after 0xFFFF).
