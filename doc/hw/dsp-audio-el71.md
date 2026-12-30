# DSP audio on the EL71

The DSP commands, processing graphs, PMIC writes and buffer protocol with which the stock EL71 plays
PCM and AMR and records the microphone.

## Summary

The stock EL71 plays PCM through the 0801 stream's audio commands:
1. Configure scaling, the library, the PCM player, a processing graph (DCONF_JTAB), the I2S
   clock profile, volume and mic mode.
2. Set up the PMIC DAC.
3. Start the PCM player.

The ARM then refills a single buffer at shared D:D6DB on each DSP request and signals each
filled block with flag 8. The I2S output runs at one of three clock families, **32, 44.1 or
48 kHz**, chosen by the DCONF_2S profile and the matching PMIC DAC rate code. Mono and stereo
both work; the buffer is 160 words for files below 32 kHz (mono) and 640 words for every file at
32, 44.1 or 48 kHz, mono or stereo (fact 46). The processing graph depends on the output, the
channel count and the rate, not on the file format (facts 42–49).

Stop is a fixed sequence that returns the DSP to an 8 kHz voiceband idle profile. Pause is a stop
followed by a full restart. AMR-NB voice memos are decoded **on the DSP** by the mask ROM (command
25, mode 0x0200), with the ARM feeding one storage-format frame every 20 ms. FW89 decodes `.amr`
files on the ARM instead.

**The microphone gives 16-bit mono at 16 kHz at most:** the voice converter has no higher rate. FW89
records through the mask ROM's PCM recorder at that rate; the stock itself records 8 kHz AMR (facts
56–65).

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
| 9 | With identical commands and per-block writes, 8 kHz and 22.05 kHz files give flag-8 periods of 20.0 ms and about 7.2 ms. How the DSP learns the input rate below 32 kHz is not visible in the ARM-side traces (fact 52; open question 1). | el71 | trace T-EL71 154.15 s vs 183.40 s (commands identical, only PCM data differs) | verified (observation) |
| 10 | **Stereo sample order:** interleaved 16-bit words (stereo form, TXCONF 0x0010). The first word is the left channel (fact 50). | el71 | trace T-EL71 | inference |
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
| 19 | The PMIC gain (reg 0x50 bits 0–5) is set together with the start: 0x08 at step 10. The other steps: facts 38–39. | el71 | trace T-EL71 | verified (one point) |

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
| 28 | `.amr` files could be played with this path (stream-independent mask ROM decoder, the ARM only copies frames). FW89 doesn't use it. | el71 | facts 25–27 | inference |

### Clock and load

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 29 | The DSP runs at PHASE1 = 138.67 MHz while active (CGU_CON2 DSP_CLKSEL = 3) and is gated off (DSP_CLKSEL = 7) between jobs. | el71 | [dsp-boot.md](dsp-boot.md) facts 3, 13; [clocks.md](clocks.md) fact 3 | verified (emulated) |
| 30 | DSP load idle vs playing was **not measured**: the emulator's traces show no DSP cycle or idle counters (open question 5). | el71 | – | open |

### Interrupts, PMIC paths, volume, headset

