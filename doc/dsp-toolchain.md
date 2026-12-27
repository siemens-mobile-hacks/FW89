# Writing code for the TeakLite DSP

How FW89's own DSP programs are assembled, checked, loaded beside the stock code and tested, and the
traps of the TeakLite. The programs are FLAC, MP3 and AAC synthesis, FIR interpolation, SBC and the
equalizer, under `dsp/`; `dsp/hello` is the smallest example.

## Tools

| Path | What |
|---|---|
| `dsp/tools/build-teakra.sh` | Fetches the [Teakra fork](https://github.com/siemens-mobile-hacks/teakra) (MIT) at the pinned commit 48b078bf and builds `teak-assembler`, `teak-disassembler` and `pmb887x_dsp_emu` into `build/teakra/bin/`. `TEAKRA_SRC` uses an existing clone; `--offline` skips the fetch. |
| `dsp/tools/dspasm.py` | FW89's assembler front end: `.include`, `.equ`, `name:` labels, `{NAME}` / `{NAME+N}` substitution, `brr {label} cond` with computed offsets (refused beyond −64..63). Optional outputs: symbols (JSON) and a disassembler listing. |
| `dsp/tools/dspstream.py` | Boot-stream records: `info`, `check` (P-RAM bounds, free range, routes only over IDs 53–66, DLOAD not over stock data or shared RAM), `append` (records before the BRANCH) and `header` (the C header the ARM side loads them from). |
| `dsp/*/gen.py` | Assembles one program into its committed header `platform/dsp/dsp_*_code.h` (MP3 and AAC also write the C model's tables). `--check` compares the committed file, exit 77 without the Teakra tools; ctest `dsp.flac_code_check`, `dsp.mp3_code_check`, `dsp.aac_code_check`, `dsp.fir_code_check` and `dsp.recorder_code_check` run it, and `dsp.sbc_teakra` for SBC. `dsp/bluetooth/gen.py` is another kind: it assembles FW89's wireless gain script (`gain.asm`, for the routing interpreter, not DSP code) into `platform/audio/bluetooth_gain.h`. |

Teakra's assembler is the right one for this chip: it rebuilds all 104 of the bsp's DSP test images,
which the bsp validated on PMB8876 hardware, byte for byte. To change a program, edit its `.asm`,
run its `gen.py` and commit the header with it. Firmware builds don't need the Teakra tools.

## Assembler syntax

`teak-assembler` takes one instruction per line, in the syntax of `teak-disassembler`'s output:
- plain immediates must be lowercase hex; `dspasm.py` constants are hex without a prefix, `0x..`, or
  decimal with a trailing `d` (so a hex value ending in D needs `0x`);
- two-word immediates are written `0x0000$XXXX`;
- `brr` takes a raw 16-bit offset (target = address + 1 + offset), which `dspasm.py` computes;
- `rep n` runs n + 1 times.

## TeakLite traps

Teakra models the 3DS's Teak core, the emulator models the TeakLite. They differ where it hurts:

| Trap | Handling |
|---|---|
| Only r0–r5 address memory ([hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 23) | `dspasm.py` refuses `[r6]` and `[r7]` |
| A `bkrep` block of one word runs lc times, not lc + 1 ([hw/dsp-boot.md](hw/dsp-boot.md) fact 28) | `dspasm.py` refuses it; use `rep` |
| Dual-operand multiplies read the r4/r5 operand from YRAM only (memory map fact 22) | tables for them go to D:EC00–FFFF |
| Accumulators have 36 bits, Teak's 40 (memory map fact 21) | keep sums below 2^35, so that both agree |
| The command interrupt reloads sp through st1's data page (boot fact 24) | a handler restores st1 before it returns |
| A handler runs with interrupts disabled and delays the stock's PCM and modem interrupts (boot fact 16) | commands of tens of microseconds, or a job from the idle loop (boot fact 26) |

The handler contract (registers, reply, rejection) is boot fact 15.

## Loading

The stock stream's start code zeroes the free P-RAM after the BRANCH (memory map fact 18), so code
sent as extra boot records is lost. Routes in P:1FC0–1FFF and DLOAD data outside the stock's XRAM
survive. The order is:

1. the stock stream's records;
2. FW89's DLOAD records, if any;
3. the BRANCH;
4. WRITE_PROG (34: shared source, P destination, length) of FW89's code, at P:1A5E or higher;
5. WRITE_PROG of its routes, last. A route to missing code would run through zeroed words (`nop`)
   into the trampoline table.

P-RAM is free from P:1A59 on the EL71 and P:1A5E on the S75, to P:1FBF. FW89 uses one layout for
both:

| P-RAM | Program |
|---|---|
| P:1A5E–1E63 | the codec overlay: FLAC, MP3's or AAC's job program, loaded on demand |
| P:1E64–1EB0 | one of the EQ, SBC, FIR and AMR pitch/AAC correlation programs, loaded on demand |
| P:1EB1–1FBF | the job worker and direct output |
| P:1FE4–1FE7, 1FEC–1FED | routes of FLAC's commands 53 and 54, and of 57 (FIR, SBC or AMR pitch/AAC correlation) |

Command IDs 53–66 are free on both phones: the stock streams route them to the mask ROM's reject
handler. Commands take microseconds and are routed; long work is a job without a command
([mp3-dsp.md](mp3-dsp.md#why-jobs-and-not-commands)). Data memory is in
[hw/dsp-memory-map.md](hw/dsp-memory-map.md) facts 24–39, with what the GSM layer 1, a call and the
packet channel write; the claims that keep FW89's code away from it are in
[dsp-manager.md](dsp-manager.md#claims).

## Host testing

Each job program has a C model that computes the same operations in the same order. Three levels
compare them:

- **Teakra on the host** (ctest `dsp.mp3_teakra`, `dsp.aac_teakra`, `dsp.sbc_teakra`; built when
  `build-teakra.sh` has run): random and real jobs, word for word against the model.
- **The emulator** is the authority. It passes the bsp's 13,426 hardware-golden instruction cases;
  Teakra matches 92.8 % of them (12,465, with the reserved status bits masked). The rest are flags,
  36- against 40-bit overflow, saturating shifts, modulo addressing and TeakLite-only operands. So
  Teakra isn't an oracle for overflow or flag behaviour, and its counts are instructions, not
  cycles.
- **The emulator tests** of each codec ([mp3-dsp.md](mp3-dsp.md#tests),
  [aac-dsp.md](aac-dsp.md#tests), [audiod-decoders.md](audiod-decoders.md#flac-on-the-dsp)).

## The hello harness

`test/emu/el71/dsp-hello/` is a bare-metal program in FW89's slot that proves the loading rules
without FW89's DSP manager: routes and data before the BRANCH survive and code doesn't, WRITE_PROG
and READ_PROG round trips, commands on pipes 0 and 2, rejection, two overlays taking turns at
P:1B00, and commands during stock PCM playback.

```sh
FW89_FULLFLASH_EL71=.../EL71v45.bin \
	python3 test/emu/el71/dsp-hello/run.py --name dsp-hello   # exit 0 PASS, 1 FAIL, 77 skip
```

`run.py` builds the Teakra tools if they are missing, assembles `dsp/hello`, builds the harness on
the bsp's test support, puts the fullflash's stock stream behind an index in the erased apps area at
A0F80000, runs the emulator and checks the TAP result and a 440 Hz tone in the capture. Everything
is built in `build/emu/el71/dsp-hello/`.

Its commands (not in the firmware, where 53 and 54 are FLAC's):

| ID | Name | Parameters (pipe words 1…) | Reply | Code |
|---|---|---|---|---|
| 53 | HELLO_SUM | n (0–26), then n unsigned 16-bit values | ack 0xFFCB; word 1 = low half and word 2 = high half of the 32-bit sum. n > 26 is rejected (ack 0). | `dsp/hello/hello.asm`, P:1A5E, 15 words; route P:1FE4 |
| 54 | HELLO_OVERLAY | n (0–26), then n values | ack 0xFFCA. Overlay A: word 1 = XOR of the values, word 2 = 0x00A1. Overlay B: word 1 = low word of −sum, word 2 = 0x00B2. | `dsp/hello/overlay-*.asm`, P:1B00, 17 words each; route P:1FE6 |
