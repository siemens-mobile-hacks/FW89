# DSP memory map with the stock stream loaded

## Summary

The DSP has 8k words of program RAM (P:0000–1FFF). Above it are the mask ROM (P:2000–9FFF plus
paged banks) and 32k words of data RAM (XRAM, D:0000–7FFF). The ARM shares D:D000–DBFF with it.
The 0801 stream loads P:0000 up to P:1A58 (EL71) or P:1A5D (S75), plus the trampoline table
P:1FC0–1FFF. That leaves **P:1A59–1FBF (1383 words) on the EL71 and P:1A5E–1FBF (1378 words) on
the S75** for FW89's code. **The stream's start code zeroes that whole range after the BRANCH**
(fact 18), so FW89 code must be loaded with WRITE_PROG (ID 34) after the BRANCH; PLOAD records
before the BRANCH survive only in the trampoline table P:1FC0–1FFF. After that, the range kept
FW89's words through boot commands, DSET_VOL and 3 s of PCM playback (fact 19).

Command IDs 35–66 run through two-word branches at P:1FC0 + 2·(ID − 35). The 0801 stream routes
35–52 and points **53–66 at the mask ROM's reject handler on both phones**, so the "53–66 free"
claim holds. FW89 routes its own IDs there by loading new branches over those entries.

Free XRAM was first mapped coarsely with audio only (fact 20), then word by word with the GSM
layer 1 running (facts 24–26): layer 1 uses D:0001–099A, 2A6B–2B5C and 2FFB–30E2, so fact 20's
D:0080–3A83 is not free. D:09A0–2A5F, 30E3–3AC9, 62ED–6787 and 681F–738B are left alone by
camping, GPRS, a signalling channel and PCM playback; a traffic channel writes parts of the first
two. AMR is not mapped.

## Facts

