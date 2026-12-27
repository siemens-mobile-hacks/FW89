# DSP audio on the S75 (plain PCM)

How the stock S75 plays PCM through the DSP, and where it differs from the EL71
([dsp-audio-el71.md](dsp-audio-el71.md)). Volume curve and routing are in
[audio-scripts.md](audio-scripts.md); EQ and AMR were not analysed on the S75.

## Summary

The stock S75 plays WAV files with **the same commands, buffer and completion protocol as the
EL71** ([dsp-audio-el71.md](dsp-audio-el71.md)). It uses the same 0801 command IDs (no
renumbering), the same D:D6DB buffer with 160/640-word blocks, flag 8, the same DCONF_2S clock
profiles and TXCONF values, the same PMIC DAC rate codes, and the same stop sequence. The
differences:
- its JTAB graph is larger and contains a **sample-rate block (type 0x5B) that carries the input
  rate in Hz**;
- DCONF_LIB in the 22.05 kHz mono form has word 3 = 0x0008 instead of 0x8008;
- it sends one extra JTAB parameter update after DSET_MIC_MODE;
- its PMIC set-up also writes I2S_TX_CONTROL and uses MONO_CONTROL = 0x01.

A 22.05 kHz mono WAV produced a clean 440 Hz tone in the emulator. On the phone the I2S path to the
PMIC runs through the W2182 ([board-s75.md](board-s75.md) facts 29, 48), which needs its I2S routing
set ([w2182.md](w2182.md) fact 66; sound on hardware: fact 68). FW89's display start does that
(`hal/src/dif/w2182.c`). MP3 playback halts the stock S75 in the emulator before or during the DSP
start
([emu-gaps/2026-12-06-s75-mp3-playback-halts.md](../emu-gaps/2026-12-06-s75-mp3-playback-halts.md)).

## Facts

