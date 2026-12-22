# audiod's decoders (T5.1)

`services/audiod/decoder/` is audiod's decoder registry and the ARM fallback decoders for every
v1 format (D10). It is plain C17 over POSIX, `lib/tags` and the vendored codecs in
`third_party/codecs/`, so the same code runs in the host tests, under qemu-arm and in the
firmware build. The API is `include/audiod/decoder.h`.

## The registry

- **Backends** (`struct dec_backend`): a format (`enum tags_format`), a rank, a state size and
  five calls: `open`, `info`, `decode`, `seek`, `close`. The registry allocates the state (zeroed,
  `state_size` bytes) in the same block as its own handle; backends allocate more only when the
  codec library insists (PV's decoder memory, Tremor, dr_flac).
- **Ranks:** `DEC_RANK_DSP` (200) beats `DEC_RANK_ARM` (100). `dec_open()` probes the file, then
  tries eligible backends from the highest rank down. MP3, AAC and M4A
  use ARM automatically because intermediate DSP transfers cost ARM time.
  SGOLD2 firmware registers Helix first at ARM rank (`helix-mp3`,
  `helix-aac` and `helix-m4a`). PacketVideo remains available for
  MPEG-2.5 MP3, unsupported AAC variants and named comparisons. The SGOLD and host builds
  continue to use PacketVideo. Named DSP decoders remain available for comparisons.
  A backend that returns
  `DEC_ERR_FORMAT`, `DEC_ERR_UNSUPPORTED` or `DEC_ERR_CORRUPT` hands the stream to the next one;
  `DEC_ERR_IO` and `DEC_ERR_NOMEM` end the attempt. So the DSP's AMR-NB decoder (mask ROM, D22)
  registers at DSP rank and opencore-amr stays the fallback; AMR-WB has only opencore.
  `test/host/audio/regtest.c` checks this with fake DSP backends.
- **Registration** is not thread-safe: audiod registers at start-up (`dec_register_arm()`, then
  the DSP manager's backends) before opening anything. At most 20 backends (`DEC_MAX_BACKENDS`).
- **Probing** (`dec_probe`) is `tags_read()` (T5.3's code, [mediad.md](mediad.md)): format,
  stream info, and `audio_start`/`audio_end` (the stream without leading and trailing tags). The
  file name's extension only decides when the content doesn't (`.mp3`, `.aac`, `.m4a/.m4b/.mp4`,
  `.flac`, `.ogg/.oga`, `.wav`, `.amr`, `.awb`).
- **Readers** (`struct dec_reader`: read, seek, size) over a file descriptor or a buffer. Every
  backend reads through a small buffer of its own (`struct dec_in`, 4-8 KiB), never more than it
  needs: seeking in a 100 MB file reads only the frames it has to. A failed read
  ends the decoding with `DEC_ERR_IO`, never as the end of the stream does, also where the error
  passes through dr_flac or Tremor, which take it for the end; the next `dec_seek()` reads again.
- **Output:** interleaved signed 16-bit PCM in native byte order, mono or stereo, at the
  stream's own rate: what the DSP PCM path takes ([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md)).
  Resampling to 32/44.1/48 kHz is T5.2's (D22). More than two channels is refused.
  `dec_get_info()` gives channels, rate, duration, average bitrate, `seekable`, and the exact
  frame count where the container states it.

## Formats and containers

| Format | Backend | Containers and variants |
|---|---|---|
| MP3 | Helix, pvmp3 (`dec_mp3.c`) | MPEG-1/2/2.5 layer III; ID3v2 (also several, and appended), ID3v1, APEv2 skipped; Xing/Info, LAME, VBRI header frames |
| AAC | Helix LC, PV aacdec (`dec_aac.c`, `mp4.c`) | ADTS (several raw blocks per frame), ADIF (one SCE or CPE), MP4/M4A (own demuxer); AAC-LC, HE-AAC v1 (SBR), HE-AAC v2 (PS, phone build only) |
| AMR-NB, AMR-WB | opencore-amr (`dec_amr.c`) | `.amr`/`.awb` storage format, all modes, SID/NO_DATA, bad-frame flag |
| Vorbis | Tremor lowmem (`dec_vorbis.c`) | Ogg, chained files (until a link changes rate or channels) |
| FLAC | dr_flac (`dec_flac.c`) | native FLAC, 8-24 bit (to 16), with or without SEEKTABLE, leading ID3v2 |
| WAV | own (`dec_wav.c`) | RIFF PCM 8/16/24/32-bit, WAVE_FORMAT_EXTENSIBLE, IMA ADPCM (Microsoft layout), A-law, µ-law |

**MP3.** Frames are synced by requiring the next header to match (64 KiB search). Gapless like
FFmpeg: with a LAME/Lavf/Lavc tag the encoder delay plus the decoder's 529 samples and the padding
are cut, and the header frame itself is never played. A damaged frame decodes as silence of its
length. Each decoder is fed exactly one frame at a time. The [mp3-dsp backend](mp3-dsp.md),
automatic where the DSP takes FW89 code (D108), is Helix's bitstream and Huffman decoding on the
ARM with the rest of the synthesis as one DSP job per granule; a C model of that job takes over
on the ARM when the DSP can't run it.

**MP4.** `mp4.c` walks at most 4096 atoms, 8 deep, and takes the first `soun` track that has its
sample tables: `stsd` (`mp4a` with `esds` object type 0x40 or 0x66-0x68; QuickTime v1/v2 sample
entries and `wave`), `stts`, `stsc`, `stsz`, `stco` or `co64`, `mdhd`, `mvhd`, and the first
`elst` entry. The tables are never loaded: a 192-byte window of each is read as it is walked, so a
two-hour file costs no more RAM than a song. The edit list is applied like FFmpeg (priming cut,
length from the edit). `moov` before or after `mdat` both work.
An edit that starts more than 16 access units in (a file cut without encoding it again) is found
through the sample tables as a seek is: only the pre-roll before it is decoded, so opening such a
file takes no longer than another. An edit that starts past the media refuses the file.

**ADIF** is the container of the phones' own `.aac` files ([hw/dsp-aac-el71.md](hw/dsp-aac-el71.md)
fact 1): an `ADIF` header with a program config element, then raw data blocks with no framing.
`lib/tags` reads the header (`tags_adif_header()`: rate, channels, the stated bitrate, and the
length from it). `dec_aac.c` builds the AudioSpecificConfig from the first program config
element (one SCE or CPE; more channels are refused) and takes each block as long as PV's decoder
found it (it byte-aligns after each block). Without frame headers a damaged block can't be
skipped by its length: the backend resynchronises on the next offset whose byte is the element
the program config names (id and tag) and from which three blocks in a row decode, each followed
by such a byte; without one within 64 KiB the stream ends.

**AAC and SBR.** PV aacdec assumes implicit SBR for LC streams at 24 kHz and below when SBR is
enabled. The backend therefore decodes the first AUs once with SBR on, reads what the decoder
found (output rate doubled, extension object type, PS), and restarts with the right setting.
On SGOLD2 the same probe precedes Helix playback. Single-block AAC-LC with
one or two declared channels uses Helix. ADIF, HE-AAC and other configurations
stay on PacketVideo. Mono streams are delivered as mono unless PS makes them stereo.

## Seeking

| Format | How | Accuracy (tests) |
|---|---|---|
| WAV, FLAC, Vorbis, M4A | sample-exact from the container (block, SEEKTABLE or bisection, granule, sample tables) | bit-exact with the continuous decode |
| MP3 | frame index (128 entries, grows as frames are seen) or a forward scan up to 1 MiB, then 7 frames of pre-roll for the bit reservoir | bit-exact |
| MP3, beyond the scan | CBR: computed; VBR: Xing table of contents; else byte rate | measured 130-160 ms off in a 120 s file; tested within 500 ms, then bit-exact |
| ADTS | as MP3; beyond the scan, the average AU size seen by the scan | measured ≤ 50 ms off; tested within 500 ms |
| ADIF | from the last indexed block (one per second of what was decoded), decoding forward up to 96 blocks (about 2 s) | bit-exact |
| ADIF, further | the byte rate decoded so far (or the stated bitrate), then the resync above | measured 46 ms (FFmpeg fixture) and 139 ms (a phone's own file) off, then bit-exact; tested within 500 ms |
| AAC with SBR | 8 AUs of pre-roll: PV's SBR envelopes take that long to reach their level | core band ≥ 35 dB, SBR band energy within 2 dB (SBR noise is not reproducible) |
| AMR | header scan, then 16 frames of pre-roll with a fresh decoder | position exact; AMR-NB ≥ 15-20 dB against the continuous decode, AMR-WB position only (its high band is seeded noise) |

Every seek re-initialises the codec, so what follows a seek does not depend on what was played
before. A seek past the end lands at the end (at most one frame is left to play).

## Tests

`test/host/audio/` (ctest `audio.decoders`, in `scripts/check.sh` tier "host"): the registry,
the readers and every decoder built with AddressSanitizer and UBSan, driven by `pcmdec` (decode,
play/seek scripts, JSON out, heap peak via `--wrap=malloc`), `decfuzz` (seven kinds of damage,
decode plus random seeks, leak check; also the Helix and DSP backends on the C models of the DSP,
to PCM and as direct output), `decioerr` (a card that fails and comes back) and `regtest`. `test_decoders.py` generates the fixtures
with `test/fixtures/audio/gen.sh` into `build/host/audio-work/` (about 15 s, 16 MB, regenerated
when gen.sh changes) and compares:

| Check | Against | Threshold | Measured (host and ARM) |
|---|---|---|---|
| WAV (all variants), FLAC | FFmpeg | bit-exact | bit-exact |
| AMR-NB, AMR-WB | opencore-amr's own build (`amrtool dec`) | bit-exact | bit-exact |
| MP3 | FFmpeg, aligned (lag must be 0) | SNR ≥ 80 dB | 83.0-88.7 dB |
| Vorbis | FFmpeg, aligned | SNR ≥ 78 dB | 80.8-81.3 dB |
| AAC-LC (no PNS) | FFmpeg, aligned | SNR ≥ 75 dB | 78.0-78.5 dB |
| AAC-LC with PNS | FFmpeg | level within 1 dB | (SNR 27 dB: the noise differs by design) |
| AAC-LC in ADIF | the ADTS fixture it was made from (FFmpeg 8 misreads ADIF) | bit-exact, and that fixture's FFmpeg check | bit-exact |
| HE-AAC v1/v2 | FFmpeg | below 3 kHz SNR ≥ 45 dB; above, energy within 2 dB per channel | 52-77 dB; 0.3-1.2 dB |
| Lengths | FFmpeg; M4A: the source | equal | equal |

The thresholds sit about 3 dB under the worst measured value. FFmpeg decodes in floating point,
so a fixed-point decoder can't be bit-exact; the brief's 60 dB is the floor. For HE-AAC the full
band isn't comparable: SBR rebuilds the high band from parameters and noise, and FFmpeg is the
outlier there (PV against fdk-aac's decoder: 33-38 dB; FFmpeg against fdk-aac: 1-15 dB).

Also tested: duration against the decode (exact where the container says it; ±5 % for ADTS, MP3
without a header frame and AMR, which lib/tags times from the first frames), chunk sizes 1, 333,
1152 and 8192 and the memory reader give identical output, seeks (above), files that aren't
audio or aren't decodable (layer II) fail with an error, every fixture cut at seven points, and
`decfuzz` over each format.

With `PCMDEC_ARM` (the test/arm/audio build, made by the host project when arm-none-eabi-gcc and
qemu-arm are installed) the same accuracy checks run on the ARM926 build under qemu-arm. The ARM
build uses pvmp3's and Tremor's ARM assembly and has PS, so it is a different decoder for those
three; AMR, AAC-LC, HE-AAC v1, FLAC and WAV are bit-identical between host and ARM.

**Fixtures** come from synthetic signals (chirp, tones, noise bursts, background noise, a silent
gap; 8-48 kHz, mono and stereo, 4-5 s and 120 s) and open encoders: FFmpeg, LAME, flac, oggenc,
and opencore-amr/vo-amrwbenc through `amrtool`. Byte-level variants (ID3 in front and behind,
`co64`, a VBRI header, ADIF made from the ADTS fixtures) come from `variants.py`. Nothing is downloaded or committed.

**HE-AAC fixtures** need an HE-AAC encoder, which no package has (Ubuntu's fdk-aac is built
without SBR and PS). Build fdk-aac's example encoder (host only; its license is not FW89's
concern as it is never linked or shipped) and point `AACENC_HE` at it; without it the HE-AAC
tests are skipped:

```sh
git clone --depth 1 https://github.com/mstorsjo/fdk-aac tmp/src/fdk/src
cmake -S tmp/src/fdk/src -B tmp/src/fdk/build -DBUILD_PROGRAMS=ON -DBUILD_SHARED_LIBS=OFF
cmake --build tmp/src/fdk/build --parallel
export AACENC_HE=$PWD/tmp/src/fdk/build/aac-enc     # then scripts/check.sh host
```

FFmpeg 8 no longer encodes AAC-LTP, so LTP is not tested.

## On the phone's CPU

`test/arm/audio/` builds the decoders and `pcmdec` for the ARM926EJ-S (ARMv5TE, ARM mode,
newlib with semihosting) with `--gc-sections`; `bench.py` builds it at -O2 and -Os and measures
under qemu-arm user mode. Run `.venv/bin/python test/arm/audio/bench.py` (it generates the
fixtures; add `AACENC_HE` for the HE-AAC rows).

**Speed is an estimate.** qemu-arm counts the guest instructions executed (from its
`in_asm`/`exec` log, `icount.py`), minus an open-only run. Cycles are not modelled: the MHz
column assumes 1.5 cycles per instruction on the ARM926 (a guess for codec loops with cache
misses and multiplies). Measured on the phone, it will differ.

Code size (bytes, from the link map; flash = text + rodata, RAM = data + bss; 2026-12-06):

| Decoder | flash -O2 | flash -Os | RAM |
|---|---:|---:|---:|
| MP3 (pvmp3) | 43,754 | 39,738 | 0 |
| AAC/M4A (PV aacdec, with SBR and PS) | 154,570 | 134,750 | 0 |
| AMR-NB (opencore) | 61,884 | 58,472 | 0 |
| AMR-WB (opencore) | 59,807 | 53,755 | 0 |
| Vorbis (Tremor lowmem) | 89,340 | 80,520 | 0 |
| FLAC (dr_flac) | 55,830 | 47,561 | 80 |
| WAV (own) | 3,298 | 2,898 | 0 |
| registry, readers, lib/tags (shared with mediad) | 30,392 | 29,867 | 68 |
| **all** | **498,875** | **447,561** | **148** |

Memory (heap peak: the decoder's state and buffers, from open (including the probe's temporary
`struct tags`) through decode and three seeks;
stack: deepest use measured by painting) and speed:

| Stream | Heap | Stack | Minstr per s of audio, -O2 | ~MHz -O2 | Minstr/s -Os |
|---|---:|---:|---:|---:|---:|
| MP3 128 kbit/s CBR, 44.1 kHz stereo | 41,812 | 2,612 | 14.1 | 21 | 14.2 |
| MP3 VBR -V2, 48 kHz stereo | 41,812 | 2,612 | 16.5 | 25 | 16.7 |
| MP3 MPEG-2 VBR, 22.05 kHz mono | 41,812 | 2,612 | 4.3 | 6 | 4.4 |
| AAC-LC 128 kbit/s M4A, 44.1 kHz stereo | 136,276 | 3,260 | 13.8 | 21 | 16.6 |
| AAC-LC 160 kbit/s ADTS, 48 kHz stereo | 136,276 | 2,612 | 15.2 | 23 | 18.3 |
| HE-AAC 48 kbit/s ADTS, 44.1 kHz stereo | 136,276 | 2,612 | 28.0 | 42 | 30.3 |
| HE-AAC v2 32 kbit/s M4A, 44.1 kHz | 136,276 | 3,260 | 37.6 | 56 | 39.9 |
| Vorbis q4, 44.1 kHz stereo | 35,314 | 7,912 | 18.2 | 27 | 21.5 |
| Vorbis q6, 48 kHz stereo | 57,510 | 4,712 | 22.2 | 33 | 26.0 |
| FLAC -8, 44.1 kHz stereo | 37,296 | 4,876 | 7.4 | 11 | 8.2 |
| FLAC 24-bit, 48 kHz stereo | 41,368 | 4,876 | 8.3 | 12 | 9.4 |
| WAV PCM 16-bit, 44.1 kHz stereo | 8,392 | 2,184 | 1.5 | 2 | 1.5 |
| WAV IMA ADPCM, 44.1 kHz stereo | 8,392 | 2,184 | 3.8 | 6 | 4.8 |
| AMR-NB 12.2 kbit/s | 6,672 | 1,720 | 5.6 | 8 | 6.2 |
| AMR-WB 23.85 kbit/s | 10,302 | 1,500 | 15.5 | 23 | 20.4 |

Reading the tables:

- **-O2 is proposed for the decoders.** -Os saves 51 KB of flash but costs AAC 20 %, AMR-WB 32 %
  and Vorbis 17-18 % more instructions; pvmp3's hot loops are assembly either way. CPU time at
  104 MHz is scarcer than flash.
- **PV aacdec's 136 KB** is one allocation: its state with SBR and PS for two channels. Built
  without PS it is smaller, but HE-AAC v2 is common in downloaded music.
- **Stack:** Tremor uses `alloca` for per-packet work (sizes from the stream's setup, bounded by
  its blocksizes); 8 KB is the most seen. audiod's decoding thread should have 16 KB.
- All within one realtime stream on a 104 MHz ARM926 by these estimates, HE-AAC v2 being the
  heaviest (about half the CPU); the DSP decoders (T5.2/S0.x) exist to take that off the ARM.
- The PV decoders are C++ sources but pull in no C++ runtime (no `operator new`, no exceptions,
  no RTTI): the link map has no libstdc++ or libsupc++ members.

## In the firmware build

The firmware build (doc/development.md, "Compiler flags and layers") compiles the codecs as ARM
at `-O2 -fwrapv` and the registry and backends as FW89 code (`-Werror`, layer `services`).
audiod's player registers them (`dec_register_arm()`), so every image that runs audiod carries them.
Sizes when they were added, before audiod called them (2026-12-06, EL71; S75 is within 100 bytes):

| Image | without decoders | with decoders | difference |
|---|---:|---:|---:|
| release (`-Os` userland) | 87,112 | 557,328 (forced in for the measurement) | +470,216 |
| debug (`-Og` userland) | 98,284 (reference removed for the measurement) | 573,812 | +475,528 |

Static RAM grows by 144 bytes (registry table and dr_flac). Per library in the release image
(from the map): pvaac 144,646, Tremor 87,844, AMR-NB 60,276, AMR-WB 59,863, dr_flac 53,547,
pvmp3 39,410, registry and backends about 20 KB. The decoders allocate their state from the
heap at open (table in "On the phone's CPU").

## FLAC on the DSP (T5.1d)

`flac-dsp` (`src/dec_flac_dsp.c`) is a registry backend at `DEC_RANK_DSP`, so it is tried before
dr_flac.

**What runs where.** The backend:
- reads STREAMINFO and finds each frame: the sync code, the header's CRC-8, and the next header
  together with this frame's CRC-16;
- seeks by bisection over the headers' sample numbers;
- hands each frame to a frame decoder behind `struct dec_flac_dsp_ops`.

On the phone, `services/audiod/src/out_dsp.c` plugs in `dsp_flac_decode()` from
`platform/dsp/flac.c`:
- the frame goes to a window at D:1C00 with WRITE_DSP, staged through shared RAM;
- FLAC_FRAME (53) sets it up;
- FLAC_RUN (54) takes the frame's next words into the window and decodes up to 64 samples per
  command (the code takes up to 128; see "Real-time margin") into shared RAM, plus a subframe's warm-up samples. The ARM sends next words only
  once fewer than 0x1E0 are unread, and only then does the DSP move the unread words down to the
  window's start: the move is part of the command, and a command's DSP time holds off the stock
  player's interrupts (doc/hw/dsp-boot.md fact 16).

The commands go on pipe 1 (`DSP_PIPE_CONFIG`), apart from the GSM layer 1's (below).

The DSP code is `dsp/flac/flac.asm`. `dsp/flac/gen.py` assembles it into
`platform/dsp/dsp_flac_code.h`, and `platform/dsp` loads it with WRITE_PROG after every DSP boot,
routes last (D23). Each FLAC_RUN raises the DSP-to-ARM line 2 at its end (TOMCU2, bit 2 of
D:DE10). The thread sleeps on a semaphore. The interrupt handler can send another command
without waking it, up to eight commands per group. Each command still returns through the
stock dispatcher. The handler stops on a frame boundary, error, missing acknowledgement,
modem claim, input refill or output drain.

Bit 0 of the third parameter marks the frame end in the input window. Bit 1 requests a
continuation with no new input, preserving the output pointer. The reply counts all PCM
frames since the first command of the group. Both processors limit the continuation
offset to 288 words in the 480-word buffer, leaving space for a full stereo slice including
32 warm-up samples per channel. The ARM checks the count against both the buffer and
the remaining frames in the block before copying. The debug counter `slices` still counts
individual commands. `max_slice_us` now covers one wait for a whole group.

**Command grouping measurements, 2026-12-16.** EL71 debug, emulator memory timing
enabled, GSM off. A separate `fw89 decode --time` run followed each PCM hash comparison.

| Stereo input | Commands | DSP before | DSP grouped | dr_flac |
|---|---:|---:|---:|---:|
| 997 Hz tone, 44.1 kHz, 8 s | 11,102 | 3.71 s | 1.84 s | 0.55 s |
| Pink noise, 48 kHz, 3 s | 4,532 | 1.58 s | 0.83 s | 0.24 s |

Both PCM hashes matched the old DSP path. The DSP completed all 77 and 32 frames,
respectively. During tone playback the sampled load fell from 77.8% to 51.1%.
The grouped capture measured 997.002 Hz with purity 0.9963 and no gaps. These emulator
measurements cover decoder time and total playback load. Hardware timing remains untested.

On the EL71 headset's 32 kHz stereo graph, 12 starts of the four-second
`audiod_test.py` FLAC noise fixture had no underruns or repeated half-buffers.
The lowest channel correlation against `audiod_render` was 0.99941. Of 384 frames,
the DSP decoded 369. The ARM decoded 15 while the GPRS packet channel held the
staging area. All subsequent frames returned to the DSP.

The ARM now packs unaligned compressed bytes directly into 16-bit shared words,
zero-padding an odd tail. This removes 960 bytes of static scratch storage. The
`fw89 dsp-mem flac-code` diagnostic uses a local 32-word readback buffer.
Across five warmed runs with grouping enabled, median time changed from 1.86 to
1.82 s for the tone and 0.82 to 0.80 s for the noise.

**Scope and fallbacks:**
- Supported: up to 2 channels, 4–16 bits, blocks up to 4608 samples, frames up to 19,192 bytes;
  every channel assignment, fixed predictors, LPC up to order 32, Rice and escaped partitions,
  wasted bits.
- Streams over 16 bits or 2 channels: the backend refuses them at open, and dr_flac decodes them.
- A frame the DSP refuses or finds broken: the backend decodes it with dr_flac over a one-frame
  stream, so the output stays dr_flac's bit for bit.
- Any other DSP error turns the DSP decoder off until the next DSP boot.
- On T5.1's fixtures every frame of every stream up to 16 bits ran on the DSP (`dsp_refused=0`);
  `flac_24_48k_st` went to dr_flac at open.

**Where the PCM goes: back to the ARM, into audiod's pipeline.**
- audiod resamples (48 kHz and other rates), applies the EQ and volume, and owns the PCM path's
  mutex and `dsp_pcm_shutdown()` contract. PCM written straight into the stock PCM buffer would
  bypass all of that, and would only work for 44.1 kHz.
- Reading the PCM back costs part of the 69 ms per 5 s measured below for all transfers
  (1.3 % of the ARM).
- So only the one mode exists (proposed in T5.1d's report).

**Direct FLAC playback**

For supported seekable files at the output rate, audiod queues one compressed
frame at a time. The DSP copies decoded groups to the synthesis job area and
appends them to the PCM FIFO, including seeks into a frame. The input window
ends before D:2400. This supports local output and matching-rate Bluetooth
SBC. Check the FLAC direct frame count with `fw89 dsp-info`. Higher bit
depths than 16 bits use the software decoder.

**Boards:**
- **EL71 and E71** enable FLAC on the DSP. With memory timing enabled, both produced
  identical PCM hashes for the two stereo fixtures above. On E71, the 997 Hz capture
  measured 997.0014 Hz with purity 0.99642 and no gaps. Both boards read back the
  expected program words before and after playback.
- **S75 and S68** keep dr_flac. Their shared DSP personality enables the smaller MP3,
  AAC and interpolation kernels. The FLAC frame window and predictor history need
  additional XRAM whose availability during modem activity remains unverified.

**Budget**

| Resource | Used | Of |
|---|---|---|
| P-RAM | P:1A5E–1E2D, 976 words | next FW89 codec at P:1E50 |
| Routes | IDs 53 and 54 (P:1FE4–1FE7) | 53–66 |
| XRAM | first channel D:0A00–1BFF, frame window 1C00–2A5F, variables and tables 3800–38FF, LPC coefficients and history 3840–3A7F | free with layer 1 camped (doc/hw/dsp-memory-map.md facts 24, 25); not during a call (fact 26) |
| Shared RAM | 0x380–0x55F, 480 words for a group of PCM slices or input staging | below layer 1's words from 0x56A; the packet channel's records lie inside and it claims them (doc/hw/dsp-memory-map.md fact 28) |
| DSP interrupt line | 2 (TOMCU2) | |

**DSP instructions per sample** (per channel). These come from Teakra's interpreter, run one
instruction at a time over each fixture with a PC histogram: instruction counts, not TeakLite
cycles.

| Fixture | Instructions per sample | Slices |
|---|---:|---:|
| flac_16_44k_st (flac -8, 44.1 kHz stereo) | 102.1 | 3499 |
| flac_ls_44k_st / flac_rs_44k_st | 96.0 / 96.3 | 3493 |
| flac_lpc32_48k_st (LPC order 32, the worst) | 145.0 | 3803 |
| flac_gen_var_48k_st | 106.7 | 178 |
| flac_gen_16_44k_st, flac_indep_32k_st | 81.3, 80.0 | 1296, 2056 |
| flac_16_8k_mo, flac_8_22k_mo, flac_gen_12_32k_st | 78.5, 74.1, 77.9 | 278, 711, 260 |
| flac_fixed_24k_st, flac_gen_8_16k_mo | 66.8, 58.7 | 1584, 50 |
| sine_44k_st (1 kHz, flac -8) | 50.7 | 5599 |

Where CD stereo spends them (128-sample slices, 102 per sample):
- LPC prediction: 32;
- Rice decoding: 27;
- the residual loop: 20;
- output and stereo decorrelation: 19;
- the rest: 4.

At 138.67 MHz (doc/hw/dsp-audio-el71.md fact 29) and one instruction per cycle:
- 44.1 kHz stereo is 9.0 M per second, 6.5 % of the DSP;
- the LPC-32 48 kHz stream is 13.9 M, 10.0 %.

The longest command is about 29,300 instructions (0.21 ms). S0.3 estimated 570 words and about
5 MHz for order-12 streams; the decoder handles more (order 32, every assignment, wasted bits),
hence 897 words.

**Real-time margin, measured in the emulator** (`test/emu/flac_dsp_test.py`):
- An 8 s 1 kHz sine played at 44.1 kHz with flac-dsp and with dr_flac: 1000.0 Hz, no gap over
  5 ms and no underruns either way.
- `fw89 tone 440 3` and a volume change still work afterwards.
- FLAC_RUN time against the audio's length: 44.1 kHz stereo decodes 6.8–7.9× faster than
  real time, and the LPC-32 48 kHz stream 5.9× faster. That is in the emulator's default
  host-clocked time, so it depends on the host.
- The emulator runs the DSP's real interrupt handling, so these numbers include the stock code's
  share.

**ARM time saved.** Three measurements, each stated as what it is:

| Measurement | dr_flac | flac-dsp |
|---|---:|---:|
| ARM926 instructions of the decoding code (qemu-arm, -O2, C model of the DSP removed; flac_16_44k_st) | 7.63 M per s | 2.24 M per s (−71 %): framing and CRC 1.1, buffers 1.0 |
| Emulator, instruction-clocked (`--qemu-icount shift=3`: 8 ns per ARM instruction), `fw89 decode --time`, 5 s of flac_16_44k_st | 340 ms | 770 ms wall: 538 ms in FLAC_RUN, the thread asleep; 69 ms copying frames in and PCM out plus the other commands; 163 ms framing and reading the file |
| Emulator, default host-clocked, same file | 630 ms | 1120 ms wall, 633 ms in FLAC_RUN: 487 ms outside (−23 %) |

Reading the table:
- Outside the DSP's runs, the ARM spends 232 ms instead of 340 ms per 5 s of CD audio (−32 %,
  instruction-clocked). The decoding work itself shrinks to under a third.
- Moving the data and running about 3600 commands per 5 s costs what remains:
  - each command is a pipe command, an interrupt and two context switches;
  - the FLAC_RUN time includes that ARM work, and NuttX has no per-thread CPU time to separate
    it (`CONFIG_SCHED_CRITMONITOR` is off).
- Longer slices would mean fewer commands, but the stock player can't wait for them (doc/hw/
  dsp-boot.md fact 16):
  - with 384 samples per slice (3499 → 1184 commands, 63 ms less FLAC_RUN time, instruction-
    clocked), the stock PCM output dropped and repeated samples whenever the DSP decoded; the
    emulator's audiod and player tests caught it;
  - with 16 and with 128 samples, a WAV playing while flac-dsp decoded was captured identical to
    the same playback beside a dr_flac decode;
  - but with 128, FLAC played on the headset's 32 kHz graph (audiod_test's noise fixture) came
    out with stale halves of the stock player's ring in it, 16 samples each, in the first half
    second of a track while audiod decoded ahead: 23 in 24 plays instruction-clocked, with or
    without layer 1, and audiod_test's pipeline flac at 0.89–0.92 under host load
    (doc/hw/dsp-boot.md fact 16). With 64, none in 24 plays instruction-clocked and 96 plays
    host-clocked, 8 emulators at once (48 of them beside 24 CPU burners).

  FLAC_RUN asks for 64 (`SLICE` in `platform/dsp/flac.c`; the DSP code still takes up to
  BUDGET_MAX = 128). That costs about 40 % more time in the DSP path for the same audio
  (commands, interrupts and context switches); 32 kHz stereo still decodes about 8× faster than
  real time. S0.3 had suggested 64 with a margin for voice calls; the phone will tell.