Trace names: see [dsp-boot.md](dsp-boot.md#how-the-traces-were-made).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Layout: PRAM P:0000–1FFF; mask PROM P:2000–9FFF and paged P:A000–FFFF; XRAM D:0000–7FFF; DROM D:8000–CFFF (paged); shared RAM D:D000–DBFF; peripherals from D:DC00 (MOD DC00, INT regs DE00, AFE regs DE70, MCS DE90, DSP regs DEA0, I2S2 regs DEE0, I2S1 DF00, I2S2 E000, CIPH E100, DEMOD E200, I2S3 E600, AFE E700, OCEM E800); YRAM D:EC00–FFFF. | el71, s75 | bsp `lib/data/pmb8876.cfg` | from stock code (bsp) |
| 2 | **0801 stream, program RAM loaded:** P:0000–1A58 and P:1FC0–1FFF (EL71); P:0000–1A5D and P:1FC0–1FFF (S75). | el71, s75 | extractor `map.tsv` of both streams ([dsp-boot.md](dsp-boot.md) commands) | verified |
| 3 | **0801 stream, data RAM loaded:** D:61E6–6293, D:6787–681E, D:7DE8–7DEF, D:7EDE–7EF0, D:7F46–7F5C, D:7F5E–7F9D, D:FA43–FA46, D:FFE2–FFE9 (same on both phones). | el71, s75 | extractor `map.tsv` | verified |
| 4 | **0800 stream, loaded:** P:0006–0007, P:000E–000F, P:0016–0017, P:0020–0647, P:1FC0–1FFF; D:6E68–6EC4. | el71, s75 | extractor `map.tsv` | verified |
| 5 | **Not loaded by the 0801 stream:** P:1A59–1FBF on the EL71 (1383 words), P:1A5E–1FBF on the S75 (1378 words). | el71, s75 | facts 2 | verified (load map) |
| 6 | In all traced audio, AMR, boot and idle activity, the stock ARM never sent WRITE_PROG (ID 34) or any PLOAD after the BRANCH. So the stock firmware loads no program overlays into P-RAM. | el71, s75 | traces T-EL71, T-S75-MP3, T-S75-AMR, T-S75-WAV (no pipe command 34) | verified (emulated, for the activities traced) |
| 7 | Trampoline entry for command ID *n* (35–66) is the two words at P:1FC0 + 2·(*n* − 35): an unconditional branch and its target. | el71, s75 | pram.bin words P:1FC0–1FFF of both streams | verified |
| 8 | **0801 trampoline targets** (both phones unless noted): 35→2BD9, 36→44FC, 37→4525, 38→460C, 39→46E6, 40→46F5, 41→471C, 42→4728, 43→4738, 44→4789, 45→4813, 46→00DD, 47→00E9, 48→46A6, 49→4829, 50→4845, 51→13AE (el71) / 13B3 (s75), 52→13C0 (el71) / 13C5 (s75), **53–66→28D7**. Targets ≥ P:2000 are mask ROM; 46, 47, 51 and 52 run stream code in P-RAM. | el71, s75 | pram.bin P:1FC0–1FFF | verified (table) |
| 9 | **0800 trampoline targets:** 35→2B6A, 36→4176, 37→419F, 38→4280, 39→435A, 40→4369, 41→4382, 42→438E, 43→43A4, 44→43E7, 45→4467, 46→008B, 47→0097, 48→431A, 49→44CF, **50–66→2894**. | el71, s75 | pram.bin of the 0800 streams | verified (table) |
| 10 | P:28D7 is mask ROM 0801's handler for unrouted user commands: it rejects the command, so IDs 53–66 are free for FW89. For the 0800 stream, P:2894 is the shared target of every unrouted ID (50–66) and is assumed to be the same kind of handler (the bsp has no 0800 mask ROM listing). | el71, s75 | mask ROM listing `third_party/bsp/rom/dsp/0801.txt` P:28D7; community doc `pmb887x-dev_rom_dsp_0801.md` (user-extension trampolines) | from stock code (0801, not sent in a test); inference (0800) |
| 11 | The mask ROM's reset code sets the stack pointer to D:7C14, zeroes D:776F–7836 and fills D:7CA6–7CFF with 0xFFFF before the boot loop. These XRAM ranges belong to the mask ROM. | el71, s75 | mask ROM listing `0801.txt` P:2010–2031 | from stock code |
| 12 | The JTAB command (43) keeps its graph state through a hook pointer at D:77F7 and dispatches block types through a table at D:519D. | el71, s75 | mask ROM listing `0801.txt`, handler P:4738 | from stock code |
| 13 | **Shared RAM at run time:** word 0 = mask ID after reset; words 2–0x1FF = boot records; pipe 0 = words 0x005–0x020, pipe 1 = 0x021–0x03C, pipe 2 = 0x03D–0x058 (command + up to 27 parameters each). | el71, s75 | traces; bsp `unit/dsp/runtime.c` | verified |
| 14 | **PCM buffer:** shared D:D6DB, one buffer of 160 or 640 words (D:D6DB–D77A or D:D6DB–D95A), refilled whole after each request. Details in [dsp-audio-el71.md](dsp-audio-el71.md). | el71, s75 | traces T-EL71, T-S75-WAV (ARM writes 0x6DB–0x77A or 0x6DB–0x95A per block) | verified |
| 15 | **AMR frame area:** the ARM writes each AMR frame from shared byte offset 0x202 (word 0x101, D:D101 on). | el71 | trace T-EL71 (AMR playback) | verified |
| 16 | **XRAM buffer at D:4CAD:** DCONF_PCMA (45) and ID 49 are sent with `0140 4CAD …` for the switch-on melody and as the idle setting after each stop. So the stream uses D:4CAD–4DEC (0x140 words) as an internal PCM buffer. | el71, s75 | traces T-EL71, T-S75-MP3 (boot at 4.74 s, every stop) | from stock code (inference from the parameters) |
| 17 | Besides audio, the ARM writes shared words 0x0BF and 0x0C4–0x0C7 every 4.6 ms (one TDMA frame), even with `--gsm-off`. The S75 also writes about 9500 words in shared page 0x500 during boot. These areas aren't free for FW89 while the stock modem code runs. | el71, s75 | traces T-EL71 (183.47–183.49 s), T-S75-MP3 boot | verified (emulated) |
| 18 | **The 0801 stream's start code zeroes the free P-RAM after the BRANCH:** P:002D–0039 copy D:776F (zeroed by the mask ROM, fact 11) into P:1A59–1FBF (EL71; constant 0x0329 + 0x1730) or P:1A5E–1FBF (S75; 0x0329 + 0x1735) with `rep` + `mov d->p`. P:1FC0–1FFF is not touched. So FW89 PLOAD records into the free range before the BRANCH are lost, and routes PLOADed into P:1FC0–1FFF are kept. | el71 (verified), s75 (from stock code) | disassembly of the extracted streams (teak-disassembler 48b078b), P:002D–0039 of both; [S0.3](../spikes/S0.3-dsp-toolchain.md) harness `test/emu/el71/dsp-hello`, checks 3–4 | verified (emulated, el71) |
| 19 | After the BRANCH, WRITE_PROG (34) into P:1A5E–1FBF and over trampolines 53–66 takes effect at once and READ_PROG (35) reads it back. A pattern written to P:1B40–1FBF was unchanged after DSET_VOL (40), the I2S/PCM setup commands and 3.17 s of stock PCM playback. This answers open question 1 for these activities. | el71 | S0.3 harness checks 6, 12, 16, 20, 30 | verified (emulated) |
| 20 | **XRAM written by the stock stream** (DLOAD probes of 4 words every 0x100 words from D:0080 to D:7683, before the BRANCH; read back with READ_DSP after boot and after PCM playback): after boot, D:3B80–3C83 and D:5080–5C83 were zeroed and D:5180 held 0xDAFB; after playback also D:3D80–3E83, D:4B80–4C83 and D:5D80–5E83 had changed. The other 96 probes kept their pattern. A first run with probes every 0x400 words also found D:7600–7603 changed after boot (0x004C 0x001C 0x000A 0x0000), between the D:7580 and D:7680 probes. Probes overlapping fact 3, fact 16 or D:7700 on were not sent. | el71 | S0.3 harness `test/emu/el71/dsp-hello` (serial log lines `DLOAD probe`) | verified (emulated; boot, volume and PCM only) |
| 21 | **Accumulator width:** TeakLite's accumulators a0, a1, b0, b1 are 36 bits (32 + a 4-bit extension, the A*n*E fields of st0/st1). The emulator models 36 bits; Teakra (the 3DS's Teak) has 40, so it differs on overflow, saturation and extension flags. | el71, s75 | qemu `hw/arm/pmb887x/dsp/tcg.c` `TEAK_ACCUMULATOR_BITS 36`; bsp instruction goldens (`unit/dsp/lle/instructions`, captured on PMB8876) differ from Teakra mainly in these flags ([S0.3](../spikes/S0.3-dsp-toolchain.md#host-testing)) | from stock code (emulator source), consistent with hardware goldens |
| 22 | **Dual-operand multiplies take their r4/r5 operand from YRAM.** In the forms with two memory operands (`mpy`, `mac`, … `[rX] [rY]`, rX one of r0–r3, rY r4 or r5) the rY operand is read from YRAM (D:EC00–FFFF) and the rX operand from below it; the emulator returns 0 for an rY address below D:EC00. FW89's FLAC LPC loop, `mac [r4++] [r3--] a0` with the coefficients at D:3840, gave zero products in the emulator (first prediction of flac_16_8k_mo 1173 instead of 3754) and right ones on Teakra, whose Teak has one data memory. Single-operand forms (`mov [r4++] y0`, `mac y0 [r3--] a0`) read any address. | el71, s75 (PMB8876) | qemu `hw/arm/pmb887x/dsp/tcg.c` `tcg_emit_multiply_dual_rn` (Y read through `data_read_y`, since the first DSP commit 43d084b23b), `core.c` `teak_data_map_init`; bsp `lib/gen/pmb8876_dsp.h` TEAK_YRAM_BASE 0xEC00; FW89 T5.1d | from the emulator's model; verified (emulated), not on hardware |
| 23 | **Only r0–r5 address memory.** In `[rN]` operands the codes 110 and 111 are undefined on the TeakLite (manual 4.41, 4.5.1); the emulator, after the hardware, uses r4 and r5 without post-modification. Teakra assembles `mov [r7++] a0` as 0x1F0F and runs it as r7 with ++; on the PMB8876 it reads `[r5]`. r7 as a plain register (`mov 0x0080 r7`, `push r7`) works. FW89's stereo FLAC output read channel 0 through r7 and came out wrong in the emulator until the pointer moved to r3; `dsp/tools/dspasm.py` now refuses `[r6…]` and `[r7…]`. | el71, s75 (PMB8876) | qemu `hw/arm/pmb887x/dsp/core.c` `teak_decode_with_expansion_address` (comment citing TeakLite 4.41, 4.5.1; commit a53c581895 "model block repeat, delay slot and decode on hardware"); FW89 T5.1d | from the emulator's model; verified (emulated), not on hardware |
| 24 | **XRAM with the GSM layer 1 running** (FW89's layer 1 on the stream's modem code: power scans, FCCH/SCH search, camping, BCCH/CCCH reads, GPRS attach and PDP context on the emulator's built-in cell). Words read non-zero by READ_DSP (the emulator's XRAM starts zeroed, so these were written since power-on; FW89's FLAC decoder had not run): D:0001–0117, 0130–01A9, 01C2–0395, 03A6–04B9, 052B–06F2, 07D3–099A, 2A6B–2B5C, 2FFB–30E2, 50D5–5218, 5BC4, 5D66–5D79, 61E6–6292 (fact 3), 62EC, 6788–681E (fact 3), 738C–74E9, 7508–7529, 758C–76A2, and from D:7718 up the mask ROM's and the stream's areas (facts 3, 11); YRAM D:EC00–ECFB, EDAC–EDAE, FA90–FA92, FFDD–FFE9. A pattern written over FW89's FLAC data (then D:0080–3A7F) on a phone that was scanning was overwritten within seconds in D:0080–01F7, 030C–031A, 04B2–04B9, 052B–06F2, 07CF–099E, 2A6B–2B5C and 2FFB–30E2. So **fact 20's free range D:0080–3A83 does not hold with the modem code running**: its grid (4 words every 0x100) missed these, and its runs had no layer 1. | el71 | `fw89 dsp-mem nonzero 0000 8000`, `fw89 dsp-mem fill/check 0080 3A00` (FW89 debug command, READ_DSP/WRITE_DSP on pipe 1), emulator instance with `--gsm cell` (default), 2026-12-11 | verified (emulated) |
| 25 | **XRAM left alone by layer 1 and PCM playback.** With the pattern over every range found zero in fact 24 (D:09A0–2A5F, 3070–3B7F, 3E84–4B7F, 4DED–50D4, 5219–5BC3, 5BC5–5D65, 5D7A–61E5, 62ED–6787, 681F–73A9, YRAM ED00–FA42), then the start of a 44.1 kHz stereo PCM playback, a call attempt (SDCCH, CM SERVICE REQUEST, release) and GPRS idle, the words changed were D:3070–30E2, 3ACA–3B69, 3E84–3F41, 412C–413F, 4A32, 4A84, 4F95–50D4, 521F–5222, 525F–5BC0, 5BCC–5BF3, 5C04–5C1B, 5C30–5C3B, 5D7F–5ED0, 61E3, 738C–73A9 and YRAM ED0C–ED3D, ED52–ED65, EDAA–EDAF, EDD2–EDE0. **Unchanged: D:09A0–2A5F, 30E3–3AC9, 62ED–6787, 681F–738B** (and smaller gaps). Writing the pattern again over D:5219–5BC3 after that playback stopped the DSP answering (-ETIMEDOUT on every pipe): that range holds live stock data once audio has run, so these probes are destructive outside the free ranges. A traffic channel is fact 26. | el71 | `fw89 dsp-mem fill/check` over those ranges, `fw89 play … --backend dr_flac`, `fw89 call dial 1000`, 2026-12-11 | verified (emulated; no TCH) |
| 26 | **A traffic channel writes into fact 25's free XRAM.** With the pattern over D:09A0–2A5F, 30E3–3AC9, 62ED–6787, 681F–738B and YRAM EDE1–FA42, a full-rate call on the Osmocom network (TCH/F on timeslot 2, about a second, FACCH both ways, `tch end … bad=0`) changed D:12F4–1313, 1398–14D3, 18C4–1963, 29AB–2A5F, 3A6B–3AC8 and YRAM EDE6–EE9C, F0C4–F151; D:62ED–6787 and 681F–738B kept the pattern. So no range of 4608 words is free in every mode: FW89's DSP decoders work in D:0A00–2A5F and D:3800–3A7F between calls, and stand aside while a traffic channel runs (`dsp_xram_claim()`, doc/audiod-decoders.md). Which stock routine writes them (the speech codec, the channel decoder) is not traced. | el71 | `fw89 dsp-mem fill/check` around `fw89 call dial 1001` with `--gsm trxmux` on `tools/gsmnet/gsmnet.py start --cells 1 --codecs fr`, 2026-12-11 | verified (emulated; one short call) |

## Free ranges for FW89 (with the 0801 stream)

| Memory | Range | Words | Status |
|---|---|---|---|
| P-RAM (EL71) | P:1A59–1FBF | 1383 | zeroed at start-up (fact 18); load with WRITE_PROG after the BRANCH; untouched afterwards (fact 19) |
| P-RAM (S75) | P:1A5E–1FBF | 1378 | same (fact 18; fact 19 not run on the S75) |
| Command IDs | 53–66 | 14 IDs | reject handler in the stream (fact 10); routed by FW89 with WRITE_PROG (fact 19) |
| XRAM | D:09A0–2A5F, D:30E3–3AC9, D:62ED–6787, D:681F–738B | 8384, 2535, 1179, 2925 | word-exact, with layer 1 (camped, GPRS, SDCCH) and PCM playback (facts 24, 25); a traffic channel writes parts of the first two (fact 26); fact 20's D:0080–3A83 is not free with layer 1; AMR and GPRS data transfer not probed (open question 2) |
| Shared RAM | areas outside facts 13–17 | – | inference only |

FW89 code that must fit both phones' stream layouts should start at P:1A5E or above, the S75's
first free word (inference: one layout for both phones).

## Open questions

1. **Runtime use of P:1A59–1FBF.** Answered by facts 18 and 19 for boot, volume and PCM
   playback: the start code zeroes the range once, then leaves it alone. Not checked during AMR,
   calls or the stock modem code, which the S0.3 harness doesn't run.
2. **Free XRAM.** Answered word by word for boot, PCM, camping, GPRS signalling, an SDCCH and a
   short TCH call (facts 24–26). Still open: AMR, GPRS data transfer, long calls. `fw89 dsp-mem`
   is the method.
3. Whether unused trampolines in the 0800 stream matter: FW89 v1 targets 0801 only.
