# AAC on the stock EL71: where it is decoded, and the phone's own AAC files

## Summary

The stock EL71 decodes AAC **on the ARM**, with PacketVideo's AAC decoder (the same decoder
family as FW89's `pvaac`), and plays the PCM through the DSP's ordinary PCM player exactly as it
plays WAV and MP3 ([dsp-audio-el71.md](dsp-audio-el71.md) facts 1, 8, 42, 47). Neither the
0801 stream nor the stock player loads or runs any AAC code on the DSP. So there is no stock DSP
AAC code to find in the phone's flash and run, as FW89 does with the DSP startup stream
([dsp-boot.md](dsp-boot.md) fact 23): **FW89 loads nothing from the phone for AAC.** A DSP AAC
decoder would have to be FW89's own (see [../audiod-decoders.md](../audiod-decoders.md), "AAC on
the DSP").

The phone's own AAC files (the ringtones and the demo song in `FFS_0`) are **ADIF**: one
header, then raw data blocks without frame headers. That is why FW89 couldn't play them before
it read ADIF (D68's RAM boot mounts that `FFS_0` as `/data`).

## Facts

Trace names: [dsp-boot.md](dsp-boot.md#how-the-traces-were-made) and the table at the end.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The phone's AAC files are ADIF.** EL71v45's `FFS_0` holds 18 `.aac` files: 17 in `/Sounds/Ringtones`, and `/Sounds/This time.aac` (about 2 min). All 18 start with an ADIF header of 17 bytes: no copyright id, constant rate (bitstream_type 0) of 61,060–64,731 bit/s, one program config element with profile 1 (LC), sampling index 4 (44.1 kHz) and one front element, a CPE with tag 0 (17 files) or an SCE with tag 0 (1 file), no LFE, no comment. No ADTS sync word follows; the raw data blocks begin right after the header. | el71 | `sieffsimg` (built from `third_party/sieffs`) over `FFS_0` cut from the fullflash (offset 0x2840000, 71 blocks of 0x40000, `ELKA FFS_0 2048`, `SIEFFSIMG_ID_LIMIT=0xC400`): `ls /` and `get` of each file into a scratch folder, then a field-by-field parse of the headers (ISO 13818-7 `adif_header`) | verified |
| 2 | FFmpeg 8's raw-AAC demuxer misreads these files (it reports "SSR 5.0", "LTP 7.1" and fails on every packet), so FFmpeg can't serve as a reference for ADIF. Converted to ADIF from ADTS, FFmpeg's own encodes fail the same way. | – | `ffprobe`/`ffmpeg` on the extracted files and on `test/fixtures/audio/variants.py adif` output | verified |
| 3 | **The stock player plays them through the PCM path.** Playing `This time.aac` from My stuff › Sounds (2:01 shown), the ARM sends fact 42's 44.1 kHz stereo start: 41 `2000 2000`, the stereo DCONF_LIB, 45 `0280 D6DB 0000 0400`, the 44.1 kHz stereo graph, 25 `0000 ×7`, 37 with `11B9 7EF4 11B9 1FBD … 0010`, 40 `4000 0000 0010 000A`, 42 `0000`, 45 `0280 D6DB 0280 0400` (start); at stop, fact 11's sequence. In between, flag 8 every 7.27 ms (640 words at 44.1 kHz × 2), 2092 times, and nothing else but one pipe-0 command 13 (modem, 62.13 s). | el71 | trace T-EL71-AAC 54.281877–54.282845 s (start), 69.441804–69.442190 s (stop); pipe commands decoded from the shared-RAM writes before each COM_SET bit 0–2 | verified (emulated) |
| 4 | **The ARM writes the decoded PCM.** During that playback the ARM wrote 87,680–88,320 words per second into the PCM buffer D:D6DB–D95A, about 44,100 × 2. The buffer's first word (D:D6DB, ARM 0xF6001DB6) was written 2092 times, each from PC A062C6AC (LR A058C087), and each flag 8 was set from PC A0985F76. | el71 | trace T-EL71-AAC 55–68 s (writes counted per second) | verified (emulated) |
| 5 | **No DSP program is loaded for AAC.** In the whole trace (boot, idle, menus, 15 s of AAC playback, stop) there is no WRITE_PROG (34) and no PLOAD after the BRANCH. Together with [dsp-memory-map.md](dsp-memory-map.md) fact 6 (WAV, MP3, AMR, idle), no traced activity loads DSP code at run time. | el71 | trace T-EL71-AAC (pipe commands after the boot: 13, 25, 36, 37, 40–45, 49, 50) | verified (emulated) |
| 6 | **PacketVideo's AAC stack is in the ARM firmware:** the AAC file parser node (`PVMFAACFFParserNode`, strings from A1173B5C, with `X-AAC-ADIF` at A11782A0), the decoder node (`PVMFAACDecNode` A116A1FC, `src/pvmf_aacdec_node.cpp` A116DBB4), `CDecoder_AAC::NewL` (message at A12B3BF4), assertions on `iAACDecExt->inputBufferUsedLength` (A12B3144, PV's `tPVMP4AudioDecoderExternal`), and `aac_he_v1_enable`/`aac_he_v2_enable` (A12B268E). | el71 | Ghidra /es89/EL71 (EL71v45), defined strings containing "aac" | from stock code |
| 7 | **The AAC decoding runs on the ARM.** PV aacdec's inverse-quantisation table (`inverseQuantTable`, first words 0x00000000 0x08000000 0x0A14517D 0x0B89BA25 0x0CB2FF53, as in `third_party/codecs/pvaac/src/iquant_table.cpp`) is at A12BD258 in the ARM image. Only the ARM function at A12850C8 reads it (26 references); its caller chain A128A908 ← A1289108 ← A128A450 ← A12530B8 (also ← A125F790) ends in the decoder node (A11708DC, among the `PVMFAACDecNode` code at A1170xxx) and in a second AAC user at A10EBE10 that decodes 0x600-byte buffers (next to another `X-AAC-ADIF`/`X-AAC-ADTS` pair at A10EA29C). | el71 | Ghidra /es89/EL71: memory search for the table, references to it, callers | from stock code |
| 8 | **No AAC decoder on the DSP side.** The DSP command that the community doc names "MP3" (41) is the mask ROM handler P:471C, 12 words before command 42's P:4728, and the stock sends it as DSET_SCAL `2000 2000` at every PCM start, AAC included (fact 3). The 0801 stream's routes 35–52 go to mask ROM PCM, graph and modem handlers and 53–66 to the reject handler ([dsp-memory-map.md](dsp-memory-map.md) facts 8, 10). Nothing in the commands the stock sends for AAC selects a decoder. An AAC-LC decoder needs Huffman tables, inverse quantisation and a 2048-point IMDCT; whether the mask ROM holds such code unused was not searched word by word. | el71 | facts 3 and 5; [dsp-memory-map.md](dsp-memory-map.md) fact 8; bsp `rom/dsp/0801.md` (ID 41 "MP3" → P:471C) | verified (traffic); inference (ROM contents) |
| 9 | **FW89 plays the phone's own files since it reads ADIF.** On the emulated EL71 with D68's RAM boot (`/data` = the phone's `FFS_0`), `fw89 audio play /data/Sounds/Ringtones/Alarm.aac` answered `audio: play -71` (-EPROTO, the decoder registry's "format not recognised") before; after, `audio: play 0`, `state=playing … dur=15346 … rate=44100 channels=2`, no underruns, and `fw89 decode` gave 677,888 frames with the same SHA-256 as the host build's decode of the extracted file. All 18 files decode on the host. | el71 | FW89 runs F-EL71-AAC (RAM payloads of `cfce263` and with the fix, `--ram --card-write --debug`); host `pcmdec` over the 18 extracted files | verified (emulated) |

## How the trace was made

| Name | Phone | How |
|---|---|---|
| T-EL71-AAC | el71 | pmb887x-emu ef7555cf19 through `tools/emu/emu.py start --device siemens-el71 --flash $FW89_FULLFLASH_EL71 --trace-io DSP --trace-time --gsm off --wav` (a copy of EL71v45); keys: centre, down down centre (My stuff), centre (Sounds), down down centre (`This time`), about 15 s of playback, then stop |
| F-EL71-AAC | el71 | FW89 RAM payload booted with the bsp's `boot.sh` at 921600 baud on a copy of the fullflash (`emu.py start --rw --serial --wait-serial --wav`), then the console commands of fact 9 |

The extracted files stay in scratch folders: they are the phone's content and are not
committed. FW89's tests use generated ADIF files (`test/fixtures/audio/variants.py adif`).

## Open questions

1. What the second AAC user at A10EBE10 is (ringtones through the "Obs" sound engine,
   `Obs_Sound_SetAacHeaderType` at A0CD14C8, is a guess); either way it calls the same ARM
   decoder.
2. The S75's firmware was not examined: inference only that it is the same (same PacketVideo
   player, same 0801 stream).