- CPU load during playback (`fw89 powerd load`) differed by less than its noise, ±3 points
  around 30–40 %, in both clock modes.
- The phone will differ: shared-RAM accesses and command latency on the real EL71 are not
  measured yet.

**Lessons from the TeakLite** (the emulator models them; Teakra, the 3DS's Teak, doesn't):
- dual-operand multiplies read the r4/r5 operand from YRAM only (doc/hw/dsp-memory-map.md
  fact 22);
- only r0–r5 address memory (fact 23); `dsp/tools/dspasm.py` now refuses `[r6]`/`[r7]` operands;
- the stock command interrupt reloads sp through st1's data page on the way out, so handlers keep
  st1 (doc/hw/dsp-boot.md fact 24).

Teakra is therefore useful for instruction counts and quick bit-exactness runs, but the emulator
is the test (D23).

**Tests:**
- `test/host/audio` runs the backend with `flacmodel.c`, a C model of the DSP code (`pcmdec -D`),
  against dr_flac on every FLAC fixture: with and without refused frames, with seeks and with
  damaged input.
- ctest `dsp.flac_code_check` fails when `dsp_flac_code.h` is older than `flac.asm` (skipped
  without the Teakra tools).
- `test/emu/flac_dsp_test.py` (`scripts/check.sh`, EL71) checks:
  - every fixture's `fw89 decode` hash with flac-dsp, dr_flac and the registry's choice against
    `test/fixtures/audio/flac_pcm.py` on the host;
  - the sine playback and its capture;
  - `tone` and `audio vol`;
  - with `audio.dsp_decoders = 0` in `/data/fw89var/fw89-test.cfg`: "audiod: dsp decoders none", and
    dr_flac with the same hashes.

