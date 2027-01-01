# SRT tones (the stock's tone player)

The stock's own tone format, the 42 tones it ships, its player, and FW89's copy of that player.

## Summary

SRT is the stock firmware's own tone format and the player for it: a stream of 16-bit words with up to
three voices per note, each a frequency in Hz, played by the DSP's tone generator, by the PMIC's
ringer, or by both. The module lies at A06E5E8A..A06E7114 in EL71v45 (Ghidra program `/EL71`, see
"Functions"). Other players lie next to it (WAV at A06E48C0, the rhythm player "RS" at A06E536C).

Each fact says how it was seen: **asm** (read from the disassembly), **decompile** (only from the
decompiler's C), **inference**.

FW89 plays the stock's tones as the stock does, to the ringer or the DSP ("FW89's code").
Vibration notes (`0xFFF1`) go to powerd at strength 100 for the note's length ([vibra.md](vibra.md)).

Offsets are byte offsets in the channel record: 0xA0 bytes per channel at A8F046C0.

## Where the stock's SRT tones are

| # | Fact | Source | Confidence |
|---|---|---|---|
| S1 | A stock SRT tone is stored as the four bytes `SRTF`, a 16-bit zero, a 16-bit little-endian **byte** length, then that many bytes of little-endian words. | raw bytes of `/workspace/es89/EL71v45.bin` at file offset 0x216414 (address A0216414) | read from the image |
| S2 | EL71v45 holds a table of 42 such tones, back to back, at file offsets 0x216414..0x21690C: 1272 bytes, 468 words, 8 to 44 words per tone. They contain the marker (0xFFFA), the loops (0xFFF8, 0xFFF9) and no 0xFFF6, 0xFFFB..0xFFFE: every tone ends in `FFF8 0000` (until stopped) or `FFF9 000N`. One voice throughout; words from 0x0020 to 0x2710. | `SRTF` byte search and a walk of the records by their lengths | read from the image |
| S3 | Examples (EL71v45), tone numbers from 1: **1** A0216414 `FFFA 0000 076C 0258 FFFF 0096 FFF8 0000` (a note of 600 ms and a pause of 150 ms, forever); **2** A021642C `FFFA 0000 03E8 0064 02E4 0064 ...` (a melody of 100 ms notes); **5** A02164EC `FFFA 0000 91F7 005A 92BF 005A ... FFFF 03E8 FFF8 0000`: its notes' words are above 0xFA0, which srt_play_note refuses, so the stock plays no sound for them (fact 18); **13** A02166B8 `FFFA 0000 01A9 2710 FFF9 0001` (one note of 10000 ms, then the end); **34** A0216834 `01B8 012C FFFA 0000 FFFF 25E4 01B8 0064 FFFF 0064 01B8 0064 FFF8 0000`. 0xFFFF is a pause of the length of its duration word. A duration word is a time in ms (fact 16). | hex dump; the records walked | read from the image. |
| S4 | The same 42-tone table is in every flash of the family that was searched, at other offsets: S65 sw50 (file 0x13DE924), CX65 (0x13B0400), CX70 (0x1523E1C), M75 (0x4CD9A0), S75 (0x103358C), E71 (0x220E68), C1F0/CF130 (0x10283DC), S66 (0x9B9438). Walked and hashed in EL71v45, E71 and S75: the same 1272 bytes, sha256 `93800d6c...dd670` (the hash FW89's tools accept). The M55 and A65 flashes have no `SRTF` data. | `SRTF` search over `/workspace/fullflashes-untracked` | read from the images |
| S5 | **From a tone's number to its stream:** a table at A0219270, 16 bytes for each tone number 1 to 0x76 (`SAE_T_Prv_GetMelody` A0636EA8): the number of passes, the tone number, the kind (2 a single-voice SRT, 3 a three-voice SRT, 4 and 5 MIDI, 1, 7, 8 and A others) and a pointer to {address, length}. The 42 tones of S2 are of kind 2; the three-voice ones (kind 3) lie behind them. The firmware also knows SRT as a file type with the extension `.srt` (A0D2B7A0, A0855C5A). | tables read | read from the image |
| S6 | The SRT code of EL71v45 is not the S65's or the S66's (the module A06E5E8A..A06E7114 has 110 of 2373 halfwords in common with both) and is the S75's (2025 of 2373, A0311BBA). The SGOLD players: "The player on SGOLD". | `tools/re/locate.py` | read from the images |
| S7 | **A tone in a file of its own has no zero and no length:** the four bytes `SRTF`, then the words up to the file's end, on some with zeros behind the last command. Most start with the marker (`FFFA 0001`), `Popsicle.srt` with a note, `SilentMovie.srt` on the CX65, CX70 and M65 with a frequency the stock refuses (0xFAA4), which is a pause in FW89. All end in `FFF9 000N`. | `/Sounds/*.srt` of S66v34, ME75v22, CX70v56, M65v58 and CX65v50, read with sieffsimg | read from the files |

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
| 7 | `FFF9 n` (code 8, A06E65E8) repeats the block **n times in all** and then ends the tone; `FFF7 n` (code 6, A06E6608) the same and goes on after the block. Counter +0x48, -1 = no block. First meeting with no block: counter = n - 2; n = 1 goes on at once (code 8 ends the tone there, code 6 plays the block's one pass, which is the current one) and n of 2 or more jumps to the marker at once (the pass in progress counts). Then, with a block: counter not 0: counter-- and jump to the marker; counter 0: counter = -1, code 8 ends the tone (normal end), code 6 goes on. So n = 3 plays the block 3 times; the words after the last `FFF9 n` (an end word, say) are never read. | srt_next_event | asm |
| 8 | `FFF5` (code 4): counter = -1 (a loop in progress is given up; the next FFF8 jumps once more, the next FFF7/FFF9 starts afresh). | A06E661E | asm |
| 9 | The stock tones use one voice and FFFA/FFF8/FFF9 only (S2); 0xFFF6, 0xFFF5, 0xFFF1 and 0xFFFB..0xFFFE were not seen in a stored tone. | S2 | read from the image |

## Playback

| # | Fact | Source | Confidence |
|---|---|---|---|
| 10 | Start: srt_set_buffers (A06E6ADE) takes the stream from buf1 (+8 pointer, +0xC length in bytes, halved into +0x24) or buf2; neither: error 0x1C. | srt_set_buffers | decompile |
| 11 | `srt_apply_route_gain` (A06E6C84) copies the route's seven words: the target; two words for the DSP block (+0x36, +0x38); the generator's rate in Hz (+0x32, 8000 when 0 for targets 1 and 2); the DSP's gain; the ringer's gain; the volume in percent (+0x70). The final gain +0x68 is the ringer's for targets 2 and 3, else the DSP's. The DSP block's first word is 7. The first three words come from the routing script's opcode 21: 2048, 16384, 8000 on the SRTDSP routes, 2048, 32767, 8000 in a call. A route change while a tone plays starts the rise again from the step nearest to the current gain. | srt_apply_route_gain; `tools/audio_scripts.py` | asm; simulated |
| 12 | `SndPly_SRT_Init` (A06E6EC0) fills the method table and sets the current gain +0x6C to 0x1C (28) and the final one to 0; it reads MONO_CONTROL (0x42) into +0x90, which the end of a tone writes back (fact 17). | SndPly_SRT_Init | asm |
| 13 | `SndPly_SRT_Pause` (A06E68AC): the outputs and timers off, +0x84 = 1, and for a target other than 1 step 18 and the current gain 28. | A06E68AC | asm |
| 14 | **Start** (`SndPly_SRT_Start` A06E6998), once for a tone: the first note is read; registers 0x40 and 0x42 are read; unless the target is 1, the final gain is 0x39 or 0x42 is already 04, AMPLIFIER_GAIN_0 = 0x39 (mute) and MONO_CONTROL = 04. Then the gain: the rise (fact 15), or the final gain at once. Then the note. | A06E6998..A06E6A7A | asm |
| 15 | **The rise.** At the start, when the final gain is below the current one (28; a smaller code is louder), the step is 18, the gain 28 and a timer runs every 21 ticks (97 ms). Each time the step goes down by one and the gain is the table's code for it, never below the final one; at the final gain the timer ends (`srt_on_timer_crescendo` A06E6648). The table is flash at A08707EC, 19 words, codes for the steps 0 to 18: 0, 8, 12, 15, 17, 19, 21, 23, 24, 26, 27, then 28 eight times. So the first 0.7 s stay level and a full rise takes 1.7 s. Notes in between don't touch the gain or MONO_CONTROL: their timer only ends one note and starts the next. | A06E6648, A06E6998; the table as bytes | asm; read from the image |
| 16 | The note's length: `(duration x 1300 / 6 / 1000)` as an integer (the doubles at A06E6B6C, A06E6B74, A06E6B7C are 1300.0, 6.0 and 1000.0: bytes `14 05 ..`, `06 00 ..`, `E8 03 ..`; the veneers A07FEB68..A07FEB78 are unsigned-to-double, multiply, divide and to-integer), at least 1, into the stock's timer (FUN_a0097B64, FUN_a0097AA2). **The stock's OS tick is one TDMA frame**, 60/13 = 4.615 ms ([clocks.md](clocks.md) fact 30, the "NUS-Tick" client), so the length is duration x 13/60 ticks = **duration in ms** to within a tick: 200 gives 43 ticks (198 ms), 10000 gives 2166 (9996 ms). | A06E6A5A..A06E6A7A; clocks.md fact 30 | asm; verified in the emulator by the note lengths of the stock's tones (FW89's player, `test/emu/srt_test.py`) |
| 17 | Note timer expiry (A06E6786): the outputs off (`SndPly_SRT_RingerAndVibraOff` A06E5F30: the DSP block with zeros for the voices, the ringer's duty 0, the motor off); the elapsed time counted; the parser; a note: play it and set the timer. No note: at a normal end MONO_CONTROL gets the value of fact 12 for targets 2 and 3 and the caller gets the elapsed time; at an error end the caller gets event 0x17 and MONO_CONTROL stays. | A06E6786..A06E6868 | asm |
| 18 | `srt_play_note` (A06E638A): a frequency of 4000 Hz or more in any voice: "Frequency too high", no sound, the tone goes on. First word 0xFFF1: the vibration motor at 100, unless the accessory lock is on ([vibra.md](vibra.md#accessory-lock)). 0xFFFF: nothing. | A06E63A4.. | asm |
| 19 | Target 1: the DSP block. Target 2: the DSP block and the ringer with the first voice's frequency. Target 3: the ringer with the first voice's frequency. | A06E645E..A06E64C0 | asm |
| 20 | **The DSP block** is command 43 on pipe 1 with the count -9: the tone generator is module 7 of the graph that the routing script loads (`43: 0107 0000` for SRTDSP), and a negative count changes a module in place ([dsp-audio-el71.md](dsp-audio-el71.md)). Nine words: 7; the route's two words (fact 11); for the three voices the cosine; for the three voices the sine. The angle is 2 pi x Hz / rate; the cosine is scaled by 32767, the sine by 32767 x volume / 100; both are clamped to +/-0x7FFF; a frequency of 50 Hz or less gives 0 for both (`SndPly_SRT_SetResonatorCoefficients` A06E6064, sent by A0985E1C). These are a digital resonator's coefficient and first value. **The graph of a call has module 7 too** (record `4207` on the EL71, S68, S75 and E71), with the words 2048 and 32767. | A06E6064, A0985E1C; `tools/audio_scripts.py` | asm; simulated |
| 21 | `pasic_RingerControl(hz, mode, owner)` (A04FC544): `hz << 10` goes to the PWM's period function (A04D49C8, A054D844), then a duty of 500 permille (A04D4A64, A054D9A0). 0 Hz: duty 0. | A04FC544, A04D49C8, A04D4A64, A04D526C | asm |
| 22 | **The PWM's timer** (A054D2AC): the count is clock / (`hz << 10`) in steps of 1024, that is clock / hz: the division helper A0FBC694 takes the divisor first, as `capcom_pwm_set_duty` (A054D9A0), which divides by 1000 with it, shows. The clock is 26 MHz, or an eighth when CLC has bits 16 and 17. While the count is above 0x10000 the clock is halved and the prescale raised; only a prescale above 7 sets the two CLC bits and takes 3 off. T0REL = 0x10000 - count; the compare register = 0x10000 - duty x count / 1000; mode 7, or 0 for silence. | A054D2AC..A054D354, A054D844..A054DB00, A054D5C0..A054D6C8, A0FBC694 | asm |
| 23 | So a word is a frequency in Hz, made with the coarse count of fact 22: 1900 Hz becomes 26 MHz / (13 x 1024) = 1953 Hz, 425 Hz 423 Hz. The ringer's rest value 0x32 is 50 Hz with duty 0 ([audio-scripts.md](audio-scripts.md) fact 63). | facts 21, 22 | asm |
| 24 | The PMIC's AMPLIFIER_GAIN_0 code 0x39 is mute: the stock's own boot mutes with it ([pmic.md](pmic.md)), and the larger codes are the quieter. | hal/src/pmic/pmic_audio.c, doc/hw/pmic.md | from stock code |
| 25 | Stop (`SndPly_SRT_StopAndReport` A06E6934): the outputs off, a message with the elapsed time, MONO_CONTROL as at a normal end. | A06E6934 | asm |

## The player on SGOLD

The same player, tone format and tones, read in S66 v34 and CX75 v25; the other stocks' routes, tables and tones
were compared from their dumps (`tools/audio_scripts.py`, the versions of
[sgold-board-facts.md](sgold-board-facts.md)).

| # | Fact | Source | Confidence |
|---|---|---|---|
| G1 | **The 0602 has the generator of fact 20:** all 16 scripts load it as module 7 (`43: 0007 0000`) for a tone, and the player changes it with the same nine words and count -9 (S66 `srt_play_note`, `SndPly_SRT_SetResonatorCoefficients` A1168438). The two level words and the rate (opcode 21, "Store21") are 2048, 16384, 8000 on the S66 and C6V; 4096, 16384, 8000 on the C65, C72, CF75, CX75 and M75; 6491, 16384, 8000 on the S65, SP65, CX65, CX70, M65, SL65, SK65, C75 and ME75. | scripts run | decompile; simulated |
| G2 | **The request** is AudioMode DTMF_Only with no PCM source, and DL_Dest Speaker or Wire with its accessory: the sound's source code 5 (`audio_routing_selectors_build` A0BC8B34), VolPlayer and VolSpeech both the level 0 to 4. The route is at 8 kHz: PMIC 59=00, and the output's switches as for playback (4F=03 and 42=02, or 55=03 and 43). | A0BC8B34; scripts run | decompile; simulated |
| G3 | **The target** (`AddControl_UpdateRoutingState` A0B44AA8): the DSP (1). Only if the caller asked for the ringer it is the ringer (3) on the loudspeaker and both (2) on loudspeaker with headset; a tone for the headset alone is always the DSP's. | A0B44AA8 | decompile |
| G4 | **The volume in percent** of fact 20 is the level x 25, so level 4 is 100. The amplifier has its own step for each level as well. Seen on the headset: the C65's 860 Hz tone at level 2 with 50 %, the CX75's at level 8 of its 14 with 200 %, which fact 20's clamp cuts to a full sine word | A0B44AA8; traces of C65 v56 and CX75 v25 | decompile; verified (emulated) |
| G5 | **The amplifier's codes** for the levels 0 to 4, register 50: S66, S65, SP65 `B9 9D 9A 97 94`; CX65, CX70, M65, C75, ME75 `B9 98 95 92 8F`; C65, C72 `B9 A6 9C 96 90`; SL65, SK65 `B9 91 8C 8A 88`; CF75 `B9 A0 9E 9C 9A`; C6V `B9 9B 97 95 93`; CX75, M75 `B9 98 95 92 93`. Register 53 on the headset: `B9 A2 9E 9A 96` on 14 phones, `B9 A6 A2 9E 9A` on the CX75 and M75. B9 is mute. | scripts run | simulated |
| G6 | **The rise is a table of each model's own** (fact 15; timer 21 ticks as there). S66 A09CCA60 and C6V A12FDAFC: 28 codes, 0 8 C F 11 13 15 17 18 1A 1B 1D 1E 20 to 2E, from step 27 at 2E. SL65 A12159DC and SK65 A0B4F338: 21 codes, 0 8 C F 11 13 15 17 18 1A 1B 1D 1E, then 20 eight times. CX75 A0A78574 and M75 A0A77188: 19 codes, 0 9 D 10 12 14 16 18 1A 1C 1D, then 1E eight times, from step 18 at 1E. The other ten the 19 codes of fact 15 (S65 A1225ADC, CX65 A1210F6C, C65 A1226740, C75 A0A05A9C). | dumps; A1168F44, `srt_on_timer_crescendo` | read from the images; the start steps of the S65's kind not read |
| G7 | **The start** (S66 A1168F44) mutes register 40 with 39 for the DSP's target too, and writes the value it had back when there is no rise. MONO_CONTROL (42) = 04 only with the ringer, as in fact 14. The CX75's start (`SndPly_SRT_Start`) is fact 14's. | S66 A1168F44, CX75 | decompile |
| G8 | **The ringer** is the PWM of fact 21 with the duty 50 percent (`pasic_RingerControl` A1008410); MONO_CONTROL's bit 2 takes and frees its two channels (`PASIC_MonoControl`). | A1008410 | decompile |
| G9 | **The 42 tones of S2** are in all 16 stocks with the same bytes: in one piece on 15 (S65 A13DF8C4, C65 A15008FC, CX75 A04CEDE4, M75 A04CECCC, C75 A0E821EC, C6V A09E174C), in 18 pieces on the S66 (the first at A09B9438). | `SRTF` search | read from the images |

## Functions (Ghidra program `/EL71`)

| Address | Name | Facts |
|---|---|---|
| A06E5EC4 | SndPly_SRT_SetVolumePercent | 11 |
| A06E5F30 | SndPly_SRT_RingerAndVibraOff | 17 |
| A06E6064 | SndPly_SRT_SetResonatorCoefficients | 20 |
| A06E638A | srt_play_note | 18, 19 |
| A06E64F8 | srt_read_next_event | 1-9 |
| A06E6648 | srt_on_timer_crescendo (both timers) | 15, 17 |
| A06E68AC | SndPly_SRT_Pause | 13 |
| A06E6934 | SndPly_SRT_StopAndReport | 25 |
| A06E6998 | SndPly_SRT_Start | 14 |
| A06E6ADE | SndPly_SRT_CopyBuffers | 10 |
| A06E6C84 | srt_apply_route_gain | 11 |
| A06E6EC0 | SndPly_SRT_Init | 12 |
| A0636EA8 | SAE_T_Prv_GetMelody | S5 |

## Call tones

The tones the stock plays for a call are streams of their own behind the 42 of S2, reached through
the table of S5 by these numbers.

| # | Fact | Source | Confidence |
|---|---|---|---|
| C1 | **Released calls:** the low four bits of the byte at A0C527F8 + cause choose the tone: cause 17: 0x12 (busy); 34, 41, 42, 44, 49, 58: 0x13 (congestion); 16, 22, 30, 31: none; every other: 0x16 (error). `Ccal_EvaluateReleaseCause` A09BF150; not while another call is active. | A09BF150; the table as bytes | asm; read from the image |
| C2 | A lost radio link of a connected call: 0x15 (class 9, value 1 in A09BF150; A09BD94C). The link again there: 0x1A (A09BD9F2). A second caller: 0x17 (A09BD8D6). | those functions | decompile |
| C3 | **Ringing** (0x18, `CcAlm_PlayLocalRingingTone` A0AA5950): at ALERTING, unless its progress indicator says that the network sends its own sound and a speech channel is there; then the call's sound is connected at once instead (`ccala_on_alerting_indication` A0D9DD3E, `cc_start_ringing_if_needed` A0E2BE2C, `cc_connect_voice_channel`). | A0D9DD3E, A0E2BE2C, A0E2C0B8 | decompile |
| C4 | The streams: 0x12 425 Hz 500 ms, 500 ms pause, 5 times; 0x13 the same with 200 ms; 0x15 200 ms each, 3 times; 0x16 950, 1400 and 1800 Hz, 330 ms each, 1 s pause, 3 times; 0x17 425 Hz 200 ms, 600 ms pause, 200 ms, 3 s pause, until stopped; 0x18 425 Hz 1 s, 4 s pause, until stopped; 0x1A 860 Hz 230 ms, 3 times. In North America (MCC 302, 310 to 316) `CCAL_MapToneForNorthAmerica` A05A478C takes others. | table A0219270 | read from the image |
| C5 | **Levels:** the table at A8F5A9AC (16 bytes a tone) has the volume, 1 to 5, for a call volume below 4 and from 4 on: 2 for 0x12, 0x16 and 0x1A, 4 for 0x13, 0x15, 0x17 and 0x18, the same for both. In a call the level is the call's, with the value 0x0A of the same record (`SAE_RP_GetVolumeSettings` A0501C34). | A0501C34; the table as bytes | asm; that 0x0A is the volume of fact 11 in percent is an inference |
| C6 | A failed call in the emulator: Format SRTDSP, PlaySpk, handsfree, step 5, the generator at 100 %: the end's tone comes from the loudspeaker. The blocks are fact 20's with 950, 1400 and 1800 Hz at 8000 Hz. | trace of the stock E71 firmware | verified (emulated) |
| C7 | A tone that joins a call (Format SRTDSP over Call, entry 0x12) sends nothing: only the block of fact 20 follows. | `tools/audio_scripts.py`, EL71, E71, S75, S68 | simulated |
| C8 | **SGOLD:** the same choice by cause (S65 v58 `Ccal_EvaluateReleaseCause`, table A0C204A8; the first 64 bytes of the table are the same in all 16 dumps) and the same streams (S65: tone table A13CA8A0, 16 bytes a tone; behind it the levels, A13CAF00, 13 words a tone, word 5 without a call, words 6 and 8 the percent in one, read by `SAE_RP_GetVolumeSettings` A0945884). The level doesn't follow the call volume: 2 for ringing, busy, congestion, failed and a second caller; for a lost link 4 on the C65, CX65, CX70, M65, S65, SK65, SL65 and SP65, 2 on the C72, C75, CF75, CX75, M75 and ME75. In a call 10 %. The S66's and the C6V's tables are not decoded. | A0C204A8, A13CAF00, A0945884 and the same tables of the other dumps | decompile; read from the images |
| C9 | S66 v34 in a call to a busy number (the C75 v24's notes have the same lengths, distances and levels): ringing on the earpiece at level 2 (register 50 = 9A, the generator at 50 %), 1 s every 5 s; its first note is cut after 4 ms by an 860 Hz note of 200 ms, so ringing is heard from 4 s on. Then busy on the loudspeaker, hands-free (50 = 8A, 50 %), 500 ms every second; it ended after 2 s, in the third of the stream's five notes, and why is not known. A cause element without the GSM coding standard gives no tone: 24.008 has it taken as cause 127, which A09BF150 leaves silent. | trace on the Osmocom network (`test/emu/sgold_gsmnet_tones.py`) | verified (emulated) |

FW89 differs in the place: an end's tone is heard where the call was, because the phone may still be
at the ear. There, and in a call, the generator is as loud as fact C5's 10 % in a call's graph;
only on the loudspeaker it has the stock's level and 100 %. The tone for a link that is there again
is left out, as the stack does not report it, and so are the North American ones.
The SGOLD phones take fact C8's level 2 for every call tone, on every output, also for the lost link that eight
of them play at 4. Ringing starts at once, without the 860 Hz note, and busy plays its five notes.
`test/emu/sgold_gsmnet_tones.py` compares both tones with the stock's.

## FW89's code

- `lib/srt` (`lib/srt/include/srt/srt.h`): `srt_next()` is the parser of facts 1-9;
  `srt_record_at()` and `srt_table()` read a stored tone and the table (S1, S2); `srt_player_*` is
  the player of facts 14-25 as a state machine with a driven clock (`srt_player_clock()`, in ms of
  the stock's tick) and the outputs as callbacks (`struct srt_out`: the PMIC's 0x40 and 0x42 read
  and written, the ringer note, the motor, the DSP block, the end). No I/O, no `hal/`: the host
  tests drive it. `srt_dsp_block()` makes the block of fact 20.
- `hal/ringin.h`: the ringer's square wave on CAPCOM1 CC5 with the stock's arithmetic of fact 22.
- `platform/dsp/srt.c` (`audio_route_srt_table()`, `audio_route_srt_*()`): the image's own copy
  of the table and the outputs on the stock's paths: the PMIC's registers 0x40 and 0x42 through
  `hal_pmic_script_write()` and `hal_pmic_read()`, the ringer through `hal_ringin_note()`.
- `platform/dsp/routing.c`: `audio_route_tone_open()` sets up a route of its own for the generator
  (Format SRTDSP), or finds a call's; `audio_route_tone()` sends the block.
- `platform/dsp/sgold_tone.c`: the same three functions on the SGOLD phones, by the phone's own routing script
  ("FW89 on SGOLD" below).
- `services/audiod`: `src/tones.c` runs the player for both families; `src/call_tone.c` chooses a call's
  tone (C1 to C4), which plays in the call's route or in one of its own; `AUDIOD_REQ_SRT` plays one of the tones by number
  ([audiod.md](../audiod.md)); `fw89 audio srt N [TARGET]` and `fw89 audio call-state` from the
  console.
- The image carries the table (entry `srt-tones`, type 5, of its bundled index), which
  `tools/embedded_audio.py` copies from the base at build time when its hash is S4's. For SGOLD
  `tools/sgold/audio.py` puts it together from the S66's pieces (fact G9), with the same hash.

**FW89 on SGOLD.** The route is the script's request of fact G2, "off" when the tone has ended, and the block has the
script's own level words (fact G1) and fact G4's volume. All 16 phones' requests give the same commands
in C as in the script's simulator (`test/host/tools/test_sgold_routes.py`), and `test/emu/sgold_tones.py` compares a
trace with them. On the headset the request is exactly what the C65 v56 (level 2) and the CX75 v25 (level 8, mono and
stereo) sent for their own tone, every DSP command and PMIC write, with MicMute 1 and ASP 1 (no fade-in; the
CX75's commands are the same with either). Differences, all deliberate:

- **In a call** the block goes into the call's graph with that graph's words, 2048 and 32767 or 16384, at 10 %, as on SGOLD2 and as the stocks' tables have it (fact C8).
  Not proven: no trace has a stock's tone in a connected call.
- **On the loudspeaker** the request has MMiOpt 2, a call's hands-free, whose amplifier codes are the script's for it.
  The S66 v34 has the same (fact C9); on the other phones it is not proven.
- **Register 40** (fact G7) stays as it is: FW89 never opens the ringer's path.
- **No ringer.** Targets 2 and 3 are refused (`fw89 audio srt N 1` plays). No feature needs them: ringtones are PCM.

**Files.** The stock's tone files (fact S7), and a record of fact S1 in a file of its own (`.srt`, told
from subtitles by the magic `SRTF`), open and play in Music and Files like other music, from the library as well, and can be a
ringtone. `lib/srt/render.c` makes PCM of it: each voice a square wave as the ringer makes it,
without the overtones above half the rate, the notes with fact 14's lengths. A tone without an end
plays for 20 s to the end of a pass. Any tone ends after a million commands: a damaged file can loop
over thousands of them for each note. So it has the volume, the equalizer, the headset and Bluetooth
of any track; only `AUDIOD_REQ_SRT` and the call tones use the generator and the ringer. The 42
tones of the phone's own table are offered where a ringtone is chosen; their path is `stock:N`
(`AUDIOD_STOCK_TONE`, [audiod.md](../audiod.md)).

Tests: `test/host/lib/test_srt.c` (the parser on synthetic streams; the player's output sequences
and times; with `FW89_FULLFLASH_EL71`, all 42 stock tones read and played: every one ends or
loops, and tone 5 never sounds), `test/host/tools/test_route_select.py` (the tone's route on every
phone and output), `audiod.unit` (every cause; the tones of a call in its changes) and
`test/emu/srt_test.py` (the ringer's notes, lengths and rise; the generator's frequencies, lengths
and levels in the recorded sound; for a waiting call the blocks and their times).

## Open questions

- **A tone in a connected call is not heard in the emulator without a network.** The DSP gets the
  blocks of fact 20, as from the stock, but the recording has only the call's noise of -59.5 dBFS,
  also with the block's first word set to the module's own `4207`. Probably that part of the graph
  runs only with the network's speech; not proven.
- **The ringer's sound** (fact 23): the emulator does not model what the PMIC's ringer makes of the
  square wave; only a phone can tell.
- The S68's fullflash was not checked for the table (S4). Every SGOLD2 image has the player, and
  the build adds the table of each phone whose fullflash holds it (`tools/stock_resources.py`); only
  the EL71 is tested (`scripts/check.sh`).

## To test on a phone

- A busy number, a call that fails (no such number) and a call whose other side goes out of
  coverage: the tone is heard at the ear, no louder than the voice was, and it is not cut at its
  start. The same with the loudspeaker on, and with a headset.
- An alarm that comes due in a call: one short tone at the ear, no louder than a second caller's, and
  the voice goes on. With the loudspeaker on and with a headset it comes from there.
- A second caller: two short tones every 4 s in the call, quieter than the voice, and the voice
  goes on.
