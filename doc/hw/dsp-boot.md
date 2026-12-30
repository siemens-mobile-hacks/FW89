# DSP boot with the stock startup stream

How the DSP of the SGOLD2 phones is booted: the stock streams in flash, the boot records, the
command pipes, the interrupts and the power states. FW89's implementation is described in
[../dsp-manager.md](../dsp-manager.md).

## Summary

The phones have DSP mask ROM 0801 and carry two startup streams in flash, one for mask 0800 and
one for mask 0801. FW89 builds the verified 0801 stream into its image and boots the
DSP from that copy:
1. Clock the DSP from PHASE1.
2. Release the DSP module.
3. Read the mask ID from shared RAM word 0.
4. Send the stream's PLOAD and DLOAD records through the boot pipe, then BRANCH to P:0020.

After that the runtime command pipes accept the audio commands described in
[dsp-audio-el71.md](dsp-audio-el71.md) and [dsp-audio-s75.md](dsp-audio-s75.md). The 0800
streams are byte-identical on both phones. The S75's 0801 stream is the EL71's with 5 extra
program words. The stream's start code zeroes the free P-RAM after the BRANCH
([dsp-memory-map.md](dsp-memory-map.md) fact 18), so FW89's code goes in with WRITE_PROG after the
BRANCH; only routes and data may go in as extra records before it (facts 15–17 below).

## Streams per phone and mask

Extracted with `third_party/bsp/tools/dsp/extract_dsp_firmware.pl` (bsp e0a5937). Word counts
are the stream's own record payloads. The SHA-256 values are of the extractor's `container.bin`
(the records as stored in flash), `pram.bin` and `dram.bin`; all six are listed in
`scripts/blob-hashes.txt`.

