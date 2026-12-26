# MIDI on the DSP (EL71, S75, S68)

The protocol of the 0801 mask ROM's wavetable synthesiser, the instrument bank, and how the stock
drives them. FW89's player is in [../audiod.md](../audiod.md#midi); the SGOLD phones' synth in
[sgold-s66-dsp.md](sgold-s66-dsp.md).

## Summary

The stock firmware does **not** synthesise MIDI on the ARM. The 0801 mask ROM has a wavetable
synthesiser; the ARM parses the Standard MIDI File, allocates voices and sends the DSP one
small record of synth commands per 5 ms slot. The DSP renders at 32 kHz into the normal audio
path.

The instrument bank has two parts, stored back to back in the ARM flash:
- **the instrument table**, which only the ARM reads: programs, drum keys and zones;
- **the wave data**, which is downloaded to the DSP at every playback start.

The bank is byte-identical in every firmware checked:

| Firmware | Table at | SHA-256 of table + waves (19,732 bytes) |
|---|---|---|
| EL71 v41 | A0869520 | 970e2768…7532 |
| EL71 v45 | A086BA64 | same |
| S75 v40 | A042F578 | same |
| S75 v47 | A042EC68 | same |
| S75 v52 | A042F26C | same |
| S68 v31 | A03F38AC | same |
| S68 v52 | A03FD2E0 | same |

Its address moves with the version, so FW89's build finds it by content (fact 3).

The same protocol was traced on the EL71, the S75 and the S68 (stock firmware, RAM boot in the
emulator). For all six test files, the S75's slot records were word-for-word the EL71's.

## How the traces were made

The stock firmware was RAM-booted from the owner's fullflashes in pmb887x-emu, with the DSP's
shared RAM and COM register accesses logged. MIDI files were played from the memory card in the
stock music player.

The test files are made by a script, one feature each:
- single notes over the key and velocity range;
- 20 programs;
- 14 drum keys;
- CC7/CC10/CC11, pitch bend, the bend range RPN, CC1, CC64, CC121 and CC123 on a held note;
- a 24-note chord with tempo changes;
- format 1 with running status.

| Trace | Phone | Firmware | Notes |
|---|---|---|---|
| T-MIDI-EL71 | el71 | EL71v45 | 6 files, start/stop at 94.6–125 s |
| T-MIDI-S75 | s75 | S75v40 | the same 6 files |
| T-MIDI-S68 | s68 | S68v52 | the same 6 files, Russian UI |

