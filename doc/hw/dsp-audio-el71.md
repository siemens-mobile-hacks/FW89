# DSP audio on the EL71

## Summary

The stock EL71 plays PCM through the 0801 stream's audio commands:
1. Configure scaling, the library, the PCM player, a processing graph (DCONF_JTAB), the I2S
   clock profile, volume and mic mode.
2. Set up the PMIC DAC.
3. Start the PCM player.

The ARM then refills a single buffer at shared D:D6DB on each DSP request and signals each
filled block with flag 8. The I2S output runs at one of three clock families, **32, 44.1 or
48 kHz**, chosen by the DCONF_2S profile and the matching PMIC DAC rate code. Mono and stereo
both work; the buffer is 160 words (mono, 32 kHz family) or 640 words (all other cases).

Stop is a fixed sequence that returns the DSP to an 8 kHz voiceband idle profile. Pause is a stop
followed by a full restart. AMR-NB voice memos are decoded **on the DSP** by the mask ROM (command
25, mode 0x0200), with the ARM feeding one storage-format frame every 20 ms. FW89 can use the same
path to play `.amr` files.

## Facts

Trace names: see [dsp-boot.md](dsp-boot.md#how-the-traces-were-made). Command names follow the
bsp (`third_party/bsp/unit/dsp/audio/board/siemens/commands.h`). "Pipe" is the runtime command
pipe ([dsp-boot.md](dsp-boot.md) fact 10). Parameter words are hex, in order.

### Playback sequence

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Start sequence** (pipe in brackets): 41 DSET_SCAL `2000 2000` [1]; 44 DCONF_LIB (mono or stereo form, fact 6) [1]; 45 DCONF_PCMA `len D6DB 0000 0400` [2] (configure, not running); 43 DCONF_JTAB graph records [1] (facts 20–24); 25 `0000 ×7` [2]; 43 `0002 4104 0003`, 43 `0001 803F` [1]; 37 DCONF_2S profile (fact 3) [1]; 40 DSET_VOL `4000 0000 0010 step` [1]; 42 DSET_MIC_MODE `0000` [1]; PMIC set-up (fact 12); 45 DCONF_PCMA `len D6DB len 0400` [2] = **start**. | el71 | trace T-EL71 (every start, e.g. 131.986988–131.987811 s); T-EL71-1 86.541511–86.542487 s; ARM PCs A0A7635E (COM_SET), LRs A0985DE1/A0985EAB/A0986591/A0985E79/A0985CCB/A0985DB3/A0985E09 | verified (emulated) |
| 2 | **len** (DCONF_PCMA word 0) = buffer length in words: 0x00A0 (160) for mono in the 32 kHz family, 0x0280 (640) for mono at 44.1/48 kHz and for all stereo. Word 1 = buffer address D:D6DB (shared word 0x6DB). The bsp's validated test uses 0x0280 at 44.1 kHz mono. | el71 | trace T-EL71; bsp `unit/dsp/audio/board/siemens/el71.c:305` | verified |
| 3 | **DCONF_2S profile** (11 words): `000C 0001 0007 0047 NUM0 DEN0 NUM1 DEN1 0015 TXCONF 0808`. NUM/DEN pairs seen: 32 kHz family `1010 0659 1040 0659`; 44.1 kHz `11B9 7EF4 11B9 1FBD`; 48 kHz `1018 0659 1060 0659`. TXCONF: `0710` mono, `0010` stereo. | el71 | trace T-EL71 (all starts); bsp `el71.c:264-268` (44.1 kHz profile) | verified |
| 4 | Read against the I2S register layout (NUM bit 12 = FREF 104 MHz, bits 0–10 numerator), the NUM0/DEN0 pairs give bit clocks of 104 MHz·16/1625 = 1.024 MHz, 104 MHz·441/32500 = 1.4112 MHz and 104 MHz·24/1625 = 1.536 MHz. NUM1/DEN1 give 4× those (128·fs master clock). TXCONF PERIOD (bits 3–4) = 2 means 32 bit clocks per frame, so fs = 32, 44.1 and 48 kHz. TXCONF bits 9–10 = 3 is mono with the left channel duplicated. | el71 | bsp `lib/data/dsp/I2S.cfg` (field layout) applied to fact 3 | inference (word-to-register mapping); values verified |
| 5 | Exactly these three clock profiles occur. Lower input rates (8, 22.05, 24 kHz files) start with the 32 kHz-family profile, mono form and 160-word buffer. Their flag-8 period nevertheless follows the file rate (fact 9). | el71 | trace T-EL71 | verified (emulated) |
| 6 | **DCONF_LIB** forms. Mono: `0004 003E 0010 8008 00A0 00A0 00A0 0960 0000 06A5 0004 0000 0004 0000`. Stereo: `0004 003E 0020 8008 00A0 00A0 00A0 0960 0001 0400 0004 0000 0004 0005`. The stock firmware first sends `0000 0000 0000 0000 00A0 00A0 00A0 0960 0000 05DC 0000 0000 0004 0000` once after boot and the mono form at the switch-on melody. | el71 | trace T-EL71 (all starts), boot at 3.384748 s | verified |
| 7 | **Rates and formats seen working** (file → profile, buffer, PMIC 0x59, flag-8 period): 8 kHz mono → 32 kHz family, 160, 0x60, 20.0 ms; 22.05 kHz mono → 32 kHz family, 160, 0x60, 7.0–7.3 ms; ≈24 kHz mono → 32 kHz family, 160, 0x60, 6.5 ms; 32 kHz stereo → 32 kHz family, 640, 0x60, 9.95 ms; 44.1 kHz mono → 44.1, 640, 0x70, 14.51 ms; 44.1 kHz stereo → 44.1, 640, 0x70, 7.25 ms; 48 kHz mono → 48, 640, 0x80, 13.31 ms; 48 kHz stereo → 48, 640, 0x80, 6.67 ms. Each period equals buffer words ÷ (rate × channels). | el71 | trace T-EL71 113–237 s (decoded per start); untraced 44.1 kHz stereo run: captured WAV is 440 Hz for the file's 18 s | verified (emulated) |
| 8 | **Block protocol:** one buffer, refilled whole. The DSP requests the next block with ARM interrupt VIC 0x3A (source in SCU_DSP_SRC1); the ARM writes `len` words from D:D6DB and sets COM_SET bit 8 (flag 8). No other shared word is written per block. | el71 | trace T-EL71 183.45–183.53 s and 131.99–132.05 s (ARM writes 0x6DB–0x77A or 0x6DB–0x95A, then flag 8 at PC A0985F76); bsp `el71.c:320-323` (buffer offset, response flag BIT(8)) | verified (emulated) |
| 9 | With identical commands and per-block writes, 8 kHz and 22.05 kHz files give flag-8 periods of 20.0 ms and about 7.2 ms. How the DSP learns the input rate below 32 kHz is not visible in the ARM-side traces (open question 1). | el71 | trace T-EL71 154.15 s vs 183.40 s (commands identical, only PCM data differs) | verified (observation) |
| 10 | **Stereo sample order:** interleaved 16-bit words (stereo form, TXCONF 0x0010). Which word is left was not checked (open question 2). | el71 | trace T-EL71 | inference |
| 11 | **Stop sequence:** 45 `len D6DB 0000 0400` [2]; 25 `0000 0000 0000 7FFF 0000 7FFF 0000` [2]; 40 `0000 0000 0010 0001`; 42 `0001`; 43 `0001 0001`; 36 `0000 0000 0000`; 45 `0240 D6DB 0000 0000` [2]; 49 `0140 4CAD 0000 05DD` [2]; 37 ×4 (voiceband idle profiles `0000 8004 …`, `0000 8002 …`, `0000 8001 …`, `0000 2007 0…`); 44 `0001 0000 0001 0000 00A0 00A0 00A0 0960 0000 0000 0000 0000 0004 0000`; 50 `0008 0000` [2]; 50 `0004 0000` [2]. Then the DSP clock is gated ([dsp-boot.md](dsp-boot.md) fact 13). | el71 | trace T-EL71-1 93.552824–93.553211 s; T-EL71 every stop | verified (emulated) |
| 12 | **PMIC (D1094xx) at start**, loudspeaker: 0x5B I2S_RX_CONTROL = 0x72; 0x5A STEREO_MODE = 0x03; 0x59 SAMPLE_RATE = 0x60 / 0x70 / 0x80 (DAC code 6/7/8 for the 32/44.1/48 kHz families); 0x52 DAC_CONTROL = 0x72; 0x4F SWITCH_MUX_4 = 0x03; 0x42 MONO_CONTROL = 0x02; 0x50 AMPLIFIER_GAIN_4_5 = 0x80 \| gain (0x88 at volume step 10). | el71 | trace T-EL71 131.987339–131.987574 s and every start | verified (emulated) |
| 13 | **PMIC at stop:** 0x50 = 0xB9 and 0x53 = 0xB9 (gain 0x39 = mute); 0x42, 0x43, 0x4B, 0x52 = 0; 0x5A = 0x03; 0x48, 0x4C (twice each), 0x4A, 0x4E, 0x56, 0x49, 0x4D, 0x57, 0x4F, 0x55, 0x4D = 0. | el71 | trace T-EL71 132.148076–132.150467 s | verified (emulated) |
| 14 | **Pause** is not a DSP state: the stock player sends the stop sequence (fact 11) on pause and the full start sequence (fact 1) on resume. | el71 | trace T-EL71-1 (pause/resume markers) | verified (emulated) |
| 15 | **Underrun:** when the ARM falls behind (heavy tracing at 44.1/48 kHz), the stock player sends the stop sequence on its own after 100–450 ms. What the DSP outputs while it waits for a late block was not observed. | el71 | trace T-EL71 (44.1/48 kHz starts end after 0.1–0.6 s) | verified (player behaviour, emulated) |

### Volume

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | DSET_VOL (40) = `flags 0000 0010 step`. While playing, flags = 0x4000. The stop sequence sends `0000 0000 0010 0001`. | el71 | traces T-EL71, T-EL71-1; bsp `el71.c:74,236,275` | verified |
| 17 | The volume keys change only `step`, one per key press (seen 8, 9, 10, 11, 12; the player starts at 10). Each change is a single DSET_VOL with no other DSP command. | el71 | trace T-EL71-1 102.83–108.68 s | verified (emulated) |
| 18 | Word 2 = 0x0010 suggests 16 steps (range 1–16). The UI's lowest step maps to PMIC gain 0x39 (mute). | el71 | traces; bsp `el71.c` | inference (range) |
| 19 | The PMIC gain (reg 0x50 bits 0–5) is set together with the start: 0x08 at step 10. Gain per step for the other steps was not tabulated (open question 3). | el71 | trace T-EL71 | verified (one point) |

### DCONF_JTAB (processing graph)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | Each DCONF_JTAB (43) command carries one record. Word 0 = number of words that follow. Word 1 = node header: bits 15–13 group, bits 12–8 node index, bit 7 flag, bits 6–0 **block type**. Parameters follow. `0001 0000` clears the graph; `0001 0001` is sent at stop; `0001 803F` (group 4, type 0x3F) closes a group. Word 0 = 0xFFFE updates a parameter of an existing node (S75 only, [dsp-audio-s75.md](dsp-audio-s75.md)). | el71, s75 | mask ROM listing `third_party/bsp/rom/dsp/0801.txt` P:4738 (handler, dispatch table D:519D); traces T-EL71, T-S75-WAV | from stock code + verified (traffic) |
| 21 | **Block types in the EL71 music graph** (type: parameter count, example): 0x16: 1 (`1430`); 0x51: 10 (coefficients); 0x60: 9 (`01C2 FF38 0025 8CCC 0198 032F 7F8B 0001 0005`); 0x17: 1 (`32B7`); 0x59: 20 (three groups `0000 2000 0000 0000 0000 0000 7FFF` with a trailing word); 0x5E: 2 (`FFFF 0005`); 0x29: 1 (`0006`); 0x06: 1 (`0006`); 0x07: 1; 0x03: 1; 0x0C: 10 (coefficients); 0x04: 1. | el71 | trace T-EL71 154.152244 s (22.05 kHz start) | verified (traffic) |
| 22 | **Coefficient blocks** (types 0x51, 0x0B, 0x0C on the EL71; 0x09, 0x0A on the S75) carry 10 words, e.g. `886F 87BA 76B2 71A2 787A 7657 7468 6DC9 73D5 7FFF`. Their layout (two 5-coefficient biquads, Q-format, band count) is **not decoded**. | el71 | trace T-EL71 | verified (values); format open |
| 23 | The AMR graph uses group 2 nodes: 0x0B (10 coefficients), 0x17 `4000`, 0x07 `0000`, 0x1A, 0x04 `0000`, 0x5E `FFFF 0005`. | el71 | trace T-EL71 212.879 s (AMR start) | verified (traffic) |
| 24 | EQ presets: not exercised (the stock player's EQ menu wasn't changed). How many bands an EQ can have is open (open question 4). | el71 | – | open |

### AMR

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 25 | The stock firmware decodes AMR-NB voice memos **on the DSP**. Command 25 (a mask ROM handler: IDs 1–34 don't go through the stream) with `0200 0000 0000 0000 7FFF 0000 0000` starts decoding. `0000` (one word) ends it, followed by the stop sequence. | el71 | trace T-EL71 212.879757 s (start), 213.438569 s (end) | verified (emulated: the captured WAV holds speech-like audio) |
| 26 | AMR start: 41 `2000 2000`; 44 `0004 0000 0004 0000 00A0 00A0 00A0 0960 0000 0000 0006 0000 0006 0000`; graph (fact 23) and 43 `0001 803F`; 44 `0004 003E 0004 8008 00A0 00A0 00A0 0960 0000 0000 0006 0000 0006 0000`; 37 `0060 8004 0000 0023 4A80 0022 1C36 0…` (20 words, AFE line profile); 37 `0000 4000 0…` (11 words); 40 `4000 0000 0010 000A`; 42 `0000`; 25 `0200 …` (fact 25). No DCONF_PCMA: the output goes through the AFE at 8 kHz, not I2S. | el71 | trace T-EL71 212.879297–212.879757 s | verified (emulated) |
| 27 | Frames: every 20 ms the ARM writes one AMR-NB frame as stored in the `.amr` file (header byte + 12, 13, 15, 17, 19, 20, 26 or 31 bytes for modes 4.75–12.2, 5 for SID) from shared byte offset 0x202 (D:D101), then sets COM_SET bit 13 (flag 13). | el71 | trace T-EL71 (flag 13: 28 sets, 20.00 ms median, PC A0985F76) | verified (emulated) |
| 28 | FW89 can play `.amr` files with this path (stream-independent mask ROM decoder, ARM only copies frames). | el71 | facts 25–27 | inference |

### Clock and load

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 29 | The DSP runs at PHASE1 = 138.67 MHz while active (CGU_CON2 DSP_CLKSEL = 3) and is gated off (DSP_CLKSEL = 7) between jobs. | el71 | [dsp-boot.md](dsp-boot.md) facts 3, 13; [clocks.md](clocks.md) fact 3 | verified (emulated) |
| 30 | DSP load idle vs playing was **not measured**: the emulator's traces show no DSP cycle or idle counters (open question 5). | el71 | – | open |

## Sequence (FW89 PCM playback, from the stock order)

1. Boot the stream ([dsp-boot.md](dsp-boot.md)).
2. 41 `2000 2000`; 44 mono or stereo form; 45 `len D6DB 0000 0400`.
3. Graph: 43 records (stock graph as in fact 21, or FW89's own once the format is known).
4. 25 `0000 ×7`; 43 `0002 4104 0003`; 43 `0001 803F`.
5. 37 clock profile for 32/44.1/48 kHz with TXCONF 0x0710 (mono) or 0x0010 (stereo).
6. 40 `4000 0000 0010 step`; 42 `0000`.
7. PMIC: 0x5B, 0x5A, 0x59 (rate code), 0x52, 0x4F, 0x42, 0x50 (fact 12).
8. Fill D:D6DB with the first block, 45 `len D6DB len 0400`.
9. On each VIC 0x3A request: write `len` words at D:D6DB, set flag 8.
10. Stop: fact 11 sequence and fact 13 PMIC writes.

## Open questions

1. **Input rates below 32 kHz.** With the same commands, the DSP consumes 8 kHz data at 160 words
   per 20 ms and 22.05 kHz data at 160 words per 7.2 ms. No rate word was found in the commands
   or in shared RAM (all ARM writes outside the buffer compared). It may be derived inside the
   DSP or set by a code path not in the trace. Until settled, FW89 should resample to 32, 44.1 or
   48 kHz on the ARM, the three rates with their own clock profiles. 11.025, 12 and 16 kHz files
   gave no clearly attributable start in the traces.
2. **Stereo channel order.** Prepared but not done: play the 32 kHz stereo test file (440 Hz left,
   880 Hz right) untraced and check the WAV channels.
3. **Volume curve:** PMIC gain and DSP gain per step beyond step 10.
4. **JTAB coefficient format and EQ band count:** needs the mask ROM's block handlers (dispatch
   table D:519D) read for types 0x51/0x0B/0x0C, and the player's EQ presets traced.
5. **DSP load:** needs a DSP-side idle counter or instruction count from the emulator.
6. **Headset routing:** not traced. Next step: `--accessory headset-stereo` (if the EL71 board
   supports it) and compare the PMIC writes with fact 12.