| Phone | Mask | Flash address | Container bytes | PLOAD words | DLOAD words | Entry | SHA-256 container.bin | SHA-256 pram.bin | SHA-256 dram.bin |
|---|---|---|---|---|---|---|---|---|---|
| el71 | 0800 | 0xA0C82E44 | 3536 | 1646 | 93 | P:0020 | 9008ecfbb0339b28c35fecdbccb9f78100a22710c5de4d7b00eb12ea337a80e7 | 243e9295effd9c466fb41ce0b55ae0f534449ebcf2cc1b138280c4858b5a56c9 | 4820ab2113f32e94d0828aa20cb4b643e47a936d0336ca137cefe68cc36ffd9d |
| el71 | 0801 | 0xA0C83C18 | 14742 | 6809 | 452 | P:0020 | e8c1e3dd24bc5814349e15d35405751c5e9f6bfe6b5ae7b935859e7fcb50dc7b | 2fe0576add776a29994cbe1f5fd14b63139fcad5c88f05049bd70b63839674b2 | 800f0be08c69b165d33b8a3b8a8bcb5526dab1b833139c83c40f9f2ca274b125 |
| s75 | 0800 | 0xA0CBE7B0 | 3536 | 1646 | 93 | P:0020 | identical to el71 0800 | identical | identical |
| s75 | 0801 | 0xA0CBF584 | 14752 | 6814 | 452 | P:0020 | c7e5cd6a4ca0e5fb52810a3c783b8c28d1898150ee5a866522dfe5ac3a49977b | ce623da5cdda96764c4c69ef924e873d61f4c75cad40ef67c83b5828c26d4811 | 800f0be08c69b165d33b8a3b8a8bcb5526dab1b833139c83c40f9f2ca274b125 (= el71) |
| s75 (v47, owner's phone) | 0801 | 0xA0CBE718 | 14752 | 6814 | 452 | P:0020 | identical to s75 v40 0801 | — | — |
| s68 (v52) | 0801 | 0xA0DBD9C4 | 14752 | 6814 | 452 | P:0020 | identical to s75 v40 0801 | identical | identical |
| s68 (v31, owner's phone) | 0801 | 0xA0DB92FC | 14066 | 6479 | 447 | P:0020 | bd3e715df4b83be1cfec81770f37e098080169ded1af725e809c86c279ce7ef4 | 517cae1d4c3fef2543fd79bb458d1dcdcd3d87decaac662c4c19cc130d9c874b | d9623d2e560da68d123bc9e7ea4d35a1fde05d1100b7ceec9d630d1202f80c42 |

The other firmware versions FW89 accepts carry one of these 0801 streams, except S75v35: E71v45 (at
0xA0C77414) has the EL71's, S75v42/v52 and S68v38/v47 the S75v40's, and S75v31/v32 the S68v31's.
S75v35 has its own at 0xA0CBCB30 (SHA-256 0b460f72…27d37f9). The accepted hashes are in the boards'
`[dsp] stream_sha256`.

Fullflashes used: EL71v45 (`FW89_FULLFLASH_EL71`, SHA-256 467c166b…8e2c27), S75v40
(`FW89_FULLFLASH_S75`, SHA-256 ac28e7b1…cd177d9).

### Extraction commands

Run from the repository root, on copies (the originals are never written):

```sh
mkdir -p tmp/x && cp "$FW89_FULLFLASH_EL71" tmp/x/el71.bin && cp "$FW89_FULLFLASH_S75" tmp/x/s75.bin
perl third_party/bsp/tools/dsp/extract_dsp_firmware.pl --address 0xA0C82E44 --out tmp/x/el71-0800 tmp/x/el71.bin
perl third_party/bsp/tools/dsp/extract_dsp_firmware.pl --address 0xA0C83C18 --out tmp/x/el71-0801 tmp/x/el71.bin
perl third_party/bsp/tools/dsp/extract_dsp_firmware.pl --address 0xA0CBE7B0 --out tmp/x/s75-0800 tmp/x/s75.bin
perl third_party/bsp/tools/dsp/extract_dsp_firmware.pl --address 0xA0CBF584 --out tmp/x/s75-0801 tmp/x/s75.bin
(cd tmp/x && sha256sum */container.bin */pram.bin */dram.bin)
```

The v47 row comes from FW89's own parser over a phone's backup (36 records, the same SHA-256 as
v40's), not from the extractor. The S68 rows are from the extractor (`--address 0xA0DBD9C4` on
S68v52, `--address 0xA0DB92FC` on a copy of the owner's S68 fullflash). The backups aren't
committed.

## Boot records and commands

After reset the DSP waits in a boot loop (fact 7). The mask ROM knows six record types, at shared
word 2:

| Type | Record | Effect |
|---|---|---|
| 0 PLOAD | `0, P-addr, len, words…` | copy up to 507 words into program space |
| 1 DLOAD | `1, D-addr, len, words…` | copy up to 507 words into data space |
| 2 BRANCH | `2, P-addr` | start the startup firmware |
| 3 PREAD, 4 DREAD | `n, addr, len` | read back |
| 5 FAST | `5` | resume after PW_DOWN |

After the BRANCH, command IDs 1–34 and 67 go to fixed mask ROM handlers (modem, voiceband, tones,
gains, hands-free, PW_DOWN, memory copies), and IDs 35–66 go through program RAM trampolines at
P:1FC0–1FFE, so the stream decides what they do. The commands audio uses:

| ID | Name | Used for |
|---|---|---|
| 25 | DCONF_AUX | auxiliary mixer setup |
| 28, 50 | – | the MIDI synth ([dsp-midi.md](dsp-midi.md)) |
| 31 | PW_DOWN | fact 20 |
| 32–35 | WRITE_DSP, READ_DSP, WRITE_PROG, READ_PROG | memory copies through shared RAM |
| 37 | DCONF_2S | I2S and audio path profiles |
| 40 | DSET_VOL | volume |
| 41 | DSET_SCAL | scaling |
| 42 | DSET_MIC_MODE | microphone mode |
| 43 | DCONF_JTAB | job table: a graph of processing blocks such as biquads |
| 44 | DCONF_LIB | library configuration |
| 45 | DCONF_PCMA | PCM player: block size and buffer |
| 46 | **How the stock idles the DSP** (`dsp_idle` A0A74574): command 14 (IDLE) on pipe 0, flag and interrupt; it does not wait for the command's answer but for CGU_STAT bit 9 to go off (the DSP has stopped its clock itself), at most 0x259 STM ticks (23 µs at 26 MHz), else it aborts; only then CGU_CON2 changes. FW89 does the same with a limit of 1 ms, after which it cuts the clock. | el71 | A0A74574 | from stock code |
| 47 | **The reset pulse** (`dsp_pulse_reset` A09853AA, only the service check A09853E0 uses it): SCU_RST_REQ bit 0 set, the DSP's communication flags awaited idle, the bit cleared. FW89's reset after a hang waits the same way, at most 1 ms. | el71 | A09853AA | from stock code |
| 53–66 | free | FW89's own ([../dsp-toolchain.md](../dsp-toolchain.md)) |

The PMB7870 DSP manual's names for IDs 41–45 (MP3, SYNTH, AUDIOPOSTPROC, PCMPLAY) don't describe
these phones: the names above are those of the bsp's hardware-validated EL71 driver
(`unit/dsp/audio/board/siemens/commands.h`). There is no evidence of an MP3 or AAC decoder in the
DSP; the stock decodes both on the ARM ([dsp-aac-el71.md](dsp-aac-el71.md)). AMR-NB has one in the
mask ROM.

## Facts

Trace names are defined under [How the traces were made](#how-the-traces-were-made).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The streams are at the addresses in the table above. Each flash holds exactly two stream containers, one per mask (0800, 0801). A scan for the `0000 1FC0 0040` PLOAD record of the trampoline table, walked back to the container start, finds nothing else. | el71, s75 | extraction commands above; scan of both fullflashes | verified |
| 2 | The S75 0801 stream differs from the EL71's only by 5 extra program words inserted at P:0FEB. All loaded program code above that point moves up by 5 words, and so do the two trampolines that point into it (IDs 51 and 52, see [dsp-memory-map.md](dsp-memory-map.md)). The D-RAM records are byte-identical. | el71, s75 | comparison of the extracted pram.bin/dram.bin | verified |
| 3 | Before booting, the stock firmware powers PHASE1 and selects it as the DSP clock: CGU_OSC = 0x00030303 and CGU_CON2 = 0x2000E073 (DSP_CLKSEL = 3 PHASE1, MS_CLKSEL = PLL). PHASE1 is 138.67 MHz ([clocks.md](clocks.md) fact 3). | el71, s75 | trace T-EL71, T-S75-MP3 (CGU writes before the first boot record) | verified (emulated) |
| 4 | The DSP module is released with DSP_CLC (0xF6000000) = 0x00000100 (RMC = 1). The bsp's validated tests write the same. | el71 | trace T-EL71; bsp `unit/dsp/audio/i2s-playback/test.c` (DSP_CLC = 1 << MOD_CLC_RMC_SHIFT) | verified |
| 5 | After DSP reset, shared RAM word 0 (ARM 0xF6001000) reads the mask ID, 0x0801 on both phones. The firmware sends the stream that matches it: the S75 sends the 0801 stream (its last program record ends at P:1A5D). | el71, s75 | trace T-EL71 (read of word 0 before the first record); trace T-S75-MP3 (boot records) | verified |
| 6 | Shared RAM word *n* is at ARM address 0xF6001000 + 2·*n*, 16-bit accesses. The DSP sees it at D:D000 + *n*. It is 0xC00 words (D:D000–DBFF). | el71, s75 | bsp `lib/data/pmb8876.cfg` (SHARED D000–DBFF); traces | verified |
| 7 | **Boot record:** write `type, address, length, words…` from shared word 2 (type 0 = PLOAD, 1 = DLOAD, 2 = BRANCH with only `2, address`). Then COM_SET (0xF600001C) = 0x1, SCU_DSP_INT (0xF4400030) = 1, SCU_DSP_INT = 0, and poll COM_STATUS (0xF6000024) until bit 0 clears before the next record. | el71, s75 | trace T-EL71 (boot records at PC A0985226), T-S75-MP3 (PC A09A2636); mask ROM listing `third_party/bsp/rom/dsp/0801.txt` P:2040–2086 (dispatch on word 2, types 0–5); bsp `unit/dsp/dsp-hw.c:46-48` | verified |
| 8 | The stock firmware sends the stream's PLOAD payload as records of at most 256 words from P:0000 (stored that way, fact 18) (EL71: last record P:1A00, 89 words; S75: P:1A00, 94 words), then sends P:1FC0 (64 words), then the DLOAD records D:61E6 (174), D:6787 (152), D:7DE8 (8), D:7EDE (19), D:7F46 (23), D:7F5E (64), D:FA43 (4), D:FFE2 (8), then BRANCH P:0020. The whole boot takes about 0.9 ms of emulated time. | el71, s75 | trace T-EL71 1.256185–1.257105 s; T-S75-MP3 1.0949–1.0958 s | verified |
| 9 | The mask ROM accepts records of up to 507 words (the boot area is shared words 2–0x1FF). FW89 can send records of any size up to that. 256 words is the stock firmware's choice. | el71, s75 | mask ROM listing P:2068–2085 (count taken from the record) | from stock code |
| 10 | **Runtime commands** after BRANCH: pipe *p* (0, 1, 2) starts at shared word 0x005, 0x021 or 0x03D; word 0 = command ID, parameters follow (at most 27). The ARM sets COM_SET bit *p*, pulses SCU_DSP_INT bit *p*, polls COM_STATUS bit *p* until clear, then reads pipe word 0: −ID (two's complement) = accepted, 0 = rejected. | el71, s75 | trace T-S75-MP3 73.0838 s (DCONF_2S: COM_SET 2, SCU_DSP_INT 2/0, status polled, word 0x021 reads 0xFFDB = −37); bsp `unit/dsp/runtime.c:32-74` | verified |
| 11 | Right after BRANCH the stock firmware sends, on pipe 0: 12 × ID 5, then IDs 2, 67, 14; about 4 ms later IDs 3, 4, 2, 14. Only some parameter values differ per phone (ID 2: EL71 `FFFB FFE7 …0008`, S75 `FFF1 0014 …000A`; ID 67 word 9 likewise). These are modem/voiceband setup and IDLE (names in the community doc `pmb887x-dev_rom_dsp_0801.md`). | el71, s75 | trace T-EL71 1.257253–1.262259 s; T-S75-MP3 1.095944–1.099032 s | verified |
| 12 | PCM playback doesn't need the commands of fact 11: the bsp's hardware-validated playback test boots the stream and sends only the audio commands. | el71 | bsp `unit/dsp/audio/i2s-playback/test.c`, `unit/dsp/runtime.c` | from stock code (bsp, validated on hardware by the bsp) |
| 13 | When no audio or modem job runs, the stock firmware gates the DSP clock: CGU_CON2 alternates between 0x2000E073 (DSP on PHASE1) and 0x1000E077 (DSP_CLKSEL = 7, disabled). Before sending a command it switches the clock back on. **After a sound it waits 4 s:** when the last audio route has closed, message 0x1653 starts a timer of 866 ticks, and message 0x1654 then ends the audio's hold on the DSP (A04B3A3A, A09859D6), whatever the screen shows. | el71 | trace T-EL71 (CGU_CON2 writes between commands); the timer read from the code | verified (emulated); from stock code (the 4 s) |
| 14 | The S75 also sets CGU_CON2 bit 24 (0x2000E073 → 0x2100E073) around audio start. It is CLK32K_EN, the 32 kHz clock of the W2182 chip, which the I2S passes through on this phone. | s75 | trace T-S75-MP3 73.084417 s; bit name: [w2182.md](w2182.md) fact 26 | verified (value) |
| 15 | **Command handler contract** (mask ROM 0801 pipe dispatcher): for a command 1–0x43 the handler is called with r0 pointing at pipe word 1 (the first parameter) and b1 = −ID. When it returns, the low word of b1 is written to pipe word 0 as the reply, so a handler accepts by leaving b1 alone and rejects by clearing b1 (as P:28D7 does). Handlers run inside the DSP's command interrupt with interrupts disabled, and the interrupt entry saves st0–st2, r0–r5, r7, a0, a1, b0, b1, sv, cfgi, cfgj, x0, y0 and p, so a handler may use r0–r5, r7, a0, a1 and b0 freely; it must keep r6, b1 and the stack balanced, and st1's data page (fact 24). Reply data go back in the pipe's parameter words. | el71, s75 | mask ROM listing `third_party/bsp/rom/dsp/0801.txt` P:286E–28D7 (dispatcher, reject handler) and P:24B0 (interrupt entry); `test/emu/el71/dsp-hello` (commands written to this contract) | verified (emulated, el71) |
| 16 | A command handler runs to completion before the next interrupt is taken, so its run time adds directly to the stock code's interrupt latency (PCM and modem work also run in interrupts). Long jobs need to be split into short commands or run from the stream's lower-priority task interrupt (INT2, P:23C3, which re-enables interrupts around each task). Emulated: while FW89's FLAC commands ran back to back, commands of about 0.21 ms of DSP time (29,000 instructions) left 44.1 kHz PCM playback bit-identical, and commands of about 0.6 ms made the stock player drop and repeat samples. On the EL71 headset's 32 kHz stereo graph the output ring is 1 ms (32 samples) in two halves: with 128-sample FLAC_RUNs on a stereo noise stream, a half was now and then played a second time (16 samples equal to those 1 ms earlier in the capture), only while audiod decoded ahead at a track's start, whether layer 1 ran or not, also instruction-clocked; with 64-sample FLAC_RUNs never ([../audiod-decoders.md](../audiod-decoders.md#flac-on-the-dsp)). | el71, s75 | mask ROM listing `0801.txt` P:24B0; stream disassembly P:23C3–2451 (INT2, `eint` around the task call) | from stock code |
| 17 | Commands 53–66 can be routed at run time: a WRITE_PROG of the two-word branch to P:1FC0 + 2·(ID − 35) takes effect with the next command. FW89 commands 53 and 54, and overlays swapped at P:1B00 with WRITE_PROG, answered on pipes 0–2; DSET_VOL (40) was still acknowledged afterwards, and 211 FW89 commands sent between PCM buffer refills during 3.17 s of stock playback were all answered without disturbing the tone. | el71 | `test/emu/el71/dsp-hello` ([../dsp-toolchain.md](../dsp-toolchain.md#the-hello-harness)) | verified (emulated) |
| 18 | The streams are **stored** as records of at most 256 words (EL71: 26 × 256 + 89 program words from P:0000, then P:1FC0 and the DLOAD records of fact 8; S75 the same with 94). The stock firmware sends the stored records as they are; fact 8's chunking is the stream's own. FW89 sends them unchanged too. | el71, s75 | walk of the records at 0xA0C83C18 and 0xA0CBF584 (36 records each, closing BRANCH P:0020); FW89 runs F-EL71, F-S75 (`dsp-info: records=36`) | verified |
| 19 | **FW89 boot** with the sequence below: mask ID 0x0801 read after DSP_CLC, CGU_OSC and CGU_CON2 as in facts 3–4 without any SCU reset, 36 records and BRANCH in about 1.1 ms of emulated time, and the first runtime command after the BRANCH (READ_DSP, pipe 0) is acknowledged at once. The stock firmware's start has no SCU_RST_REQ write either; a reset (SCU_RST_REQ bit 0, as the bsp's tests do) also returns the DSP to the boot loop with word 0 = 0x0801. | el71, s75 | trace T-EL71-HS 1.2561 s (CLC, OSC, CON2, SCU_DSP_INT, no RST_REQ); FW89 runs F-EL71, F-S75 (`dsp: booted … in 1110 us`); HAL suite `dsp` (start, reset, mask) | verified (emulated) |
| 20 | **PW_DOWN (31) is refused** (also seen on the owner's EL71 at `fw89 poweroff`) after a boot without the stock modem set-up of fact 11: the handler at P:2B5A rejects (clears b1) while D:7CA6 is negative, and D:7CA6 reads 0xFFFF. The stock firmware was never seen sending 31; it sends IDLE and gates the DSP clock instead (facts 13 and 46), as FW89 does. | el71 | mask ROM listing `0801.txt` P:2B5A–2B63; a FW89 image that sent it (answer -5, D:7CA6 = 0xffff); no 31 in traces T-EL71-HS, T-S75-WAV2 | verified (emulated); from stock code (condition) |
| 21 | **DSP-to-ARM interrupts:** at start-up the stock EL71 enables SCU_DSP_SRC0, SRC1 and SRC3 by setting SRE (0x1000, read-modify-write) and gives VIC lines 57, 58 and 60 priority 0x0A; the S75 enables SRC0 and SRC1 and VIC 57, 58, 60. During PCM playback only SRC1 (VIC 58) fires. | el71, s75 | trace T-EL71-HS 0.964 s (PCs A098576E, A0985788, A0985754); T-S75-WAV2 (PCs A09A2BAA, A09A2BC4) | verified (emulated) |
| 22 | The boot-pipe round trips work without the stream: DLOAD then DREAD of 8 words at D:1000 and PLOAD then PREAD of 4 words at P:1B00 return the words, before and after a reset. | el71, s75 | HAL suite `dsp` (`tools/emu/haltest.py --suite dsp`) | verified (emulated) |
| 23 | **The stream can be found in any stock version by its records.** Its flash address changes between firmware versions (S75 v40 0xA0CBF584, v47 0xA0CBE718) while its bytes don't. It is a chain of records that starts with a PLOAD to P:0000 (fact 18) and ends with a BRANCH, in the stock firmware's area (0xA0080000 + 15 MiB, 2-byte steps), and its SHA-256 tells it from other data. `tools/dsp_bundle.py` finds it in the build's fullflash that way. | s75 (el71 the same code) | a search over the S75 v40 flash and a v47 backup: 0xA0CBF584 and 0xA0CBE718, 36 records each | verified (host run on both flashes) |
| 24 | **The stream's command interrupt returns through its data page.** The 0801 stream's command interrupt pushes st0–st2, then sets st0 = 0x0001, st1 = 0x007D (data page 0x7D) and st2 = 0 (P:03D3–03DB), saves sp to `[page:0x89]` (P:0401–0402) and, once the commands are done, reloads sp from `[page:0x89]` (P:0440–0441) before it pops the saved registers and returns with `reti` (P:046B). It reads that word with whatever page the handler left in st1. So besides fact 15's rules, a handler that changes the page must restore st1 before it returns: with page 0x38 left behind, sp came from D:3889 and the DSP ran into the mask ROM's reset code (shared word 0 rewritten to 0x0801), after which the stream's start code cleared the free P-RAM again ([dsp-memory-map.md](dsp-memory-map.md) fact 18). | el71 | stream disassembly P:03D3–046B (EL71 v45, teak-disassembler); a FW89 command that left page 0x38 behind, emulator trace `--trace-log 'DSP*'` (P:2036 writes 0x0801 to D:D000 right after the ack) | from stock code; verified (emulated) |
| 25 | **S68 v31 carries an older 0801 stream** (table above; [board-s68.md](board-s68.md) fact 79), accepted on the S68 for these reasons: the same container layout (PLOAD from P:0000 in 256-word records, P:1FC0 with 64 words, the same eight DLOAD destinations, BRANCH P:0020); of the 32 trampolines at P:1FC0 the 30 that lead into the 0801 mask ROM (or to the reject handler P:28D7, IDs 53–66) are word for word v52's, and the two that differ, IDs 51 and 52 (v31 P:1275, P:1287; v52 P:13B3, P:13C5), point into the stream's own code, which is 335 words shorter (program ends at P:190E, not P:1A5D): the pattern of fact 2 between the EL71 and the S75; the D-RAM images differ in 10 bytes of 131,028. The words of its idle loop (fact 26) weren't compared with v52's; the driver refuses to write its hook if they differ, and MP3 and AAC then stay on the ARM. With this stream, FW89's RAM boot in the emulator (two-die S68 model, the owner's flash) booted the stream in 650 µs and played the 1 s 440 Hz tone at step 2: 1.001 s at −54.3 dBFS, the same as with S68v52's stream. Which command values the stock v31 player sends isn't traced; FW89 uses the S75's, as for v52. | s68 | the extractor's records and `pram.bin`/`dram.bin` of both versions; emulator run `s68hw-2die` (`tone: done blocks=69 underruns=0`) | from stock data; verified (emulated) |
| 26 | **The stream's idle loop and FW89's hook in it.** After the BRANCH the 0801 stream's start code ends with one two-word instruction at P:00C4–00C5 (`D4BC DE92`) and falls into its idle loop, P:00C6–00DC, which starts with a `nop` (P:00C6 = 0000) and runs with interrupts enabled whenever no interrupt is being served, with st0 = 0x000F, st1 = 0x007D and st2 = 0x0040 (no product shift, store saturation off). No branch or call in the stream targets P:0087–0106 except the loop's own. These words are identical in EL71 v45, E71 v45, S75 v40 and S68 v52. FW89's MP3 synthesis ([../mp3-dsp.md](../mp3-dsp.md)) therefore writes, after the BRANCH and in this order, a branch to its worker over P:00C4–00C5 (no longer reached once the start code has run) and then `callr` to P:00C4 over the `nop` at P:00C6: each pass of the loop calls the worker, which returns at once unless a job is armed, runs it with interrupts enabled, saving cfgi, cfgj and sv and leaving r6 and the mode bits alone, and raises INT_TOMCU2 (D:DE10 = 4) when it is done. Interrupts (PCM, commands, the modem) preempt it as they preempt the loop. The driver writes the hook only over these exact words. | el71, e71, s75, s68 | stream disassembly P:0020–0106 of the four versions (teak-disassembler 48b078b); `test/emu/mp3_dsp_test.py` on EL71 (PCM equal to the model, a clean tone during playback) | from stock code; verified (emulated) |
| 27 | **A DSP with interrupts off answers nothing; a reset and the whole stream bring it back.** `dint` (`43C0`) and `brr` back to it (`57E0`) written with WRITE_PROG (34) over P:00C6–00C7, the idle loop's first words (fact 26), stop every interrupt-driven service of the 0801 stream once the loop comes round: the command pipes' flags stay set (no command, also layer 1's from the frame interrupt, is answered) and no PCM block request comes. SCU_RST_REQ (`hal_dsp_reset()`), the stream's records and BRANCH P:0020 make it answer READ_DSP again, with the stock idle words back (the records cover P:0000). FAST (boot record 5) is not used for this: it restores only what PW_DOWN saved (bsp `rom/dsp/0801.md`), and nothing was. | el71, s75, s68 | encodings: `dsp/tools/dspasm.py` (teak-assembler 48b078b); `fw89 dsp-hang` and `test/emu/dsp_hang_test.py` | verified (emulated) |
| 28 | **A `bkrep` block of one word runs lc times, not lc + 1.** The TeakLite's minimum block is two words (TeakLite manual 4.41, `bkrep` note 6); the emulator models the hardware's behaviour, Teakra (the 3DS's Teak) runs such a block lc + 1 times. FW89's programs use `rep` instead, and `dsp/tools/dspasm.py` refuses a one-word `bkrep` block. | el71 | pmb887x-emu `hw/arm/pmb887x/dsp/tcg.c` `tcg_complete_block_repeat()` ("hardware runs a one-word block lc times", commit a53c581895); the AAC job program run on the emulator's DSP core and in Teakra on the same jobs | emulated (hardware behaviour as the emulator models it) |
| 31 | **IDLE (14) wakes the DSP and isn't part of any mode change.** The stock has one sender of it. The common entry of all command wrappers (A0A763D0) calls it only while nothing holds the DSP awake; it then waits for the CGU to report the DSP's clock. With a player on, no IDLE goes out. The channel decoder's profiles, MODU_INIT and RF_ADAPT are sent once per DSP start (A0985184), not when the radio is switched on, and switching it off ends with BB_OFF (13) alone. On a DSP that is awake, IDLE stops the audio graph's PCM requests, now and then for good. So `dsp_l1_command()` leaves out layer 1's IDLE while a player has a route or synthesizes for a headset. | el71 | Ghidra A0A763D0, A0A74574, A0985184, A0A6F874, A0B199EA; `test/emu/playback_test.py --loads radio --gsm on`: capture without a break, the phone registers again | from stock code; verified in the emulator |

## Sequence

FW89's implementation is `hal/src/dsp/dsp.c` and `platform/dsp/manager.c`.

1. CGU: PHASE1 powered and selected for the DSP (fact 3).
2. DSP_CLC = 0x100 (fact 4).
3. Read shared word 0, pick the stream for that mask (fact 5). FW89 only carries 0801.
4. Check the stream: FW89 takes the copy built into its image (`tools/dsp_bundle.py` took it
   from the vendor resources or a supplied backup and checked its hash at build time), walks the records and
   compares its SHA-256 with the board overlay's `[dsp] stream_sha256` list again. A stream
   that doesn't match, or an image built without one, is refused with one log line
   (`dsp: refused: …`) and the DSP stays off.
5. For each stream record (fact 18; FW89 adds none of its own): write it at shared word 2, set flag
   0, pulse DSP interrupt 0, wait for flag 0 to clear (fact 7).
6. BRANCH 0x0020. The stream's start code zeroes the free P-RAM
   ([dsp-memory-map.md](dsp-memory-map.md) fact 18). Ready when READ_DSP on pipe 0 is
   acknowledged (fact 19).
7. FW89's code with WRITE_PROG (34) into the free P-RAM, then its routes over trampolines 53–66
   (fact 17), so no route points at missing code.
8. Runtime commands through pipes 0–2 (fact 10). Audio sequences are in the audio files.
9. A DSP that stops answering is booted again from step 5 after a reset (fact 27).

## How the traces were made

All runs used pmb887x-emu ef7555cf19 (`/workspace/pmb887x-emu/build-fresh/pmb887x-emu`) on
copies of the fullflashes in `tmp/`, with `--headless --sdcard <card dir> --gsm-off --trace-time`
and `-- -audio driver=wav,path=<out.wav>`. The card's `Music/` folder held 440 Hz test files
(MP3: 8, 11.025, 16, 22.05, 24, 32, 44.1, 48 kHz, mono and stereo; one 32 kHz stereo file with
440 Hz left and 880 Hz right; WAV: 8 kHz and 22.05 kHz mono, 44.1 kHz stereo) and two AMR-NB voice
memos. Each file was played from the stock Media player.

| Name | Phone | `--trace-io` | What was played |
|---|---|---|---|
| T-EL71 | el71 | `DSP,CGU,PMIC,SCU` | boot, then every card file in turn, start and stop |
| T-EL71-1 | el71 | `DSP,CGU,I2C,PMIC,SCU,VIC,KEYPAD` | 22.05 kHz MP3 with pause and resume, 32/44.1/48 kHz files, volume down/up |
| T-S75-MP3 | s75 | `DSP,CGU,SCU,PMIC,KEYPAD` | boot, then 22.05 kHz mono MP3 (halts, see [../emu-gaps/2026-12-06-s75-mp3-playback-halts.md](../emu-gaps/2026-12-06-s75-mp3-playback-halts.md)) |
| T-S75-AMR | s75 | `DSP,CGU,SCU,PMIC,I2C` | AMR voice memo, then 8 kHz MP3 (halts) |
| T-S75-WAV | s75 | `DSP,CGU,SCU,PMIC` | 22.05 kHz mono WAV, 44.1 kHz stereo WAV, stop |
| T-EL71-HS | el71 | `DSP,CGU,PMIC,SCU,VIC` | 44.1 kHz mono WAV (440 Hz, amplitude 0.5) from the Media player, volume keys, then a headset hot plug (`mon qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo`) during playback and volume keys again |
| T-EL71-GPIO, T-S75-GPIO | el71, s75 | `GPIO` | the same WAV, for the I2S pin set-up |
| T-S75-WAV2 | s75 | `DSP,CGU,PMIC,SCU` | the 44.1 kHz mono WAV, start and stop |
| F-EL71, F-S75 | el71, s75 | `PMIC` | FW89 image, `test/emu/dsp_test.py` |
| T-EL71-ST | el71 | `DSP,PMIC` | 4 s WAVs from the card in one folder, played in turn: 32, 44.1, 48 kHz stereo (440 Hz left, 880 Hz right), 32 and 48 kHz mono 440 Hz; amplitude 0.5, step 10 |
| T-EL71-ST2 | el71 | `DSP,PMIC` | 44.1 kHz mono WAV, 44.1 kHz stereo MP3, 44.1 kHz mono MP3, 32 kHz stereo MP3, 48 kHz mono WAV (1 kHz) |
| T-EL71-ST-HS | el71 | `DSP,PMIC` | the T-EL71-ST files with a `headset-stereo` hot plug 2 s into the first one |
| T-EL71-ST-HS3 | el71 | `DSP,PMIC` | 48 kHz mono, 32 kHz stereo, 44.1 kHz stereo; headset hot plug during the first file, so the second starts fresh on the headset |
| T-S75-ST | s75 | `DSP,PMIC` | the T-EL71-ST files |
| T-EL71-ACC | el71 | `GPIO` | idle, then `IO_CONNECTOR accessory` set to `headset-stereo` at about 20 s |

All runs used the stock firmware. The traces of stereo files (T-EL71-ST and later) were decoded from
the shared-RAM writes before each COM_SET bit 0–2, each start cut from DSET_SCAL to the DCONF_PCMA
that starts the player.

## Open questions

- What makes D:7CA6 non-negative, so that PW_DOWN is accepted (fact 20): presumably the stock
  modem set-up of fact 11. Neither the stock nor FW89 sends PW_DOWN.