Trace names: see [dsp-boot.md](dsp-boot.md#how-the-traces-were-made). The S75 ARM issues every
command from PC A0A5C4F6.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Stream: 0801 at 0xA0CBF584 (and 0800 at 0xA0CBE7B0); hashes, sizes and extraction in [dsp-boot.md](dsp-boot.md). The command routes (trampolines) are the EL71's, except that 51 and 52 point 5 words higher ([dsp-memory-map.md](dsp-memory-map.md) fact 8). | s75 | extraction; pram.bin | verified |
| 2 | **22.05 kHz mono WAV start:** 41 `2000 2000`; 44 `0004 003E 0010 0008 00A0 00A0 00A0 0960 0000 06A5 0004 0000 0004 0000`; 45 `00A0 D6DB 0000 0400`; 43 graph (fact 6); 25 `0000 ×7`; 43 `0002 4204 0003`; 43 `0001 803F`; 37 `000C 0001 0007 0047 1010 0659 1040 0659 0015 0710 0808`; 40 `4000 0000 0010 000C`; then about 0.2 s later 42 `0000`; 43 `FFFE 4018 0C47`; 45 `00A0 D6DB 00A0 0400` (start). | s75 | trace T-S75-WAV 63.542987–63.742972 s | verified (emulated) |
| 3 | During that playback the ARM sets flag 8 every 7.38 ms (160 words at 22.05 kHz = 7.26 ms) at PC A09A3340, writing shared words 0x6DB–0x77A per block. The captured WAV is a 440 Hz tone. | s75 | trace T-S75-WAV (flag 8: 1399 sets); `-audio driver=wav` capture | verified (emulated) |
| 4 | **44.1 kHz stereo WAV start:** as fact 2, but 44 = stereo form `0004 003E 0020 8008 00A0 00A0 00A0 0960 0001 0400 0004 0000 0004 0005` (identical to the EL71's), 45 `0280 D6DB …` (640 words), 37 `000C 0001 0007 0047 11B9 7EF4 11B9 1FBD 0015 0010 0808`, and a stereo graph (fact 7). Flag-8 period 7.25 ms = 640 words at 44.1 kHz × 2 channels. | s75 | trace T-S75-WAV 122.887025–123.083263 s | verified (emulated) |
| 5 | **Stop sequence:** identical to the EL71's ([dsp-audio-el71.md](dsp-audio-el71.md) fact 11), ending with 50 `0008 0000` and 50 `0004 0000`. PMIC at stop: 0x50 = 0xB9, 0x53 = 0xB9, 0x40 = 0x39, 0x41 = 0x39, then 0x42, 0x43, 0x4B, 0x52 = 0, 0x48 = 0x44 (EL71: 0), 0x4C = 0. | s75 | trace T-S75-WAV 124.676792–124.677547 s | verified (emulated) |
| 6 | **Mono graph (22.05 kHz):** group 3 nodes 0x16 `1430`, 0x09 (10 coefficients), 0x60, 0x15 `4000`, 0x17 `32B7`, **0x5B `5622`** (= 22050), 0x39 (13 words), 0x3B, 0x59 (20 words), 0x5E `FFFF 0005`, 0x29 `0006`, 0x06 `0006`; then `0001 0000`, `0002 0107 0000`, `0002 0218 0333`, `0002 0303 0003`, group 2 node 0x0C (10 coefficients). The EL71 graph has no 0x15, 0x5B, 0x39 or 0x3B nodes. | s75 | trace T-S75-WAV 63.543088–63.543615 s; EL71 comparison in [dsp-audio-el71.md](dsp-audio-el71.md) fact 21 | verified (traffic) |
| 7 | **Stereo graph (44.1 kHz):** each per-channel block appears twice (0x16 ×2, coefficient blocks 0x09/0x0A with the same values, 0x17 ×2, 0x59 as 0xD9/0xDA), plus **0x5B `AC44`** (= 44100), 0x02, 0x39, 0x3A, 0x3B, 0x3C, 0xDE `FFFF 0005` (0x5E with bit 7 set), 0xDF, 0x86 `0000`. | s75 | trace T-S75-WAV 122.887233–122.887916 s | verified (traffic) |
| 8 | **Block type 0x5B carries the input sample rate in Hz:** `5622` (22050) for the 22.05 kHz WAV and MP3, `AC44` (44100) for 44.1 kHz, `1F40` (8000) for AMR, `3E80` (16000) for the switch-on melody. | s75 | traces T-S75-WAV, T-S75-MP3 (4.741865 s, 73.082963 s), T-S75-AMR 62.858323 s | verified (traffic) |
| 9 | **Differences from the EL71's PCM start:** DCONF_LIB mono word 3 = 0x0008 (EL71 0x8008); DSET_VOL default step 12 (EL71 10); after DSET_MIC_MODE an extra 43 `FFFE 4018 0C47` (or `… 0333` at the switch-on melody); the S75 graph (facts 6–8). Command IDs, pipe use, DCONF_2S, DCONF_PCMA, buffer and flag 8 are the same. | s75, el71 | traces T-S75-WAV vs T-EL71 | verified (emulated) |
| 10 | **PMIC at start (22.05 kHz):** 0x5B I2S_RX_CONTROL = 0x72; **0x5C I2S_TX_CONTROL = 0x72** (EL71 doesn't write it); 0x5A = 0x03; 0x59 = 0x60 (0x70 at 44.1 kHz, as on the EL71); 0x52 = 0x72 (0x70 then 0x72 at 44.1 kHz); 0x4F = 0x03; **0x42 MONO_CONTROL = 0x01** (EL71 0x02); after DSET_MIC_MODE 0x50 = 0x8F. | s75 | trace T-S75-WAV 63.543694–63.742662 s, 122.887994–123.082662 s | verified (emulated) |
| 11 | At boot the S75 plays the switch-on melody through 45/49 `0140 4CAD …` with flag 9 every 20 ms, as the EL71 does ([dsp-memory-map.md](dsp-memory-map.md) fact 16). | s75 | trace T-S75-MP3 4.741527–6.808816 s (flag 9: 96 sets, 20.02 ms) | verified (emulated) |
| 12 | AMR voice memos also play through command 25 `0200 …` with flag 13 every 20 ms. Unlike the EL71, the S75 routes them through I2S (37 `000C 0001 0007 0037 1010 0659 1040 0659 0015 0710 0808`) with a 0x5B `1F40` graph node, not the AFE. | s75 | trace T-S75-AMR 62.857553–63.055180 s (flag 13: 439 sets, 20.00 ms) | verified (emulated) |
| 13 | **44.1 kHz mono WAV start:** as fact 2 with the mono DCONF_LIB (word 3 = 0x0008), 45 `0280 D6DB …` and the 44.1 kHz profile; graph records `0002 6016 1430`; `000B 6109 864A 8671 79B6 73BC 79B6 A40F A341 6366 54A2 6FA0`; `000A 6260 01C2 FF38 0025 8CCC 0198 032F 7F8B 0001 0005`; `0002 6315 4000`; `0002 6417 32B7`; `0002 655B AC44`; `000D 6639 0C06 3000 0005 0050 0000 FE70 4000 00A0 001E FE8E 0010 0006`; `0001 673B`; `0015 6859 0000 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 0000`; `0003 695E FFFF 0005`; `0002 6A06 0000`; `0001 0000`; `0002 0107 0000`; `0002 0218 0333`; `0002 0303 0003`; `000B 410C 8000 BA16 7FFF 320E 7FFF A460 AEDC 693A 4DFC 7FFF`; after 25: `0002 4204 0003`, `0001 803F`. PMIC: 0x5B, 0x5C = 0x72, 0x5A = 0x03, 0x59 = 0x70, 0x52 = 0x72 (twice), 0x4F = 0x03, 0x42 = 0x01, then 37, 40 (step 12); 0.2 s later 42 `0000`, 0x50 = 0x8F, 43 `FFFE 4018 0C47`, start. Stop as fact 5. | s75 | trace T-S75-WAV2 32.165148–32.363538 s (start), 38.737196–38.738922 s (stop) | verified (emulated) |
| 14 | **Fade-in:** with this graph the output stays about 24 dB down (−48 dBFS for the 0.5-amplitude test tone) for 0.8 s, then rises by about 2 dB per 100 ms to its level (−24 dBFS) at about 1.8 s. The stock player's capture and FW89's (same commands, sent without the 0.2 s pause) show the same curve. It is the same with the radio off, and comes again when the output was closed: after a 12 s pause, but not on a track started right after another. Which node does it (0x39?) is open. | s75 | WAVs of T-S75-WAV2 and FW89 run F-S75 (levels per 100 ms) | verified (emulated) |
| 15 | FW89 plays `fw89 tone 440 3` with the sequence above: 440.0 Hz, 2.998 s, no dropout, no underrun; a stream with one changed byte is refused before the DSP is started. | s75 | FW89 run F-S75 (`test/emu/dsp_test.py --board s75`) | verified (emulated) |

### Stereo and the graphs per rate

Trace T-S75-ST ([dsp-boot.md](dsp-boot.md#how-the-traces-were-made)): the stock Media player on
4 s WAVs, 440 Hz left and 880 Hz right (stereo) or 440 Hz (mono), amplitude 0.5, at the default
step 12, from the card.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | **Stereo start** at 32, 44.1 and 48 kHz: as fact 4 (stereo DCONF_LIB with word 3 = 0x8008, as on the EL71; len 0x0280; TXCONF 0x0010), the rate's graph (fact 17), after 25 `0002 4204 0003` and `0001 803F`; PMIC 0x5B = 0x72, 0x5C = 0x72, 0x5A = 0x03, 0x59 = rate code, **0x52 = 0x70 then 0x72**, 0x4F = 0x03, 0x42 = 0x01; DCONF_2S, DSET_VOL (step 12), DSET_MIC_MODE, 0x50 = 0x8F, `FFFE 4018 0C47`, start. Flag 8 every 10.00, 7.27 and 6.70 ms. | s75 | T-S75-ST 32.590691 s (32 kHz), 36.907335 s (44.1 kHz), 41.257849 s (48 kHz) | verified (emulated) |
| 17 | **Stereo graph, 44.1 kHz:** `0002 6016 1430`; `0002 6116 1430`; `000B 6209 864A 8671 79B6 73BC 79B6 A40F A341 6366 54A2 6FA0`; `000B 630A` (same words); `000A 6460 01C2 FF74 0025 C000 0198 032F 7F8B 0001 0005`; `0001 6502`; `0002 6617 32B7`; `0002 6717 32B7`; `0002 685B AC44`; `0001 6902`; `000D 6A39 0C06 3000 0005 0050 0000 FE70 4000 00A0 001E FE8E 0010 0006`; `0001 6B3A`; `0001 6C3B`; `0001 6D3C`; `0015 6ED9 0000 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 0000`; `0015 6FDA` (same words); `0003 70DE FFFF 0005`; `0001 71DF`; `0002 7286 0000`; `0001 0000`; `0002 0107 0000`; `0002 0218 0333`; `0002 0303 0003`; `000B 410C 8000 BA16 7FFF 320E 7FFF A460 AEDC 693A 4DFC 7FFF`. **At 32 kHz** the coefficient blocks are `8896 88DF 776A 6F68 776A B512 B3AB 5A94 47CE 6A6C` and 0x5B is `7D00` (32000); **at 48 kHz** they are `85CA 85EB 7A36 74AF 7A36 A08F 9FDE 656A 579A 70CD`, 0x5B is `BB80` (48000) and the 0x39 block's eighth parameter is `0050` instead of `00A0`. | s75 | T-S75-ST 32.590–32.591 s, 36.907–36.908 s, 41.257–41.258 s | verified (traffic) |
| 18 | **Mono graphs per rate:** fact 13's records with, at 32 kHz, the 0x09 block `8896 88DF …` (as in fact 17) and 0x5B `7D00`; at 48 kHz the 0x09 block `85CA 85EB …`, 0x5B `BB80` and the 0x39 block's eighth parameter `0080`. A 32 kHz mono file gets len 0x0280 (flag 8 every 20.00 ms), not 0x00A0. PMIC as fact 13 (0x52 = 0x72 once). | s75 | T-S75-ST 45.598240 s (32 kHz), 49.903147 s (48 kHz) | verified (traffic) |
| 19 | **Channel order:** left first, as on the EL71 ([dsp-audio-el71.md](dsp-audio-el71.md) fact 50): the capture holds 440 Hz left and 880 Hz right for the stereo files. Each start fades in as in fact 14 (the 32 kHz stereo file reaches −26.9/−23.2 dBFS after about 1.8 s). | s75 | WAV of T-S75-ST (2–13 s) | verified (emulated) |

### Microphone

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | **The S75's microphone uses the PMIC's converter over I2S2, not the DSP's voice converter.** The script has recording routes at Freq08 and Freq16 only. At Freq16 it starts the PMIC converter at 16 kHz (59 = 03, then 63), and changes DCONF_LIB word 0 to 8 samples a tick (4 at 8 kHz), the I2S clock word of DCONF_2S to 0x1020 (0x1010 at 8 kHz) and node 0203's value to 0001 (0003). The recorder is the EL71's ([dsp-audio-el71.md](dsp-audio-el71.md) facts 58 and 63). | s75 | `tools/audio_scripts.py sim` over the user's script | from the stock's script |
| 21 | **16 kHz works and is flat:** with a microphone added to the emulator's board, 100 to 7500 Hz come out equal at −39.1 dBFS for −30 dBFS in, offset −0.6. **48 kHz doesn't:** with the PMIC converter, the I2S clock and the tick set to 48 kHz as for playback, the DSP stops answering commands (−110) and gives no block. | s75 | `fw89 mic` on a board file with a microphone at the PMIC's MIC1 | verified (emulated); 32 kHz not tried |

## Sequence (plain PCM on the S75)

As on the EL71
([dsp-audio-el71.md](dsp-audio-el71.md#sequence-fw89-pcm-playback-from-the-stock-order)), with these
S75 values:
- DCONF_LIB mono word 3 = 0x0008;
- graph with a 0x5B node carrying the rate;
- `43 FFFE 4018 0C47` after DSET_MIC_MODE;
- PMIC writes of fact 10.

FW89 sends the S75's own graph for the channel count and rate (facts 13, 17, 18), from the phone's
audio script.

## What the emulator doesn't model for S75 audio

1. **Stock MP3 playback halts the S75.** With an 8 kHz MP3 it halts before any DSP command; with a
   22.05 kHz MP3, right after DSET_VOL. The firmware ends in its wait loop with interrupts off, with
   no CPU exception and no unmodelled-register access logged. Cause unknown: written up in
   [../emu-gaps/2026-12-06-s75-mp3-playback-halts.md](../emu-gaps/2026-12-06-s75-mp3-playback-halts.md).
   WAV and AMR play.
2. **The microphone:** the emulator models the PMIC's I2S capture, but the S75's board file attaches
   no microphone, so its recordings and call uplinks are silent
   ([../emu-gaps/2026-12-06-microphone-input-silent.md](../emu-gaps/2026-12-06-microphone-input-silent.md)).
   Its WAV capture also doesn't follow the loudspeaker gain.
3. The emulator has no `AMP` trace channel on the S75 (or EL71) board; `--trace-io` with `AMP`
   exits with "Unknown debug channel name". The x75 board file declares no separate amplifier, so
   amplifier enable/standby lines (if the S75 has them) are not modelled or not visible.

## Open questions

1. The S75 MP3 halt (emu gap above): until fixed, S75 traces of the stock MP3 path end after the
   DSP set-up commands.
3. The fade-in of fact 14: which graph node makes it, and whether the hardware does it too.