**Debug commands:**
- `fw89 decode FILE [--backend NAME] [--time]` prints `PCM <frames> <sha256>`, plus the wall
  time and the DSP counters;
- `fw89 play FILE [--backend NAME]`;
- `fw89 dsp-info [flac-reset]` prints the DSP decoder's counters: frames, refused, slices,
  samples, busy and run time, longest slice.

A `fw89 decode` slice sometimes shows about 70 ms. The command thread has the UI's priority, and
NuttX here is FIFO without time slices (`CONFIG_RR_INTERVAL=0`), so a UI redraw that starts
while the thread sleeps runs to its end first. audiod's decoding thread (priority 160) doesn't
see this: its longest slice in playback was about 1 ms.

**The GSM layer 1 on the same DSP (found with D66, fixed 2026-12-11).** Every image runs the
telephony stack, so layer 1 is on the DSP while a FLAC file plays. In the `flac-dsp` row of
2026-12-10 a FLAC_RUN answer came back wrong after 21 frames (-EIO), the decoder turned itself
off, and frames it had decoded before were wrong (the PCM hash differed). There were three
collisions, all found on the EL71 emulator:
- **Pipe 0.** FLAC's commands shared pipe 0 with layer 1's frame interrupt (`dsp_irq_send`),
  and the pipe's mutex keeps threads apart, not the interrupt: either side could write over the
  other's command or reply. Now each pipe's command words have one owner at a time, a thread or
  the interrupt (the slot in `platform/dsp/manager.c`, rules in `platform/include/platform/dsp.h`),
  and FLAC's commands go on `DSP_PIPE_CONFIG`, which no interrupt uses.