Traces T-EL71-HS, T-EL71-GPIO and FW89 runs F-EL71
([dsp-boot.md](dsp-boot.md#how-the-traces-were-made)).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 31 | **Block request interrupt:** VIC 0x3A (SCU_DSP_SRC1). The stock ISR reads SCU_DSP_SRC1 (0x3000: SRE and SRR) and writes it back with CLRR (0x7000), then acknowledges the VIC; the refill and flag 8 (PC A0985F76) follow from a task about 115 µs later. FW89 clears the request the same way and refills from the interrupt itself. | el71 | trace T-EL71-HS (PCs A09858BA/A09858C2; 3041 SRC1 interrupts during playback, no other DSP line) | verified (emulated) |
| 32 | **SIM supply at boot.** The stock writes SUPPLY_VOLTAGE_2 (0x0A) = 0x06, then enables VSIMREGA with SUPPLY_ENABLE_1 (0x06) bit 4 (0x0D → 0x1D). The S75 does the same at 1.842 s. VAUDREGA is bit 6 and stays clear through EL71 headset playback. See [PMIC names](pmic.md) and [headset capture](../emu-gaps/2026-12-29-s66-headset-supply.md). | el71, s75 | trace T-EL71-HS 2.0877 s; T-S75-WAV2 1.842 s | verified (emulated) |
| 33 | Boot also writes every amplifier gain 0x40–0x54 as 0x39 (mute; 0x44 = 0x79) and STEREO_MODE (0x5A) = 0x03. | el71, s75 | traces T-EL71-HS, T-S75-WAV2 (boot) | verified (emulated) |
| 34 | **Headset hot plug during playback:** the stock player sends the stop sequence (facts 11, 13), then the start sequence of fact 1 with a different graph: 43 `000B 6008 0000 0000 0000 0000 2D41 0000 0000 0000 0000 7FFF`, the 0x59 node (as in fact 40) at index 1, `0003 625E FFFF 0005`, `0002 6306 0000`, `0001 0000`, `0002 0107 0000`, `0002 0203 0003`, `000B 400C …` (as in fact 40); after 25 only 43 `0002 4104 0003` (no `0001 803F`). DCONF_LIB, DCONF_2S and DCONF_PCMA are those of the loudspeaker (mono form, 44.1 kHz). | el71 | trace T-EL71-HS 66.567458–66.569316 s | verified (emulated) |
| 35 | **Headset PMIC writes:** 0x5B = 0x72, 0x5A = 0x03, 0x59 = 0x70, 0x52 = 0x72; then **0x55 SWITCH_MUX_5 = 0x0C, 0x43 STEREO_CONTROL = 0x22**, DSET_VOL, DSET_MIC_MODE, **0x53 AMPLIFIER_GAIN_7_8 = 0x80 \| gain** (0x97 at step 13), start. 0.1–0.3 s later the player also writes 0x40 (AMPLIFIER_GAIN_0) with the headset gain and sends 43 `FFF7 0007 0800 …` updates: the SRT player's tone generator ([srt.md](srt.md) fact 20). | el71 | trace T-EL71-HS 66.568846–66.872095 s | verified (emulated) |
| 36 | In the emulator's PMIC model the loudspeaker is the MONO output (MONO_CONTROL, SWITCH_MUX_4, GAIN_4_5 path 4) and the headset the STEREO output (STEREO_CONTROL, SWITCH_MUX_5, GAIN_7_8 path 7); a gain code is 1.5 dB (130 dB·10 − 150·code mB), 0x39 mutes. | el71 | emulator `d1094xx.c` (pmb887x-emu, read only); bsp board file `siemens-el71.toml` (loudspeaker PMIC:MONO, HEADSET_STEREO PMIC:STEREO) | from emulator model |
| 37 | **I2S2 pins at each audio start** (both phones): for GPIO 31, 32, 33, 34, 102, 103 in turn the stock reads the pin, writes it back with ENAQ set, then writes 0x00002410 (output ALT0, peripheral-controlled, pull-up) or, for RX (32), 0x00002001 (input ALT0, pull-up). | el71, s75 | traces T-EL71-GPIO, T-S75-GPIO (EL71 PCs A04D186C/A04D1878/A04D1884) | verified (emulated) |
| 38 | **Loudspeaker gain per step** (0x50 = 0x80 \| code): step 1 → 0x39 (mute, DSET_VOL flags 0x0000), steps 2–16 → 0x18, 0x16, 0x14, 0x12, 0x10, 0x0E, 0x0C, 0x0A, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02 (seen for steps 7–13; the rest of the list is the bsp's `SPEAKER_GAIN_CODES`, consistent with every value seen). Before each change the stock also writes 0x42 = 0x0A and 0x44 = 0x62 (the key click), not part of the volume. Captured levels of the 0.5-amplitude test WAV: step 7 −35.9, 8 −32.9, 9 −29.9, 10 −26.9, 11 −25.4, 12 −23.9, 13 −22.4 dBFS: **3.0 dB per step up to step 10, 1.5 dB above**. DSET_VOL's step word changes nothing in the capture: the level comes from the PMIC code alone. FW89 measured step 8 → 10 as 6.00 dB. | el71 | trace T-EL71-HS (volume keys before the plug) and its WAV; bsp `unit/dsp/audio/board/siemens/el71.c` (table); FW89 run F-EL71 | verified (emulated; the real D1094's step size is unknown) |
| 39 | **Headset gain per step** (0x53 = 0x80 \| code): step 1 → 0x39, steps 2–16 → 0x31 − 2·step (0x2D … 0x1D at step 10 … 0x11 at step 16): 3.0 dB per step (captured: step 2 −60.1 dBFS … step 16 −18.1 dBFS). | el71 | trace T-EL71-HS (volume keys after the plug) and its WAV | verified (emulated) |
| 40 | **44.1 kHz mono loudspeaker graph** (DCONF_JTAB records, one per command): `0002 6016 1430`; `000B 6108 8574 8104 7A51 7DFE 7AC7 C96C E7B4 3AD7 1E7D 7FFF`; `000A 6260 01C2 FF38 0025 8CCC 0198 032F 7F8B 0001 0005`; `0002 6317 32B7`; `000B 640A CD78 EB85 3F1C 1BAA 65E1 BF98 E560 2F3F 0658 782A`; `0002 6515 7FFF`; `0015 6659 0000 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 0000`; `0003 675E FFFF 0005`; `0002 6806 0000`; `0001 0000`; `0002 0107 0000`; `0002 0203 0003`; `000B 400C B087 BA16 4F79 320E 4F79 AFE0 AEDC 5C05 4DFC 6FEF`. Word 0 counts the words after it, so the 0x59 record ends with a 0x0000 the decoded listings of earlier traces dropped. The 48 kHz mono graph is the same, the 32 kHz one differs (fact 46). | el71 | trace T-EL71-HS 31.546005–31.546214 s (pipe 1 words read from the shared-RAM writes) | verified (emulated) |
| 41 | **Block requests at start:** after the first block (written before the start command), the DSP asks for the next ones 0.3, 1.1 and 5.8 ms apart, then every 14.5 ms (44.1 kHz mono, 640 words): it holds about four blocks. So a stop right after the last block cuts about four blocks (≈ 60 ms) of sound; FW89 answers six more requests with silence before the stop sequence and the capture then holds the whole tone (3.000 s requested, 2.998–2.999 s measured, no dropout). The capture ends with a DC step and ramp of up to −29 dBFS over about 13 ms after the stop. | el71, s75 | trace T-EL71-HS 31.5468 s (flag 8 times); FW89 runs F-EL71, F-S75 and their WAVs | verified (emulated) |

### Stereo and the graphs per rate

Traces T-EL71-ST, T-EL71-ST2, T-EL71-ST-HS, T-EL71-ST-HS3
([dsp-boot.md](dsp-boot.md#how-the-traces-were-made)): the stock Media player on 4 s test files, 440
Hz in the left channel and 880 Hz in the right (stereo) or 440 Hz (mono), amplitude 0.5, at the
default step 10. Records are written as in fact 40: one DCONF_JTAB command each, word 0 counting the
words after it.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 42 | **Stereo start on the loudspeaker:** fact 1's sequence with the stereo DCONF_LIB of fact 6, DCONF_PCMA len 0x0280, the rate's graph (facts 43–45), `0002 4104 0003`, `0001 803F` after 25, and DCONF_2S with TXCONF 0x0010. The PMIC writes are fact 12's, unchanged: 0x52 = 0x72, 0x4F = 0x03, 0x42 = 0x02 (the loudspeaker stays the MONO output). Flag 8 every 10.00, 7.27 and 6.69 ms at 32, 44.1 and 48 kHz (640 words ÷ (rate × 2)). | el71 | T-EL71-ST 31.957131–31.958107 s (32 kHz), 36.224427–36.225389 s (44.1 kHz), 40.537431–40.538407 s (48 kHz) | verified (emulated) |
| 43 | **Loudspeaker stereo graph, 32 kHz:** `0002 6016 1430`; `0002 6116 1430`; `000B 6208 8958 85CC 74E0 74F2 787A 50FF 3B69 4FE2 5F8A 5634`; `000B 6309 8958 85CC 74E0 74F2 787A 50FF 3B69 4FE2 5F8A 5634`; `000A 6460 01C2 FED4 001B 8CCC 7FFF 7FFF 7FEF 0001 0005`; `0001 6502`; `0002 6615 7FFF`; `0002 6715 7FFF`; `0002 6817 32B7`; `0002 6917 32B7`; `000B 6A0A E666 0312 1572 0A86 7FFF E08C 0937 32C2 0207 7054`; `000B 6B0B E666 0312 1572 0A86 7FFF E08C 0937 32C2 0207 7054`; `0002 6C17 32B7`; `0002 6D17 32B7`; `0002 6E17 32B7`; `0002 6F17 32B7`; `0015 70D9 0000 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 2000 0000 0000 0000 0000 7FFF 0000`; `0015 71DA` (the same 20 words); `0003 72DE FFFF 0005`; `0001 73DF`; `0002 7486 0000`; `0001 0000`; `0002 0107 0000`; `0002 0203 0003`; `000B 400C B087 BA16 4F79 320E 4F79 AFE0 AEDC 5C05 4DFC 6FEF`. Each per-channel block appears twice (0x08/0x09, 0x0A/0x0B, 0xD9/0xDA = 0x59 with bit 7), as on the S75 (dsp-audio-s75.md fact 7). | el71 | T-EL71-ST 31.957238–31.957560 s; T-EL71-ST2 47.0279 s (MP3, identical) | verified (traffic) |
| 44 | **Loudspeaker stereo graph, 44.1 kHz:** as fact 43 except `000B 6208 840C 82A8 7BB9 7ACC 7C30 C96C E7B4 3AD7 1E7D 7FFF` (and 6309 with the same words), `000B 6A0A DFB5 FA0F 1C9B 16B5 4E5E 0000 0000 0000 0000 7FFF` (and 6B0B), and nodes 0x0C/0x0D are `0002 6C15 7FFF`, `0002 6D15 7FFF` with no 0x0E/0x0F, so the later nodes are numbered two lower: `0015 6ED9 …`, `0015 6FDA …`, `0003 70DE FFFF 0005`, `0001 71DF`, `0002 7286 0000`. | el71 | T-EL71-ST 36.224534–36.224842 s; T-EL71-ST2 37.4189 s (MP3, identical) | verified (traffic) |
| 45 | **Loudspeaker stereo graph, 48 kHz:** as fact 43 except `000B 6208 8568 81FB 7A6A 7C1F 7AC7 C96C E7B4 3AD7 1E7D 7FFF` (and 6309) and `000B 6A0A CB42 235B 2EB9 284C 7FFF 0000 0000 0000 0000 7FFF` (and 6B0B). | el71 | T-EL71-ST 40.537516–40.537804 s | verified (traffic) |
| 46 | **Mono at 32 kHz** (a 32 kHz file): len 0x0280, not 0x00A0 (flag 8 every 20.00 ms), and its own graph: `0002 6016 1430`; `000B 6151 8958 85CC 74E0 74F2 787A 50FF 3B69 4FE2 5F8A 5634`; `000A 6260 01C2 FF38 0025 8CCC 0198 032F 7F8B 0001 0005`; `0002 6317 32B7`; `000B 640A E666 0312 1572 0A86 7FFF E08C 0937 32C2 0207 7054`; `0002 6517 32B7`; `0002 6617 32B7`; `0015 6759` (fact 40's 20 words); `0003 685E FFFF 0005`; `0002 6906 0000`; `0001 0000`; `0002 0107 0000`; `0002 0203 0003`; `000B 400C B087 …` (as fact 40). The 160-word buffer of facts 2 and 5 is only for files below 32 kHz. **Mono at 44.1 and 48 kHz** sends exactly fact 40's graph. | el71 | T-EL71-ST 44.841401 s (32 kHz), 49.094774 s (48 kHz); T-EL71-ST2 32.781402 s (44.1 kHz WAV), 42.303901 s (44.1 kHz MP3), 51.486294 s (48 kHz, 1 kHz tone) | verified (emulated) |
| 47 | The graph doesn't depend on the file's format or content: WAV and MP3 files at the same rate and channel count, and a 1 kHz and a 440 Hz file, give identical records. | el71 | T-EL71-ST vs T-EL71-ST2 (facts 43, 44, 46) | verified (traffic) |
| 48 | **Headset graphs.** Mono: fact 34's graph at 32, 44.1 and 48 kHz. Stereo at 32 kHz: `000B 6008 0000 0000 0000 0000 2D41 0000 0000 0000 0000 7FFF`; `000B 6109` (same words); `000B 620A 0000 0000 0000 0000 7FFF 0000 0000 0000 0000 7FFF`; `000B 630B` (same words); `0015 64D9 …`, `0015 65DA …` (fact 40's 20 words); `0003 66DE FFFF 0005`; `0001 67DF`; `0002 6886 0000`; `0001 0000`; `0002 0107 0000`; `0002 0203 0003`; `000B 400C B087 …` (fact 40). Stereo at 44.1 and 48 kHz: the same with `000B 6008 DC24 0419 27BC 475F 65E1 B6AD 9B69 2AA8 5D45 7FFF` (and 6109) and `000B 620A 4F9E B8C5 9596 54FD 8000 3E96 C091 0000 0000 8000` (and 630B). After 25 only `0002 4104 0003`, as for mono. A start after a hot plug and a fresh start on the headset send the same graph. | el71 | T-EL71-ST-HS 35.687037 s (32 kHz stereo after the plug), 36.598239 s (44.1 kHz), 41.139724 s (48 kHz), 45.653320 s and 50.124332 s (mono 32 and 48 kHz); T-EL71-ST-HS3 37.017025 s (fresh 32 kHz stereo start), 41.491348 s (44.1 kHz) | verified (traffic) |
| 49 | **Headset PMIC for stereo:** 0x5B = 0x72, 0x5A = 0x03, 0x59 = rate code, **0x52 DAC_CONTROL = 0x70** (mono: 0x72), DCONF_2S, 0x55 = 0x0C, **0x43 STEREO_CONTROL = 0x01** (mono: 0x22), DSET_VOL, DSET_MIC_MODE, 0x53 = 0x80 \| gain (0x9D at step 10). | el71 | T-EL71-ST-HS 35.687–35.688 s, 36.598–36.599 s; mono for comparison 45.6533 s | verified (emulated) |
| 50 | **Channel order:** the first word of each interleaved pair is the left channel. Captures of the 440 Hz-left/880 Hz-right files hold 440 Hz in the left and 880 Hz in the right channel at 32, 44.1 and 48 kHz on the loudspeaker and at 32 and 44.1 kHz on the headset (the stock player passes the files' sample order through). | el71 | WAVs of T-EL71-ST (4.5–16.5 s) and T-EL71-ST-HS3 (9–17 s) | verified (emulated) |
| 51 | **Captured levels** at step 10, loudspeaker, of the 0.5-amplitude tones (left/right): 32 kHz stereo −23.8/−23.0, 44.1 kHz stereo −22.7/−22.5, 48 kHz stereo −27.0/−27.3, 32 kHz mono −26.1, 48 kHz mono −26.9 dBFS. Headset step 10: 32 kHz stereo −36.1/−36.1, 44.1 kHz stereo −33.8/−33.5 dBFS. So the graphs shape the response per rate; the coefficient format is still not decoded (open question 4). | el71 | the same WAVs, 1 s windows | verified (emulated) |
| 52 | **The script's rate profiles.** The media player's DCONF_2S data (opcode 25) is a run of fact 3's 11-word profiles, separated by `0419 4A17`. Nine are mono (TXCONF 0710) and the next are stereo (0010), in the selector's rate order 8, 11.025, 12, 16, 22.05, 24, 32, 44.1 and 48 kHz. All seven rates up to 32 kHz have the 32 kHz family's `1010 0659 1040 0659`; 44.1 kHz has `11B9 7EF4 11B9 1FBD` and 48 kHz `1018 0659 1060 0659`. So below 32 kHz the I2S runs at 32 kHz and the DSP converts the rate (facts 5, 9). The S75, S68 and E71 hold the same 24 records. | el71, s75, s68, e71 | fullflash words: EL71 A08131A4–A08136AE, S75 A03FB58A–A03FBC3A, S68 A03BF8F8–A03BFE02, E71 A080C076–A080C370 | verified (static) |
| 53 | **16 to 24 kHz play at the file's rate with 640-word blocks.** FW89's player started through the stock script with the 16, 22.05 and 24 kHz selectors fills D:D6DB in 640-word blocks (the stock uses 160 for mono below 32 kHz). A tone per rate came out at its own frequency for its whole two seconds, with no underrun; MP3s at 22.05 kHz mono play the same way (direct output). At 8, 11.025 and 12 kHz the request count is right and nothing underruns, but the capture misses the tone or cuts it short (open question 1). | el71 | emulator, a tone per rate through `platform/dsp/pcm.c`; `test/emu/mp3_dsp_test.py` | verified (emulated) for 16–24 kHz |
| 54 | **DSET_SCAL doesn't scale media playback.** Command 41's mask ROM handler (P:471C–4727) stores its two words at D:ECF8 and D:ECFB; during playback they read 0x2000 and 0x2000, with ECF9–ECFA at 0. The readers are the mask ROM scale blocks at P:E3AA–E3D7, which take 0x2000 as unity (Q13). The media graphs (facts 43–48) don't run them: a DSET_SCAL of 0x1000/0x3000 sent during playback leaves the captured level unchanged. Media volume is the PMIC gain code alone (facts 38–39). | el71 | emulator: `fw89 dsp-mem` reads, a DSET_SCAL sent during a tone; mask ROM disassembly | verified (emulated) |
| 55 | **A block request is left while flag 8 is still set.** The PCM player's request op (EL71 A06E47FE, its ops table filled at A06E4D88 with the player's flag, 8) first reads COM_STATUS (0xF6000024) for that flag through A0985FC0. If the flag is set (the DSP hasn't taken the last block), it does nothing for that request: no write to D:D6DB, no flag, no retry. Otherwise it copies the next block from its own buffer into D:D6DB and sets flag 8 (A0985F34, COM_SET 0xF600001C). Only the first block, written by the start routine A06E48C0 before 45, skips the check (a word at A8F02550 set to 1 there and cleared by the request op). The MIDI frames (flag 10) and AMR frames (flag 13, A06E05AC) follow the same rule. Flag clear is A0985F7A (COM_CLR 0xF6000020). So the stock never writes D:D6DB twice between two takes by the DSP. | el71, s75, s68 | EL71 Ghidra (addresses in the row); S75v47 the same op at A0310554 (flag reader A09A2D4A), S68v52 at A0305FCE (flag reader A0B25756), `tools/re/ghidra_facts.sh` | verified (static) |

### Microphone

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 56 | **The stock sound recorder records AMR through the DSP's voice memo.** Organizer > Sound recorder, Record (EL71v45, emulator with `--mic` and `tools/emu/micfeed.py` feeding a 1 kHz tone at −12 dBFS): the script's "on" (audio-scripts.md fact 62) then VM_CMD 25 on pipe 2 `4100 7FFF 0000 0000 0000 0000 0000` starts it; stop is 25 `0000 7FFF 0000 …`, then the normal off sequence. No PMIC write at record start. Every 20 ms the DSP sets COM flag 0x4000; the ARM reads the AMR frame from shared word 0xF0 (DSP_RAM byte offset 0x1E0; header 0x24, mode 4 = 7.95 kbit/s) and clears the flag with COM_CLEAR. The recording played back holds the 1 kHz tone (11.8–18.0 s of the playback capture, −36.6 dBFS). | el71 | trace 47.806733–47.807040 s (start), 54.132309 s (stop); flag read PC A0986010 (LR A0985FC9), clear A0985FBC, frame readers A06E0DB8 / A058C0DC | verified (emulated) |
| 57 | **Mask ROM 0801's voice memo.** VM_CMD's handler P:2AF9 stores the mode word at D:7D90/7D91; the dispatcher (P:683A–6899) sends bits 8–9 to P:68A6: bit 8 record (P:6A58), bit 9 play (P:6B05). Bits 12–14 are the AMR mode. Record encodes the 160-word uplink PCM block at **D:3C0E** (20 ms at 8 kHz, copied from D:3CAE by P:68ED) with work at D:3A6B–3AC8, and writes the frame for the ARM at D:EDB0 (shared word 0xF0). So the microphone's 8 kHz PCM is in D:3C0E while a recording runs, readable with READ_DSP (33) on each flag 0x4000. The work range overlaps the DSP decoders' D:3800–3A7F. | el71 | mask ROM 0801 disassembly (addresses in the row) | from mask ROM code; the PCM read: fact 58 |
| 58 | **Mask ROM 0801's PCM recorder is VM_CMD mode 0x0010.** Its start (P:6C2F) sets the write pointer D:521A to D:4A95 and clears COM flag 6. For each 160-word uplink frame at D:3C0E (P:6BFE–6C2E): with flag 6 still set the frame is dropped (test of D:DE90 at P:6C03–6C07); seven frames are collected at D:4A95–4EF4; the eighth goes with them to **D:D6DB–DBDA, 1280 words** (shared word 0x6DB, the player's buffer), then flag 6 is set (D:DE91) and P:6C4A raises INT_TOMCU3 (0x0008 to D:DE10). So the ARM has one frame, 20 ms at 8 kHz and 10 ms at 16 kHz, to copy the block and clear the flag. The mode sets no rate and has no filter of its own: the samples are the uplink graph's at the converter's rate. Mode 0x0004 (P:6BEB) copies each frame to D:D700 without a flag. | el71, e71, s75, s68 | mask ROM 0801 disassembly (addresses in the row) | from mask ROM code; blocks, flag and interrupt: fact 63 |
| 59 | **The stock's PCM recorder** starts with VM_CMD 25 `0010 7FFF …` (`SndRec_Pcm_Start` A06E5028; the task's descriptor A06E52B8), copies 0xA00 bytes on COM flag 6 and then clears it (frame handler A06E5250, copy A06E51A4, buffer address A0578CA4). `SndRec_Pcm_SetInfo` A06E513C accepts 8, 11.025, 12, 16, 22.05, 24, 32, 44.1 and 48 kHz and one or two channels; nothing in it resamples or sets the converter's rate, so the accepted numbers don't show what the hardware gives. | el71 | Ghidra /es89/EL71, addresses in the row | from stock code |
| 60 | **No stock application was found that records PCM.** The recording service `SAE_RP_StartSoundRecording` A059F878 takes AMR for descriptors 0, 1 and 4 (4: voice recognition) and PCM for 2 and 3, with a rate from `SAE_RP_GetSampleRateHz` A059DE38. The voice recorder and voice memo always pass 0: AMR, mono, at the modes of the table A08B9390 (4.75, 7.4, 12.2 kbit/s; the settings' default is the middle one). Video and Java record AMR. The EL71 script's own routes for PCM recording lead to the PMIC's converter, whose microphone inputs the EL71 doesn't connect. | el71 | Ghidra, addresses in the row; `tools/audio_scripts.py sim` | from stock code |
| 61 | **The voice converter gives 8 or 16 kHz, nothing else.** Bit 6 of BCON (D:DE72) selects 16 kHz for the uplink, bit 2 for the downlink. The script writes BCON as word 3 of the DCONF_2S (37) whose word 0 is 0x0060: 0x0023 (8 kHz) for the built-in microphone at every requested rate, **0x0067 (16 kHz) for the headset's recording routes at Freq16**. On the E71 those headset routes have exactly the built-in microphone's graph (`0164 0001`, `2011 0080 7F80 1000 7FFF`, `405E FFFF 0005`) and differ in BCON only, so the graph is the stock's own at 16 kHz too. | el71, e71, s68 | `tools/audio_scripts.py sim` over the users' scripts; bsp converter registers | from the stock's script |
| 62 | **Analogue gain** (VTXCTRL, word 6 of the same command): EL71 0x1C30 (24 dB, microphone supply 2.2 V), E71 0x142C (18 dB, 2.0 V), S68 0x1430 (24 dB, 2.0 V). FW89 leaves them. | el71, e71, s68 | the same `sim` runs | from the stock's script |
| 63 | **FW89 records at 16 kHz**: the sound recorder's route (audio-scripts.md fact 62) with BCON's bits 6 and 2 set as the row 61 routes have them (`platform/dsp/routing.c`), then VM_CMD 25 `0010 7FFF 0…`; the INT_TOMCU3 handler copies the block and clears the flag (`platform/dsp/mic.c`). Tones of 100, 1000, 3000, 5000 and 7000 Hz fed together all come out at −20.2 dBFS (at 8 kHz, 300, 900 and 2700 Hz at −20.0): **the band up to 8 kHz is real, not upsampled, and no band filter sits in the path.** Blocks come 79.9 to 80.1 ms apart (160 ms at 8 kHz), none late or lost; the copy takes at most 58 µs. A radio restart (layer 1's IDLE) leaves a running recording undisturbed. | el71 | `fw89 mic`, test/emu/mic_test.py | verified (emulated); the converter's real bandwidth: "To test on a phone" |
| 64 | **What the graph does to the level.** A 1 kHz input at −50, −36, −24, −12 and −3 dBFS comes out at −45.0, −31.3, −20.2, −9.2 and −3.0 dBFS. The emulated microphone and the analogue gain make −7 dB of it, so the graph adds 12 dB to quiet sound, less near full scale: a slow limiter (the stock's node 0x11), no noise gate. It has no high-pass either: the converter's offset, −600 in the emulator, passes through. audiod removes it (corner about 10 Hz). | el71 | FFT of `fw89 mic` files | verified (emulated) |
| 65 | **The recorder's memory:** D:3ACA–3B7F, 4A32, 4A95–4EF4 and 521A, and shared 0x6DB–0xBDA. A pattern over the DSP decoders' ranges (D:0A00–2A5F, 3100–3A7F, 6300–673F, 6820–737F, YRAM F580–F97F) was unchanged after a recording, so the capture doesn't claim their XRAM. | el71 | `fw89 dsp-mem fill` and `check` around `fw89 mic 5` | verified (emulated) |
| 66 | **The headset's microphone** (Format AMR, Action RecordWrd, WiredAcc HsetSt or HsetMono). The EL71's and S68's graph for it is a call's: filters (nodes 01, 02), a gate and noise reduction (20, 23, 24). Its coefficients are the same at 8 and 16 kHz, so at 16 kHz every corner lies twice as high. Eight tones of -20 dBFS each through it at 16 kHz: 150 Hz -51, 300 Hz -53, 600 Hz -26, 1200 Hz -22.5, 2400 Hz -21, 3600 Hz -19.4, 7000 Hz -18.7 dBFS, where the recorder's own graph (row 63) gives all eight the same level within 0.2 dB. The E71's script pairs the same converter and headset input with the recorder's graph (row 61), the S75's with its own recorder's graph. **FW89 does as the E71's script does on all:** the headset route's supply, input, gains and converter words with the recorder route's commands 41, 43 and 44. | el71, e71, s68, s75 | `tools/audio_scripts.py sim`; tones fed to `fw89 mic` with `headset-stereo` plugged in | verified (emulated) |

### To test on a phone

The emulator can't show the real converter's bandwidth, noise or limiter. On an image, with the
phone's microphone 20 cm from a loudspeaker in a quiet room:

1. Play a sine sweep from 100 Hz to 10 kHz over 20 s, and run `fw89 mic 22 16000 /card/wide.wav`, then
   the same sweep with `fw89 mic 22 8000 /card/narrow.wav`.
2. Look at both files' spectrograms. `wide.wav` should follow the sweep to 7 or 8 kHz; `narrow.wav`
   should stop just under 4 kHz. A `wide.wav` that also stops at 4 kHz, or mirrors the sweep above
   it, means the converter's filter stays narrow: report that, and `DSP_MIC_WIDE` gains nothing.
3. The `mic: DSP at …` line should say late 0, lost 0 and 79900 to 80100 µs.
4. Record 10 s of silence and 10 s of speech at arm's length at both rates. Speech should be clear
   and not clip; the hiss at 16 kHz may be about 3 dB stronger than at 8 kHz, not more. Tones or
   whistles above 4 kHz that aren't in the room are a fault.
5. Repeat step 1 at 16 kHz on each phone type at hand. The S75 has another converter
   ([dsp-audio-s75.md](dsp-audio-s75.md)).
6. Plug a wired headset in, record speech with its microphone, then pull it and plug it in again
   while recording: one recording, a short silence at each change, each part from its microphone, and
   the headset's as full in the low voice as the phone's own.
7. Call the phone during a recording made in Voice recorder: the call must have sound both ways, and
   the recording must be kept up to the ring.

## Sequence (FW89 PCM playback, from the stock order)

1. Boot the stream ([dsp-boot.md](dsp-boot.md)).
2. 41 `2000 2000`; 44 mono or stereo form (fact 6); 45 `0280 D6DB 0000 0400`.
3. Graph: 43 records for the output, channel count and rate (facts 40, 43–46, 34 and 48).
4. 25 `0000 ×7`; 43 `0002 4104 0003`; on the loudspeaker also 43 `0001 803F`.
5. 37 clock profile for 32/44.1/48 kHz with TXCONF 0x0710 (mono) or 0x0010 (stereo).
6. 40 `4000 0000 0010 step`; 42 `0000`.
7. PMIC: 0x5B, 0x5A, 0x59 (rate code), 0x52 (0x70 for stereo on the headset, else 0x72), then
   0x4F, 0x42, 0x50 (fact 12) for the loudspeaker or 0x55, 0x43 (0x01 stereo, 0x22 mono), 0x53
   for the headset (facts 35, 49).
8. Fill D:D6DB with the first block, 45 `len D6DB len 0400`.
9. On each VIC 0x3A request: if COM_STATUS bit 8 is still set, nothing (fact 55); else write `len`
   words at D:D6DB and set flag 8.
10. Stop: answer a few more requests with silence (fact 41), then the fact 11 sequence and the
    fact 13 PMIC writes.

The graphs and PMIC writes come from the stock's audio script (`platform/dsp/routing.c`,
[audio-scripts.md](audio-scripts.md)); `platform/dsp/pcm.c` adds only the buffer commands. The
headset variant is facts 34–35, 39 and 48–49.

## Open questions

1. **Input rates below 32 kHz.** With the same commands, the DSP consumes 8 kHz data at 160 words
   per 20 ms and 22.05 kHz data at 160 words per 7.2 ms. No rate word was found in the commands
   or in shared RAM (all ARM writes outside the buffer compared). It may be derived inside the
   DSP or set by a code path not in the trace. The script's profiles run the I2S at 32 kHz for
   every rate below it (fact 52). 16 to 24 kHz play correctly through FW89's player (fact 53);
   8 to 12 kHz don't show up whole in the emulator's capture, cause not known. FW89 resamples on
   the ARM to 32, 44.1 or 48 kHz except for direct output at 16 to 24 kHz.
3. **Volume curve** (facts 38–39): the real D1094's gain step per code is unknown, so hardware
   levels may differ.
4. **JTAB coefficient format and EQ band count:** needs the mask ROM's block handlers (dispatch
   table D:519D) read for types 0x51/0x0B/0x0C, and the player's EQ presets traced.
5. **DSP load:** needs a DSP-side idle counter or instruction count from the emulator.
6. **Headset routing** (facts 34–35, 39, 48–49): the purpose of the later 0x40
   write and the 43 `FFF7 …` updates.
8. **DC ramp after the stop** (fact 41): emulator artefact or the DAC's real behaviour; not
   decided.
