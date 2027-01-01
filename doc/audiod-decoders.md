# audiod's decoders

`services/audiod/decoder/` is audiod's decoder registry with a software decoder for every supported
format and, on SGOLD2, DSP decoders for MP3, AAC-LC and FLAC. It is plain C17 over POSIX, `lib/tags`
and the vendored codecs in `third_party/codecs/`, so the same code runs in the host tests, under
qemu-arm and in the firmware. The API is `include/audiod/decoder.h`.

## The registry

- **Backends** (`struct dec_backend`): a format (`enum tags_format`), a rank, a state size and
  five calls: `open`, `info`, `decode`, `seek`, `close`. The registry allocates the state (zeroed,
  `state_size` bytes) in the same block as its own handle; backends allocate more only when the
  codec library insists (PV's decoder memory, Tremor, dr_flac).
- **Ranks:** `DEC_RANK_DSP` (200) beats `DEC_RANK_ARM` (100). `dec_open()` probes the file, then
  tries the format's backends from the highest rank down, in the order of registration within a
  rank. A backend that returns `DEC_ERR_FORMAT`, `DEC_ERR_UNSUPPORTED` or `DEC_ERR_CORRUPT` hands
  the stream to the next one; `DEC_ERR_IO` and `DEC_ERR_NOMEM` end the attempt.
  `test/host/audio/regtest.c` checks this with fake DSP backends.
- **Registration** is not thread-safe: audiod registers at start-up (`dec_register_arm()`, then
  the DSP backends in `src/out_dsp.c`) before opening anything. At most 20 backends
  (`DEC_MAX_BACKENDS`).
- **Probing** (`dec_probe`) is `tags_read()` ([mediad.md](mediad.md)): format, rate, channels and
  tags. The file name's extension only decides when the content doesn't (`.mp3`, `.aac`,
  `.m4a/.m4b/.mp4`, `.flac`, `.ogg/.oga`, `.wav`, `.amr`, `.awb`).
- **Readers** (`struct dec_reader`: read, seek, size) over a file descriptor or a buffer. Every
  backend reads through a small buffer of its own (`struct dec_in`, 2-8 KiB; 20 KiB for `flac-dsp`),
  never more than it needs: seeking in a 100 MB file reads only the frames it has to. A failed read
  ends the decoding with `DEC_ERR_IO`, never as the end of the stream does, also where the error
  passes through dr_flac or Tremor, which take it for the end; the next `dec_seek()` reads again.
- **Output:** interleaved signed 16-bit PCM in native byte order, mono or stereo, at the
  stream's own rate; audiod resamples. More than two channels is refused.
  `dec_get_info()` gives channels, rate, duration, average bitrate, `seekable`, and the exact
  frame count where the container states it.

**Which decoder plays what:**

| Format | EL71, E71 | S75, S68, C81 | Then, in order |
|---|---|---|---|
| MP3 | `mp3-dsp` ([mp3-dsp.md](mp3-dsp.md)) | the same | `helix-mp3`, `pvmp3`* (MPEG-2.5, which Helix can't sync to) |
| AAC-LC (ADTS, MP4) | `aac-dsp`, `m4a-dsp` ([aac-dsp.md](aac-dsp.md)) | the same | `helix-aac`, `helix-m4a`, `pvaac`* |
| HE-AAC, ADIF | `pvaac`* | the same | |
| FLAC | `flac-dsp` ("FLAC on the DSP") | `dr_flac`* | `dr_flac`* (over 16 bits or 2 channels) |
| AMR-NB, AMR-WB* | OpenCORE with DSP pitch prediction | the same | OpenCORE on ARM |
| Vorbis*, WAV | software | software | |

\* In the codecs package (below).

SGOLD phones have no DSP backends: Helix first, then PacketVideo. The SGOLD RAM image has no Helix,
and host builds use PacketVideo.

- `audio.dsp_decoders` in a build's `/data/fw89var/fw89-test.cfg` or `/card/fw89-test.cfg`
  changes the choice: 0 no DSP decoders (and no FIR interpolation), 1 the default (apart from AMR pitch prediction the ARM decodes for
  the phone's own outputs, the DSP plays MP3 and AAC directly into a Bluetooth SBC headset's encoder), 2 the DSP
  decoders everywhere, FLAC video soundtracks too (for comparisons), 3 as 2 without direct output,
  4 direct output on the phone's own outputs too. The boot log says `audiod: dsp decoders <names>` or `none`.
- `fw89 play FILE --backend NAME` and `fw89 decode FILE --backend NAME` choose a backend by name.
- The mask ROM has an AMR-NB decoder (command 25). FW89 doesn't use it: `.amr` is decoded by
  opencore-amr. Its PCM feeds both the local output and Bluetooth.

**AMR and Bluetooth filters on SGOLD2.** OpenCORE selects the adaptive codebook lag, phase and
coefficients on ARM. [Command 57](../dsp/fir/codec.asm) predicts each subframe in place in a
copy of the excitation history, so short lags read the samples just produced. NB uses 20 Q15 taps
and 40 samples, WB 32 Q14 taps and 65 samples including lookahead. ARM handles bit unpacking,
the remaining synthesis and postfilter, seeks and error concealment.

For WAV and decoded AMR, audiod converts PCM to the negotiated stereo rate. For identical
channels, SBC analyzes once when all 72 history pairs match too. A return to stereo restores both
histories from ARM. The bit allocator and packet packing stay on ARM.

VisualOn AAC-LC shares one MDCT when both input channels, their delay lines and window types
match. For temporal noise shaping the DSP computes the final autocorrelation lag over the first
384 spectral lines (or fewer for short windows), shifting each product right by nine. ARM adds
the remaining terms, computes the preceding lags and handles the transform, quantization and
bitstream. This bounds the wait for synchronous commands on the Bluetooth controller thread.
The same encoder serves recordings. Compatible AAC passthrough skips encoding.

For Bluetooth stereo at 44.1 and 48 kHz the optional `aacenc_limit` export sets the maximum
number of raw AAC bytes per 1024 samples. Each bounded frame has its own budget. It borrows
no bits from earlier frames. Only fixed-rate links need fill on quiet passages.
The masking model aims for at most 576 bytes of coefficients and leaves the final size check
to the quantizer. That avoids dropping
audible bands on sharp attacks just to match a rate estimate. Changing the limit preserves the
transform overlap. Recordings and the 128 kbit/s fallback keep the normal bit reservoir.

The [driver](../platform/dsp/fir.c) shares the filter overlay with FIR, EQ and SBC. AMR pitch and
SBC need only a program write when they alternate with valid SBC history. They share a command
entry point and keep their coefficients in separate YRAM ranges. Contention, a radio claim or an
unsuccessful command leaves the original input for the ARM routine. The package loader binds
optional callbacks for AMR-WB and AAC encoding on first open. Older packages run those routines
on ARM. The debug setting
`audio.dsp_decoders = 0` disables both new filters. The `fw89 dsp-info` filters line counts
completed NB and WB subframes and AAC correlation calls. The emulator tests
`playback-filters-sbc` and `playback-filters-aac` check counter changes and decode the packets
received by a simulated headset for AMR-NB, AMR-WB and WAV.

Why Helix before PacketVideo (D106): it leaves more ARM time on the EL71, clearly for stereo AAC
([dsp-phone-bench.md](dsp-phone-bench.md#which-decoder-leaves-more-arm-time)).

Vorbis and IMA ADPCM aren't worth a DSP backend: Vorbis needs 32 × 32-bit products (four TeakLite
MACs each) and is rare, and IMA ADPCM already costs only about 5 MHz of the ARM.

**The codecs package** (D131). In flash images these codecs are libraries of the `codecs` package,
not in the image. Each is opened by itself, so a FLAC file doesn't load the AAC decoder:

| Library | Codec | Images |
|---|---|---|
| `codecs` | AMR-WB | SGOLD2, SGOLD |
| `vorbisdec` | Ogg Vorbis and Vorbis packets for Video | SGOLD2, SGOLD |
| `flacdec` | dr_flac | SGOLD2 |
| `aacdec` | PV aacdec | SGOLD2 |
| `mp3dec` | pvmp3 | SGOLD2 |
| `aacenc` | the AAC encoder (`services/audiod/encoder/src/library.c`): camera sound, Bluetooth | SGOLD2; part of the image on SGOLD |

The SGOLD images link the last four, because their packages have only 8 MiB.

- `dec_library.c` registers stand-ins for Vorbis, AMR-WB and dr_flac under the real backends' names;
  each stream opens the library from the apps store and forwards to its backend. The PV decoders are
  called through `arm_codecs.h`. The last stream's close closes the library: its hot code (`*.hot`)
  leaves the RAM, and the store can write.
- The split package requires core 0.104. Music opens `vorbisdec` for Ogg files. If the library
  is unavailable it also tries the file decoder in `codecs`, where versions through 1.3 put both
  backends. AMR-WB needs only its own export from `codecs`.
- **Without the package, or while the store writes,** they decline the stream
  (`DEC_ERR_UNSUPPORTED`). AAC-LC still plays: Helix takes the rate and the channels from the header.
  An HE-AAC stream whose header doesn't say so then plays without its upper half. Ringtones in
  HE-AAC, as the phones' own are, are silent (owner, 2026-12-25).
- AAC-LC holds `aacdec` only while it opens, for a look at what the stream really carries.
- RAM boots and the SGOLD shell image link all of them; the 8 MiB S66 RAM image has no Vorbis and no
  FLAC.

## Formats and containers

| Format | Backend | Containers and variants |
|---|---|---|
| MP3 | Helix, pvmp3 (`dec_mp3.c`) | MPEG-1/2/2.5 layer III; ID3v2 (also several, and appended), ID3v1, APEv2 skipped; Xing/Info, LAME, VBRI header frames |
| AAC | Helix LC, PV aacdec (`dec_aac.c`, `mp4.c`) | ADTS (several raw blocks per frame), ADIF (one SCE or CPE), MP4/M4A (own demuxer); AAC-LC, HE-AAC v1 (SBR), HE-AAC v2 (PS, phone build only) |
| AMR-NB, AMR-WB | opencore-amr (`dec_amr.c`) | `.amr`/`.awb` storage format, all modes, SID/NO_DATA, bad-frame flag |
| Vorbis | Tremor lowmem (`dec_vorbis.c`) | Ogg, chained files (until a link changes rate or channels) |
| FLAC | dr_flac (`dec_flac.c`) | native FLAC, 8-24 bit (to 16), with or without SEEKTABLE, leading ID3v2 |
| WAV | own (`dec_wav.c`) | RIFF PCM 8/16/24/32-bit, WAVE_FORMAT_EXTENSIBLE, IMA ADPCM (Microsoft layout), A-law, µ-law |

A stream below 4 kHz is refused in every format (`registry.c`).

**MP3.** Frames are synced by requiring the next header to match (64 KiB search). Gapless like
FFmpeg: with a LAME/Lavf/Lavc tag the encoder delay plus the decoder's 529 samples and the padding
are cut, and the header frame itself is never played. A damaged frame decodes as silence of its
length. Each decoder is fed exactly one frame at a time.

**MP4.** `mp4.c` walks at most 4096 atoms, 8 deep, and takes the first `soun` track that has its
sample tables: `stsd` (`mp4a` with `esds` object type 0x40 or 0x66-0x68; QuickTime v1/v2 sample
entries and `wave`), `stts`, `stsc`, `stsz`, `stco` or `co64`, `mdhd`, `mvhd`, and the first `elst`
entry that isn't empty (of at most 16). The tables are never loaded: a 192-byte window of each is
read as it is walked, so a two-hour file costs no more RAM than a song. The edit list is applied
like FFmpeg (priming cut, length from the edit). `moov` before or after `mdat` both work. An edit
that starts more than 16 access units in (a file cut without encoding it again) is found through the
sample tables as a seek is: only the pre-roll before it is decoded, so opening such a file takes no
longer than another. An edit that starts past the media refuses the file.
The decoder uses the audio track's `esds` average bitrate when deciding whether AAC can pass
through to a Bluetooth receiver. Artwork, padding and other tracks then have no effect. Without
a declared bitrate it divides the size of the `mdat` payloads by the duration. That estimate
includes any other media tracks. The whole file's rate is the upper bound and the fallback
when media size is unknown.

**ADIF** is the container of the phones' own `.aac` files ([hw/dsp-aac-el71.md](hw/dsp-aac-el71.md)
fact 1): an `ADIF` header with a program config element, then raw data blocks with no framing.
`lib/tags` reads the header (`tags_adif_header()`: rate, channels, the stated bitrate, and the
length from it). `dec_aac.c` builds the AudioSpecificConfig from the first program config
element (one SCE or CPE; more channels are refused) and takes each block as long as PV's decoder
found it (it byte-aligns after each block). Without frame headers a damaged block can't be
skipped by its length: the backend resynchronises on the next offset whose byte is the element
the program config names (id and tag) and from which three blocks in a row decode, each followed
by such a byte; without one within 64 KiB the stream ends. It tries at most 16 offsets for each
damaged block and 256 for a track.

**AAC and SBR.** PV aacdec assumes implicit SBR for LC streams at 24 kHz and below when SBR is
enabled. The backend therefore decodes the first AUs once with SBR on, reads what the decoder
found (output rate doubled, extension object type, PS), and restarts with the right setting.
The same probe precedes Helix and DSP playback, which take single-block AAC-LC with one or two
declared channels; everything else stays on PacketVideo. Mono streams are delivered as mono unless
PS makes them stereo.

### iMelody

Music routes .imy files through the phone tone decoder. The [iMelody specification](https://www.irda.org/standards/pubs/iMelody.pdf)
defines the text commands. The library reads the name in the encodings of any other tag
([mediad.md](mediad.md)). The CLASS1.0 parser in `lib/srt/src/render.c` reads the name, beat,
volume and articulation, then expands notes, rests and non-nested repeats. Commands
for lights and vibration have no effect. The decoder uses the same oscillator as SRT.
Sample counts use the cumulative event boundaries to prevent drift at 44.1 kHz.
An endless repeat stops at the end of a pass after 20 seconds. The parser rejects
streams over 8192 events or ten minutes. Tests use a synthetic tone and silence.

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
to PCM and as direct output), `decioerr` (a card that fails and comes back) and `regtest`.
`test_decoders.py` generates the fixtures with `test/fixtures/audio/gen.sh` into
`build/host/audio-work/` (about 15 s, 16 MB, regenerated when gen.sh changes) and compares:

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
so a fixed-point decoder can't be bit-exact. For HE-AAC the full band isn't comparable: SBR rebuilds
the high band from parameters and noise, and FFmpeg is the outlier there (PV against fdk-aac's
decoder: 33-38 dB; FFmpeg against fdk-aac: 1-15 dB).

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
`co64`, a VBRI header, ADIF made from the ADTS fixtures) come from `variants.py`. Nothing is
downloaded or committed. FFmpeg 8 doesn't encode AAC-LTP, so LTP is not tested.

**HE-AAC fixtures** need an HE-AAC encoder, which no package has (Ubuntu's fdk-aac is built
without SBR and PS). Build fdk-aac's example encoder (host only; it is never linked or shipped) and
point `AACENC_HE` at it; without it the HE-AAC tests are skipped:

```sh
git clone --depth 1 https://github.com/mstorsjo/fdk-aac tmp/src/fdk/src
cmake -S tmp/src/fdk/src -B tmp/src/fdk/build -DBUILD_PROGRAMS=ON -DBUILD_SHARED_LIBS=OFF
cmake --build tmp/src/fdk/build --parallel
export AACENC_HE=$PWD/tmp/src/fdk/build/aac-enc     # then scripts/check.sh host
```

## On the phone's CPU

`test/arm/audio/` builds the software decoders and `pcmdec` for the ARM926EJ-S (ARMv5TE, ARM mode,
newlib with semihosting) with `--gc-sections`; `bench.py` builds it at -O2 and -Os and measures
under qemu-arm user mode. Run `.venv/bin/python test/arm/audio/bench.py` (it generates the
fixtures; add `AACENC_HE` for the HE-AAC rows). Helix is not in these tables.

**Speed is an estimate.** qemu-arm counts the guest instructions executed (from its
`in_asm`/`exec` log, `icount.py`), minus an open-only run. Cycles are not modelled: the MHz
column assumes 1.5 cycles per instruction on the ARM926 (a guess for codec loops with cache
misses and multiplies).

Code size (bytes, from the link map; flash = text + rodata, RAM = data + bss):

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

Memory (heap peak: the decoder's state and buffers, from open, including the probe's temporary
`struct tags`, through decode and three seeks; stack: deepest use measured by painting) and speed:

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

What follows from the tables:

- **The decoders build at -O2.** -Os saves 51 KB of flash but costs AAC 20 %, AMR-WB 32 %
  and Vorbis 17-18 % more instructions, and CPU time at 104 MHz is scarcer than flash.
- **PV aacdec keeps PS** at 136 KB of state per stream (one allocation, with SBR and PS for two
  channels), because HE-AAC v2 is common in downloaded music.
- **The decoding thread has a 16 KB stack:** Tremor uses `alloca` for per-packet work (sizes from
  the stream's setup, bounded by its blocksizes); 8 KB is the most seen.

## In the firmware build

The firmware ([development.md](development.md), "Compiler flags and layers") compiles the codecs as
ARM, not Thumb, at `-O2 -fwrapv`, in images too, and the registry and backends as FW89 code
(`-Werror`, layer `services`). `-fwrapv` is needed because the codecs' fixed-point code relies on
signed overflow wrapping.

pvmp3 and PV aacdec are C++ sources and the only C++ in the image (vendored code only; FW89's own
code is C17). They are compiled with `-fno-exceptions -fno-rtti -fno-threadsafe-statics`, the image
links as C, and the link map has no libstdc++ or libsupc++ members.

The decoders allocate their state from the heap at open; static RAM is 144 bytes (registry table and
dr_flac).

## FLAC on the DSP

`flac-dsp` (`src/dec_flac_dsp.c`) decodes FLAC on the TeakLite, bit-exact with dr_flac. It runs on
the EL71 and E71. The S75, S68 and C81 keep dr_flac: the frame window and predictor history need XRAM
whose availability during modem activity is unverified there.

**What runs where.** The backend, on the ARM:
- reads STREAMINFO and finds each frame: the sync code, the header's CRC-8, and the next header
  together with this frame's CRC-16;
- seeks by bisection over the headers' sample numbers;
- hands each frame to a frame decoder behind `struct dec_flac_dsp_ops`; on the phone
  `services/audiod/src/out_dsp.c` plugs in `dsp_flac_decode()` from `platform/dsp/flac.c`.

The driver then sends commands on pipe 1 (`DSP_PIPE_CONFIG`), which no interrupt uses:
- WRITE_DSP puts the frame's first words into a window at D:1C00, staged through shared RAM. The
  free XRAM can't hold a whole 19,192-byte frame.
- FLAC_FRAME (53) sets the frame up.
- FLAC_RUN (54) decodes up to 64 samples per command, plus a subframe's warm-up samples, into shared
  RAM. The ARM sends the next compressed words only once fewer than 0x1E0 are unread, and only then
  does the DSP move the unread words to the window's start: the move is part of the command, and a
  command's DSP time holds off the stock player's interrupts
  ([hw/dsp-boot.md](hw/dsp-boot.md) fact 16).

**Grouping.** Each FLAC_RUN raises the DSP-to-ARM line 2 at its end (TOMCU2, bit 2 of D:DE10), and
the thread sleeps on a semaphore. The interrupt handler can send the next command without waking the
thread, up to eight commands per group; each still returns through the stock dispatcher. It stops on
a frame boundary, an error, a missing acknowledgement, a modem claim, an input refill or an output
drain.
- Bit 0 of the third parameter marks the frame end in the input window. Bit 1 requests a
  continuation with no new input, which keeps the output pointer. The reply counts all PCM frames
  since the first command of the group.
- Both processors limit the continuation offset to 288 words in the 480-word buffer, leaving space
  for a full stereo slice including 32 warm-up samples per channel. The ARM checks the count against
  both the buffer and the remaining frames in the block before copying.

**Why 64 samples** (`SLICE`). A command blocks the stock player's interrupt, and longer ones make it
replay stale halves of its 1 ms ring on the headset's 32 kHz graph: with 128 samples in 23 of 24
plays, with 64 in none of 96, emulated. With 384 the stock output dropped and repeated samples
whenever the DSP decoded. The DSP code itself takes up to `BUDGET_MAX` = 128. 64 costs about 40 %
more time in the DSP path than 128; 32 kHz stereo still decodes about 8× faster than real time.

**Where the PCM goes.**
- *Direct output*, for seekable files at an output rate: audiod queues one compressed frame at a
  time, and the DSP appends the decoded groups to the PCM FIFO of
  [direct output](mp3-dsp.md#direct-output), also after a seek into a frame. The input window then
  ends before D:2400. Local output and matching-rate Bluetooth SBC take this path. `fw89 dsp-info`
  counts the direct frames. The phone's own outputs take it only with
  `audio.dsp_decoders` 2 or 4; otherwise dr_flac decodes there.
- *Readback* otherwise: the PCM comes back to the ARM and goes through audiod's pipeline.

**Limits and fallbacks:**
- Supported: up to 2 channels, 4-16 bits, blocks up to 4608 samples, frames up to 19,192 bytes;
  every channel assignment, fixed predictors, LPC up to order 32, Rice and escaped partitions,
  wasted bits. The backend refuses other streams at open, and dr_flac decodes them.
- A frame the DSP refuses or finds broken is decoded with dr_flac over a one-frame stream, so the
  output stays dr_flac's bit for bit.
- Any other DSP error turns the DSP decoder off until the next DSP boot.

**Beside the GSM layer 1**, which is on the same DSP whenever the radio is on:
- *Pipes:* each pipe's command words have one owner at a time, a thread or the frame interrupt (the
  slot in `platform/dsp/manager.c`, rules in `platform/include/platform/dsp.h`).
- *Shared RAM:* 0x380-0x55F ends below layer 1's PDCH timeslot words (0x56A-0x56D) and its AFC word
  (0x57A) ([hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) facts 18, 23). The packet channel's records lie
  inside ([hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 28), so layer 1 claims the words
  (`dsp_staging_claim()`, `platform/gsm-l1/l1_pdch.c`) from before it writes them until the DSP has
  taken its BB_OFF, and starts at a later block while a FLAC command is still running. FLAC sends no
  command that uses them meanwhile and leaves the frame to dr_flac.
- *XRAM:* a traffic channel writes into FLAC's ranges (fact 26). Layer 1 claims the XRAM
  (`dsp_xram_claim()`, `platform/gsm-l1/l1_tch.c`) from before its TCH_26 until the channel ends;
  `dsp_flac_decode()` refuses frames meanwhile, and a frame during which a claim came is refused
  after the fact. So no DSP output reaches audiod while a call can touch the XRAM. FLAC keeps
  nothing in XRAM from one frame to the next.

**Resources**

| Resource | Used | Of |
|---|---|---|
| P-RAM | P:1A5E-1E2D, 976 words | the codec overlay, shared with MP3's and AAC's job programs |
| Routes | IDs 53 and 54 (P:1FE4-1FE7) | 53-66 |
| XRAM | first channel D:0A00-1BFF, frame window 1C00-2A5F, variables and tables 3800-38FF, LPC coefficients and history 3840-3A7F | free with layer 1 camped ([hw/dsp-memory-map.md](hw/dsp-memory-map.md) facts 24, 25); not during a call (fact 26) |
| Shared RAM | 0x380-0x55F, 480 words for a group of PCM slices or input staging | see above |
| DSP interrupt line | 2 (TOMCU2) | |

`dsp/flac/gen.py` assembles `dsp/flac/flac.asm` into `platform/dsp/dsp_flac_code.h`; the driver
loads it with WRITE_PROG, routes last ([dsp-toolchain.md](dsp-toolchain.md)).

**DSP load.** Teakra's interpreter counts instructions, not TeakLite cycles. At 138.67 MHz
([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md) fact 29) and one instruction per cycle:

| Stream | Instructions per channel sample | DSP |
|---|---:|---:|
| `flac -8`, 44.1 kHz stereo | 102 | 6.5 % |
| LPC order 32, 48 kHz stereo (the worst) | 145 | 10.0 % |
| other fixtures | 51-107 | |

CD stereo spends its 102 on LPC prediction (32), Rice decoding (27), the residual loop (20), output
and stereo decorrelation (19) and the rest (4).

**Time and ARM load** (emulator; hardware timing is not measured). `fw89 decode --time`, EL71 debug,
memory timing on, GSM off:

| Stereo input | flac-dsp, elapsed | dr_flac |
|---|---:|---:|
| 997 Hz tone, 44.1 kHz, 8 s | 1.84 s (3.71 s without grouping) | 0.55 s |
| Pink noise, 48 kHz, 3 s | 0.83 s (1.58 s without grouping) | 0.24 s |

The elapsed time is mostly the thread asleep. Counted in ARM instructions (qemu-arm), the decoding
work falls from 7.63 M to 2.24 M per second of CD audio (framing and CRC 1.1, buffers 1.0).
Instruction-clocked in the emulator, the ARM spent 232 ms instead of 340 ms outside the DSP's runs
per 5 s of CD audio, without grouping. The backend's source is built at -O2 on the ARM, like the
codecs: its CRC-16 and frame search replace dr_flac's work.

**Tests:**
- `test/host/audio` runs the backend with `flacmodel.c`, a C model of the DSP code (`pcmdec -D`),
  against dr_flac on every FLAC fixture: with and without refused frames, with seeks and with
  damaged input.
- ctest `dsp.flac_code_check` fails when `dsp_flac_code.h` is older than `flac.asm` (skipped
  without the Teakra tools).
- `test/emu/flac_dsp_test.py` (`scripts/check.sh`, EL71) checks every fixture's `fw89 decode` hash
  with flac-dsp, dr_flac and the registry's choice against `test/fixtures/audio/flac_pcm.py` on the
  host; a sine's playback and its capture; `tone` and `audio vol`; and `audio.dsp_decoders = 0`.
  The sine starts and ends with 0.25 s of silence: the capture holds only what the DSP plays, and
  back-to-back plays would otherwise join into one tone with a gap.

**Debug commands:**
- `fw89 decode FILE [--backend NAME] [--time]` prints `PCM <frames> <sha256>`, plus the wall
  time and the DSP counters. A slice sometimes shows about 70 ms: the command thread has the UI's
  priority, and NuttX is FIFO without time slices here (`CONFIG_RR_INTERVAL=0`), so a UI redraw that
  starts while the thread sleeps runs to its end first. audiod's decoding thread doesn't see this.
- `fw89 dsp-info [flac-reset]` prints the DSP decoder's counters: frames, refused, slices (single
  commands), samples, busy and run time, longest wait for a group (`max_slice_us`).
- `fw89 dsp-mem flac-code` reads back the loaded program.

## AAC on the DSP

AAC-LC runs as [DSP jobs](aac-dsp.md) after Helix's Huffman decoding. The stock firmware has no AAC
decoder on the DSP either: it decodes on the ARM with a PacketVideo decoder
([hw/dsp-aac-el71.md](hw/dsp-aac-el71.md)).

Where PV aacdec spends the ARM's time shows what the DSP can take (ARM926 build under qemu-arm,
AAC-LC at 128 kbit/s, 44.1 kHz stereo, 14.3 M instructions per second of audio):

| Part | Share |
|---|---:|
| Filterbank: IMDCT, pre/post rotation, windowing and overlap | about 65 % |
| Noiseless decoding and inverse quantisation | about 24 % |
| Stereo and PNS | about 3 % |
| Copies | about 7 % |

Offloading single filterbank operations doesn't pay: moving the scratch buffers between the
processors after each one costs more than it saves. That is why the job takes everything after
Huffman decoding.

## Vendored code

Each decoder is under `third_party/codecs/<name>/` with its LICENSE and a PROVENANCE file
(upstream, revision, what was imported, local changes); `third_party/codecs/CMakeLists.txt`
builds them. Helix is a submodule, `third_party/codec-helix`; the changes to it that aren't upstream
yet are in `services/audiod/decoder/patches/`, which the build applies to a copy. In the host tests
UBSan checks everything except signed wrapping, left shifts of negative values (GCC defines them)
and, in PV aacdec only, shift counts of 32 and more (its SBR code relies on ARM's result for them;
HE-AAC is also checked on the ARM build). Local fixes to the vendored codecs, all found by these
tests and marked `FW89:` in the sources:

- **pvmp3:** region boundaries of damaged side info clamped to the band table (read out of bounds).
- **PV aacdec:** guard entries around the window tables (pipelined loops read one past either
  end); TNS bottom band clamped at 0 as the standard says (segfault); pulse data past the last
  band or coefficient ignored (read and write out of bounds); escape values and pulses limited
  to 8191 and the inverse quantiser's table indices masked (reads far past the table); SBR
  frames with too many envelopes or a bad border pointer, and SBR headers without bands,
  rejected (stack and table indices out of bounds); the SBR CRC length clamped (it read far past
  its buffer). PV aacdec was replaced by FDK in Android 4.1, so it never got Android's later
  security fixes, and nearly every batch of fuzzing seeds found something in it: longer,
  coverage-guided fuzzing is worthwhile before a release.
- **opencore-amr:** the AMR-NB wrapper's encoder includes are guarded (the encoder isn't
  imported); AMR-WB's `voice_factor` caps shift counts at 15 (undefined shifts on damaged frames).
- **Tremor:** a chained file's first link was decoded with the last link's setup (open left the
  last link's headers loaded); empty packets are rejected instead of dereferenced.