- **Shared RAM.** IN was 0x200 words from 0x380, over layer 1's PDCH timeslot words
  (0x56A–0x56D) and its AFC word (0x57A) (doc/hw/gsm-l1-dsp.md facts 18, 23). It is now 0x1E0
  words, ending at 0x55F; a once-a-second dump of 0x380–0x57F on a camped phone showed no other
  word changing. *2026-12-12:* the packet channel does write there: its downlink records
  (0x3B2 on) and buffer offsets (0x42A–0x431) (doc/hw/dsp-memory-map.md fact 28). It claims the
  words (`dsp_staging_claim()`, `platform/gsm-l1/l1_pdch.c`) from before it writes them until the
  DSP has taken its BB_OFF, and starts at a later block while a FLAC command is still running;
  FLAC sends no command that uses them while they are claimed and leaves the frame to dr_flac.
- **XRAM.** Layer 1's DSP code writes D:0001–099A, D:2A6B–2B5C and D:2FFB–30E2, inside the old
  first-channel buffer and frame (doc/hw/dsp-memory-map.md facts 24, 25; `fw89 dsp-mem` probes
  while scanning, camped, on GPRS and on an SDCCH). P-RAM was untouched (`fw89 dsp-mem
  flac-code`). The free range D:09A0–2A5F holds CH0 (D:0A00–1BFF) and a frame window
  (D:1C00–2A5F, 3676 words) but not a whole 19,192-byte frame, so the frame is streamed: FLAC_FRAME
  takes the first window's worth, and a FLAC_RUN that brings next words moves the unread words
  down and appends them (the protocol is in `dsp/flac/flac.asm`'s header). FLAC keeps nothing in
  XRAM from one frame to the next. *2026-12-12:* at first every FLAC_RUN moved the unread words,
  up to 3,600 of them, also when it brought none; the longer commands held off the stock player
  so long that on the headset's 32 kHz stereo graph it repeated 72-sample chunks for as long as
  FLAC decoded (the audiod and player checks of 2026-12-12, correlation 0.79 and -0.10). The ARM
  now sends words only once fewer than 0x1E0 are unread, and the DSP moves only then.
- **Traffic channels.** During a call the stock code also writes D:12F4–1313, 1398–14D3,
  18C4–1963, 29AB–2A5F and 3A6B–3AC8 (fact 26), and no range big enough is free in every mode.
  So layer 1 claims the XRAM (`dsp_xram_claim()`, `platform/gsm-l1/l1_tch.c`) from before its
  TCH_26 until the channel ends; meanwhile `dsp_flac_decode()` refuses frames, and a frame during
  which a claim came is refused after the fact. The backend decodes refused frames with dr_flac
  over the same buffer, so no DSP output reaches audiod while a call can touch the XRAM. The
  packet channel leaves the XRAM alone (doc/hw/dsp-memory-map.md fact 27) but claims the shared
  staging words (above).

Tested on the EL71 emulator (`test/emu/flac_dsp_test.py`, layer 1 camped): every fixture's PCM
hash equals the host's dr_flac, no frame refused, the sine has no dropout. A playback of the sine
with `--backend flac-dsp` while a full-rate call started on the Osmocom network (`tools/gsmnet`):
69 frames on the DSP, the 18 decoded during the call refused and done by dr_flac, the decoder
still on; the captured sine was 8.00 s, one clean sine in every 20 ms window, no dropout; the
call's channel had no bad block.

The sine of one check run showed a 19.8 ms dropout; another run of the same build did not. In a
run of eight plays back to back the same 19.8 ms gap sat exactly at the end of the first play:
the capture holds only what the DSP plays, so less than 20 ms of silence lay between two plays,
and the span detector (`tools/emu/audio.py`, 20 ms split) joined them into one tone with a gap.
The test's sine now starts and ends with 0.25 s of silence. Separately, slow FLAC_RUN commands
(up to 23 ms) are the ARM's waiting, not the DSP's: the DSP answered within 0.1 ms and the thread
woke about 18 ms later, and a 1 ms `usleep` loop at priority 170 on an idle phone came back up to
20 ms late (host load average 14–26). The emulator is host-clocked; audiod's 2 s ring covers it.

The backend's source is built at -O2 on the ARM, like the codecs (D24). Its CRC-16 and frame
search replace dr_flac's work.

## AAC on the DSP

AAC-LC runs as [DSP jobs](aac-dsp.md) after Helix's Huffman decoding (D122). FW89's
earlier commands 56 and 58 (IMDCT rotations and FFT stages for PacketVideo) were deleted
(D55, 2026-12-18). [The stock investigation](hw/dsp-aac-el71.md) found an ARM PacketVideo
decoder and no stock AAC decoder entry point on the DSP.

**Where PV aacdec spends the ARM's time** (ARM926 build under qemu-arm, instructions per
function, 5 s of AAC-LC at 128 kbit/s, 44.1 kHz stereo, ADIF; 72.3 M instructions, 14.3 M per
second of audio):