The ARM names below are from the analysed EL71v45 program (`/es89/EL71`).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The DSP synthesises.** The mask ROM handles command 28 (wave-data chunk, P:2B45), 45 (DCONF_PCMA, P:4813) and 50 (P:4845). The synth's output buffer is XRAM D:4B6D, 0x500 words. The output runs at the 32 kHz clock profile; the captured audio is the rendered instruments. | all | T-MIDI-*; EL71 ARM `midi_player_*` A06E36E4–A06E416E | verified (emulated) |
| 2 | **Bank layout.** Table: 0x900 index words, then 299 zones of 7 words each (word indices 0x900–0x112C). Waves: 0x155D words directly after the table (EL71v45 A086DCBE–A0870777; the next string is "MidiPlaye…"). The index word for melodic program p, slot i (i < 6) is at word p·6 + i. For drums it is at 0x300 + key·6, or at 0x600 + key·6 for drum bank 0x1400. A non-zero index word is the zone's word index in the table. | all | flash contents; T-MIDI-EL71 chunk reconstruction (every chunk found in the flash at A086DCBE + n·0x1FE) | verified |
| 3 | **Finding it.** Program 0's first four index words are `0900 0907 090E 0915`. This 8-byte pattern occurs once in each of the 7 firmwares; the table starts there. The SHA-256 above identifies the bank. `tools/embedded_audio.py` finds it that way in the build's fullflash; the phone's flash isn't searched. | all | search over all 7 images | verified |
| 4 | **Wave download.** Before each start the ARM writes 0xFFFF to shared word 0x5DB. Then, for each of 22 chunks: it waits for the DSP's request interrupt (from the second chunk on; fact 21) and until 0x5DB reads 0xFFFF; copies up to 255 words of the waves to 0x5DC; writes the count to 0x5DB (with bit 15 set on the first chunk: `80FF`, then `00FF`, the last `0072`); and sends command 28 with no parameters. The DSP sets 0x5DB back to 0xFFFF. After the last chunk the ARM reads 0x5DB (0xFFFF) and uses a capability threshold of 0x22 for zone selection (fact 13). The chunks go on whichever pipe is free (pipes 1 and 2). | all | T-MIDI-EL71 lines 1425167 on; ARM `copy_wavetable_chunk` A06E39B2, `submit_wavetable_chunk` A06E3A2C | verified (emulated) |
| 5 | **Start sequence** (pipe): 41 `2000 2000` [1]; 44 DCONF_LIB [1] (EL71: the stereo form; S75/S68: the mono form with word 3 = 0x0008, as for PCM); 43 `0004 602C FFFB 7FFF 0700`, 43 `0001 6102` [1]; 50 `401A 0001` [2]; 45 `0500 4B6D 0000 03E9` [2]; the synth graph (fact 6) [1]; 37 DCONF_2S, the 32 kHz profile, TXCONF 0x0010 (EL71) or 0x0710 (S75/S68) [1]; 40 DSET_VOL `4000 0000 0010 step` [1]; 42 `0000` [1]; S75/S68 only: 43 `FFFE 4018 0C47` [1]; PMIC set-up for the 32 kHz family (0x59 = 0x60); the wave download (fact 4); the first frame and flag 10 (fact 7); 45 `0500 4B6D 0500 03E9` [2] = **start**. No DCONF_AUX (25) and no `0002 4104 0003` record, unlike PCM. | all | T-MIDI-EL71 94.6070–94.6107 s; T-MIDI-S75 57.3795–57.5803 s | verified (emulated) |
| 6 | **Synth graph, speaker.** EL71: `0002 6216 1430`, `0002 6316 1430`, `000B 6408 …` and `000B 6509 …` (the stereo 32 kHz speaker coefficients of PCM), `000A 6660 01C2 FE0C 001B 8CCC 7FFF 7FFF 7FEF 0001 0005`, `0001 6702`, `0002 6815..6B15 7FFF`, `0002 6C17..6F17 32B7`, `000B 700A …` and `000B 710B …` (the PCM speaker coefficients), `0002 7217..7517 32B7`, `0002 7686 0000`, `0001 0000`, `0002 0107 0000`, `0002 0203 0003`, `0001 803F`. S75/S68: `0002 6216 1430`, `000B 6309 8896 88DF 776A 6F68 776A B512 B3AB 5A94 47CE 6A6C`, `000A 6460 01C2 FF38 0025 8CCC 0198 032F 7F8B 0001 0005`, `0002 6515 4000`, `0002 6617 32B7`, `0002 675B 7D00`, `000D 6839 0BFE 3000 0005 0065 0000 FE70 4000 00A0 001E FE8E 0010 0006`, `0001 693B`, `0002 6A86 0000`, `0001 0000`, `0002 0107 0000`, `0002 0218 0333`, `0002 0303 0003`, `0001 803F`. The headset graph was not traced. | el71, s75, s68 | T-MIDI-EL71, T-MIDI-S75, T-MIDI-S68 | verified (emulated); headset open |
| 7 | **Frames.** The DSP asks for synth data with the same interrupt as PCM blocks (VIC 0x3A, SCU_DSP_SRC1), every 20 ms. The ARM checks that COM_STATUS bit 10 is clear, writes one frame, then sets COM_SET flag 10 (0x400; ARM A0985F76). A frame is 4 lanes of 64 words, at shared 0x5DB, 0x61B, 0x65B and 0x69B. Each lane is one 5 ms slot: either `B800` (nothing) or one record. A record is up to 64 words of sub-commands; the first word of the last sub-command has bit 15 set. | all | T-MIDI-*; ARM `on_dsp_request` A06E3AE8, `write_synth_frame` A06E3850 | verified (emulated) |
| 8 | **Sub-commands** (v = voice 0–63). Key-on, 9 words: `0800 \| (z1&0xF)<<7 \| v`; `lvl<<8 \| (z1&0xE000) \| X`, where X is `(z2&0xFF)>>4 \| (z2>>8)&0xF0` for zone types 0–1 and `(z2>>8)&0xF0 \| 1` for types 2–3; `fnum<<6 \| oct<<2 \| (z1&0x3F)>>4`; `z2 & 0x0F0F` (types 0–1) or `z2 & 0x0FFF` (types 2–3); z3; z4; z5; z6; `pan & 0x7F`. Pitch, 4 words: `1800\|v`; `fnum<<6 \| oct<<2`; `z2>>12 \| (z2&0xF0` for types 0–1, `0x10` for 2–3`)`; the modulation word. Volume, 2 words: `1000\|v`, `lvl<<8 \| (z1&0xE000) \| 1`. Pan, 2 words: `2800\|v`, `(z1>>13)<<8 \| pan`. Key-off, 1 word: `v`. Damp, 1 word: `2000\|v`. A melodic note-on is a key-on followed by a pitch record (13 words); a drum note-on is a key-on only. | all | T-MIDI-EL71 a_notes … f_format1; ARM A0779B04, A0779820, A077A628, A077A6E8, A077A0D8, A077B866 | verified (emulated) |
| 9 | **Pitch.** oct = key/12 − 1 (0 below key 12). fnum for the 12 semitones from C: 345 365 387 410 435 460 488 517 547 580 615 651, ≈ 345·2^(k/12). The key is the note plus coarse tune and master tune (both 0x40 = none). Pitch bend scales fnum within the bend range (default ±2 semitones; RPN 0,0 with CC6/CC38 changes it; NRPN deselects it). | all | T-MIDI-EL71 a_notes, d_controls; ARM A0779820 | verified (emulated) |
| 10 | **Level.** lvl = curve((velocity × chanvol + 126) / 127), where chanvol = CC7 × CC11 / 127 × master / 127. CC7 starts at 100, CC11 and master at 127. The curve maps 0–127 to 0–31, close to 1.27 + 2.64·√x (0 for x < 2). CC7 and CC11 send volume records to the sounding voices of the channel. | all | T-MIDI-EL71 a_notes, d_controls | verified (emulated) |
| 11 | **Pan.** CC10 (default 64) goes into key-on word 8 and pan records. Drum keys 35–81 have a fixed pan per key from 47 bytes in the flash (EL71 A088A4DE, E71 A0880B2E, S75 A043E296, S68 A041044A: the same bytes), unless the song has set the drum channel's pan itself (`midi_note_on` A0779B04). The stock takes keys 27–87 and reads the bytes beside the table for the rest; FW89 centres those. FW89 bundles the table with the bank (entry type 6, tools/fw89img/README.md). | all | T-MIDI-EL71 c_drums, d_controls | verified (emulated) |
| 12 | **Modulation word** (pitch word 3). Zone types 0 and 2: `(m&7)<<4 \| z6>>13`; type 1: `m \| m<<4`; type 3: `m`. m starts at 0xFF (off; the word then has 7 in the m field). CC1 values from 26 set m = 1–4 (for <51, <76, <101 and above) and send pitch records to the channel's voices; a value below 26 sets m back to 0xFF and sends nothing. | all | T-MIDI-EL71 d_controls | verified (emulated) |
| 13 | **Zones.** Melodic: the first of the program's 6 slots whose top key (zone word 0, bits 14–8) is ≥ the key. Drums: keys 27–87 only; zone word 0's low byte is the key to play. When the zone type (z1>>13) is 2 or 3 and `(z6&7) \| (z2>>1)&0x78` ≥ the threshold (fact 4), the zone in slot 5 is used instead. | all | T-MIDI-EL71 b_programs, c_drums; ARM A0779972, A077B7F8 | verified (emulated) |
| 14 | **Voices.** 64 voices. A note-on takes: the voice that last played that channel and key (sounding or not); else the free voice that has been free longest; else the voice that started first. Drum voices count as free once keyed on (drums get no key-off). Exclusive drum groups cut each other (keys 42/44/46, 73/74, 78/79, 80/81, 86/87, 28/29). | all | T-MIDI-EL71 e_poly_tempo; ARM A0779DDE | verified (emulated) |
| 15 | **Controllers.** CC64 ≥ 64 defers the channel's key-offs until CC64 < 64, which sends them; on programs ≤ 8 it also sends a damp record for each of the channel's idle voices. CC120 and CC123 end the channel's notes; CC121 resets the controllers. CC0/CC32 select the bank (drums on channel 10; GM2 bank 120 selects drums on channel 10, 121 melodic). Program change takes effect on the next note. | all | T-MIDI-EL71 d_controls; ARM A077A786 | verified (emulated) |
| 16 | **Files.** SMF format 0 and 1 (up to 32 tracks); SMPTE time division refused; default tempo 500,000 µs per quarter; the stock refuses files over 200,000 bytes. Playback starts at the first note-on: the silence before it is skipped (a file whose first note is at 125 ms has it in slot 0). The header is searched for (`MThd` anywhere, so a RIFF wrapper is fine), and format 2 is taken too; FW89 refuses format 2. **Universal realtime messages** (`F0 7F …`, `midi_parse_universal_realtime_sysex` A077AFAA): 04 01 is the master volume (the high byte), with new volume records for the sounding notes; 04 04 the coarse tuning, stored; 0B 01 the SP-MIDI table of channel and voice count, at most 16 pairs with the counts rising (`midi_apply_mip_table` A077AF1C). Channels with a count of at most 64 play; the others, and those not in the table, have their notes, program changes and bends skipped (A077A180). FW89 does the same with its synth's number of voices (40 on SGOLD) and ignores a table that isn't valid, for which the stock's function returns an error; the tuning isn't used. | all | ARM `midi_parse_header` A0779542, `midi_parser_open` A0779646 | inferred from the code |
| 17 | **Stop.** Five frames whose lanes 0 and 1 hold `2000 0000 2004 0000 … 2098 0000 A0A0 0000` and whose lanes 2 and 3 are empty. Then the PCM stop sequence without its first DCONF_PCMA: 25 `0000 0000 0000 7FFF 0000 7FFF 0000`; 40 mute; 42 `0001`; 43 `0001 0001`; 36; 45 `0240 D6DB 0000 0000`; 49; four 37 records; 44 the idle form; 50 `0008 0000`; 50 `0004 0000`. | all | T-MIDI-EL71 98.5978–98.6781 s; ARM `write_voices_off_frame` A06E37EA | verified (emulated) |
| 18 | **Memory used** while MIDI plays: shared 0x5DB–0x6DA (both the download and the frames), COM flag 10, the request interrupt, XRAM D:4B6D–D:506C. The last overlaps the stock PCM player's XRAM, so MIDI and PCM are never played at once. Layer 1 keeps running on pipe 0 during MIDI (idle mode). | all | T-MIDI-*; [dsp-memory-map.md](dsp-memory-map.md) | verified (emulated); in-call open |
| 19 | A second player at A06E83AE uses the same bank (likely the tone and iMelody player). | el71 | EL71 xrefs to the bank | inferred |
| 20 | **Download timing.** The stock polls 0x5DB without sleeping, and its 22 chunks take 2.4–2.9 ms (six downloads each on the EL71 and S75, one on the S68). COM flag 10 is never set during a download. If a download sleeps between chunks (about 20 ms a chunk), or starts with flag 10 still set from the last run (COM_STATUS 0x418), the synth takes the flag at the first chunk. It then writes into 0x5DB during the download (EA1E, 278D were seen), and the download never ends. | all | T-MIDI-EL71, T-MIDI-S75, T-MIDI-S68 against FW89 downloads (`--trace-io DSP --trace-time`) | verified (emulated) |
| 21 | **The DSP acknowledges a chunk before it reads it.** Command 28's chunk copy runs at task level in the synth's program page (mask ROM bank 1, from P:0ED66). It reads the count at 0x5DB, finishes the wave segment left from the last chunk, writes 0xFFFF to 0x5DB (P:0ED8D), and only then reads the rest of the chunk from 0x5DC: length-prefixed segments, each copied in a block repeat (P:0EDA4, P:0EDB0). The baseband interrupt (P:0016 → P:23C3) is a task dispatcher: it saves lc and icr, then runs other tasks with interrupts enabled. If it lands in that read and the ARM has written the next chunk in the meantime, the DSP reads the new words as the rest of the old chunk. It then takes a wave word as a segment length (0xFDB1 in one S68 run), the block repeat's count comes out negative (lc 0xFDAF), and the copy runs on through the whole shared RAM, D:D000–DDFF, pipes included. The ARM then saw 0x5DB as a stray wave word (0x0000, 0x0146, 0x1996, 0x278D, 0x2FB6, 0x79BC) or still at 00FF, and every later command on every pipe timed out. Once it has read the whole chunk, the DSP clears COM flag 10 (MCS CFR = 0x0400) and raises the request interrupt (INT TOMCU = 2, the frame request of fact 7). The stock sends the next chunk only on that request: `midi_player_on_dsp_request` (EL71 A06E3AE8) calls `midi_player_submit_wavetable_chunk` (A06E3A2C) while the download runs, and that sends the chunk if 0x5DB reads 0xFFFF, or else reposts message 0x160F to itself and tries again. Sending the next chunk as soon as 0x5DB reads 0xFFFF (21–41 µs later) wedges the DSP in about a third of runs, and a fixed wait of 120 µs, the stock's pace, still does on the EL71 and S75: the tasks that preempt the copy can run for longer. FW89 waits for the request as well. The block repeat itself survives the interrupt: lc, the loop addresses and the nesting count were unchanged across it, and the emulator keeps them as the TeakLite manual says (4.41: 3.5.1, `bkrep`, `break`, `icr` 3.7.4). | s68, s75, el71 (FW89, emulated) | runs md-tr-k (`--trace-log 'DSP*'`: the DSP's shared writes, commands and block repeats); md-tb-s68-3 (a local emulator build that logs the block-repeat state at each interrupt and at the runaway); mask ROM 0801 disassembly (not kept); EL71 Ghidra | verified (emulated) |

## FW89's encoder against the traces

`lib/midi` was written from facts 7–16. Fed the six test files with the bank from the same
flash, its slot records match the T-MIDI-EL71 and T-MIDI-S75 records word for word, except:
- one bend: a semitone down gives fnum 651 where the stock sends 652.

## Open questions

- **Pan direction.** Outside notes say the DSP takes pan 127 as left. FW89 sends the stock's
  numbers either way. An emulator run with CC10 = 0 answers it.
- **Voices off** (fact 17) names only voices whose number is a multiple of 4, in the stock and in
  FW89. That does no harm while the route closes right after the stop; if the route ever stays open,
  every sounding voice must be released first.
- The headset graph was not traced: only the speaker's.
- MIDI during a call (TCH): layer 1's stock code writes D:12F4–1313, 1398–14D3, 18C4–1963,
  29AB–2A5F and 3A6B–3AC8 then ([dsp-memory-map.md](dsp-memory-map.md) fact 26), not the synth's
  D:4B6D–506C, but no call was traced with MIDI. Until one is, FW89 refuses to start MIDI and
  stops it (-EBUSY) while layer 1 holds `dsp_xram_claim()`. A ringtone before the traffic channel
  is not affected.
- The stock's behaviour when a MIDI and a PCM sound overlap.
- **The download's request (fact 21)** was found in the DSP code and the stock's ARM code; the stock
  traces were not checked for it. With FW89 waiting for it, 36 runs of `test/emu/midi_test.py`
  passed (12 per board). A request for another reason during a download would send the next chunk
  early, as on the stock. A failed download logs `dsp: MIDI wave download failed`, with the chunk
  and the word.
- The EL71 v41, S75 v47/v52 and S68 v31 were checked for the bank but not traced.
