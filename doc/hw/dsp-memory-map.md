# DSP memory map with the stock stream loaded

## Summary

The DSP has 8k words of program RAM (P:0000–1FFF). Above it are the mask ROM (P:2000–9FFF plus
paged banks) and 32k words of data RAM (XRAM, D:0000–7FFF). The ARM shares D:D000–DBFF with it.
The 0801 stream loads P:0000 up to P:1A58 (EL71) or P:1A5D (S75), plus the trampoline table
P:1FC0–1FFF. That leaves **P:1A59–1FBF (1383 words) on the EL71 and P:1A5E–1FBF (1378 words) on
the S75** for FW89's code. Runtime use of that range by the stock code wasn't observed, but isn't
proven absent either.

Command IDs 35–66 run through two-word branches at P:1FC0 + 2·(ID − 35). The 0801 stream routes
35–52 and points **53–66 at the mask ROM's reject handler on both phones**, so the "53–66 free"
claim holds. FW89 routes its own IDs there by loading new branches over those entries.

Free D-RAM is not mapped yet (open question 2).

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

## Free ranges for FW89 (with the 0801 stream)

| Memory | Range | Words | Status |
|---|---|---|---|
| P-RAM (EL71) | P:1A59–1FBF | 1383 | not loaded, no stock overlay seen (facts 5–6) |
| P-RAM (S75) | P:1A5E–1FBF | 1378 | same |
| Command IDs | 53–66 | 14 IDs | reject handler in the stream (fact 10) |
| XRAM | not mapped | – | open question 2 |
| Shared RAM | areas outside facts 13–17 | – | inference only |

FW89 code that must fit both phones' stream layouts should start at P:1A5E or above, the S75's
first free word (inference: one layout for both phones).

## Open questions

1. **Runtime use of P:1A59–1FBF.** The load map and the absence of WRITE_PROG show no stock use.
   A self-writing stream (a `mov d->p` into that range) would not show in the ARM traces.
   Suggested check (S0.3): fill the range with a pattern through extra PLOAD records, run the
   stock audio paths, read it back with PREAD.
2. **Free XRAM.** Not mapped. Fact 11 (mask ROM), fact 3 (stream data) and fact 16 (melody
   buffer) are known uses. The mask ROM's modem and voiceband handlers use more. Suggested method:
   a bsp-style test that pre-fills XRAM with a pattern through DLOAD, boots the stream, plays PCM
   and AMR, then reads XRAM back with READ_DSP. Not run here: it needs the bsp unit-test toolchain,
   and `tools/unit.py` writes build directories into `/workspace/pmb887x-emu`, which is read-only
   for this task.
3. Whether unused trampolines in the 0800 stream matter: FW89 v1 targets 0801 only.