| Part | Functions | Share |
|---|---|---:|
| Filterbank: IMDCT through a 512-point complex FFT, pre/post rotation, windowing and overlap | `fft_rx4_long`, `trans4m_freq_2_time_fxp_2`, `inv_long_complex_rot`, `imdct_fxp`, `mix_radix_fft`, `digit_reversal_swapping`, `q_normalize`, short blocks | about 65 % |
| Noiseless decoding and inverse quantisation | `huffspec_fxp`, `unpack_idx*`, `decode_huff_*`, `hufffac`, `esc_iquant_scaling` | about 24 % |
| Stereo and PNS | `ms_synt`, `intensity_right`, `pns_*` | about 3 % |
| Copies | `memcpy`, `memset`, `memmove` | about 7 % |

These shares describe the original ARM decoder. The 65% filterbank share
includes several stages still on ARM. The next filterbank steps are sine and KBD
windowing and persistent per-channel overlap state. A performance gain
also requires keeping intermediate values on the DSP. Moving scratch
buffers between the processors after each operation is expensive.

## Vendored code

Each decoder is under `third_party/codecs/<name>/` with its LICENSE and a PROVENANCE file
(upstream, revision, what was imported, local changes); `third_party/codecs/CMakeLists.txt`
builds them. They are built with `-fwrapv`: the fixed-point code (3GPP basic operators, PV,
Tremor, dr_flac) assumes that signed arithmetic wraps, as it does on ARM. In the host tests UBSan
checks everything else, except left shifts of negative values (GCC defines them) and, in PV
aacdec only, shift counts of 32 and more (its SBR code relies on ARM's result for them; HE-AAC is
also checked on the ARM build). Local fixes, all found by these tests and marked `FW89:` in the
sources:

- **pvmp3:** region boundaries of damaged side info clamped to the band table (read out of bounds).
- **PV aacdec:** guard entries around the window tables (pipelined loops read one past either
  end); TNS bottom band clamped at 0 as the standard says (segfault); pulse data past the last
  band or coefficient ignored (read and write out of bounds); escape values and pulses limited
  to 8191 and the inverse quantiser's table indices masked (reads far past the table); SBR
  frames with too many envelopes or a bad border pointer, and SBR headers without bands,
  rejected (stack and table indices out of bounds); the SBR CRC length clamped (it read far past
  its buffer). PV aacdec was replaced by FDK in Android 4.1, so it never got Android's later
  security fixes. Fuzzing found something new in it with almost every batch of seeds until these
  fixes; more fuzzing (longer, coverage-guided) is worthwhile before release.
- **opencore-amr:** the AMR-NB wrapper's encoder includes are guarded (the encoder isn't
  imported); AMR-WB's `voice_factor` caps shift counts at 15 (undefined shifts on damaged frames).
- **Tremor:** a chained file's first link was decoded with the last link's setup (open left the
  last link's headers loaded); empty packets are rejected instead of dereferenced.
