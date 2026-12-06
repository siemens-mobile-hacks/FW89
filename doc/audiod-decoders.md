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
  tries the format's backends from the highest rank down. A backend that returns
  `DEC_ERR_FORMAT`, `DEC_ERR_UNSUPPORTED` or `DEC_ERR_CORRUPT` hands the stream to the next one;
  `DEC_ERR_IO` and `DEC_ERR_NOMEM` end the attempt. So the DSP's AMR-NB decoder (mask ROM, D22)
  registers at DSP rank and opencore-amr stays the fallback; AMR-WB has only opencore.
  `test/host/audio/regtest.c` checks this with fake DSP backends.
- **Registration** is not thread-safe: audiod registers at start-up (`dec_register_arm()`, then
  the DSP manager's backends) before opening anything. At most 16 backends.
- **Probing** (`dec_probe`) is `tags_read()` (T5.3's code, [mediad.md](mediad.md)): format,
  stream info, and `audio_start`/`audio_end` (the stream without leading and trailing tags). The
  file name's extension only decides when the content doesn't (`.mp3`, `.aac`, `.m4a/.m4b/.mp4`,
  `.flac`, `.ogg/.oga`, `.wav`, `.amr`, `.awb`).
- **Readers** (`struct dec_reader`: read, seek, size) over a file descriptor or a buffer. Every
  backend reads through a small buffer of its own (`struct dec_in`, 4-8 KiB), never more than it
  needs: seeking in a 100 MB file reads only the frames it has to.
- **Output:** interleaved signed 16-bit PCM in native byte order, mono or stereo, at the
  stream's own rate: what the DSP PCM path takes ([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md)).
  Resampling to 32/44.1/48 kHz is T5.2's (D22). More than two channels is refused.
  `dec_get_info()` gives channels, rate, duration, average bitrate, `seekable`, and the exact
  frame count where the container states it.

## Formats and containers

| Format | Backend | Containers and variants |
|---|---|---|
| MP3 | pvmp3 (`dec_mp3.c`) | MPEG-1/2/2.5 layer III; ID3v2 (also several, and appended), ID3v1, APEv2 skipped; Xing/Info, LAME, VBRI header frames |
| AAC | PV aacdec (`dec_aac.c`, `mp4.c`) | ADTS (several raw blocks per frame), MP4/M4A (own demuxer); AAC-LC, HE-AAC v1 (SBR), HE-AAC v2 (PS, phone build only) |
| AMR-NB, AMR-WB | opencore-amr (`dec_amr.c`) | `.amr`/`.awb` storage format, all modes, SID/NO_DATA, bad-frame flag |
| Vorbis | Tremor lowmem (`dec_vorbis.c`) | Ogg, chained files (until a link changes rate or channels) |
| FLAC | dr_flac (`dec_flac.c`) | native FLAC, 8-24 bit (to 16), with or without SEEKTABLE, leading ID3v2 |
| WAV | own (`dec_wav.c`) | RIFF PCM 8/16/24/32-bit, WAVE_FORMAT_EXTENSIBLE, IMA ADPCM (Microsoft layout), A-law, µ-law |

**MP3.** Frames are synced by requiring the next header to match (64 KiB search). Gapless like
FFmpeg: with a LAME/Lavf/Lavc tag the encoder delay plus pvmp3's 529 samples and the padding
are cut, and the header frame itself is never played. A damaged frame decodes as silence of its
length. pvmp3 is fed exactly one frame at a time.

**MP4.** `mp4.c` walks at most 4096 atoms, 8 deep, and takes the first `soun` track that has its
sample tables: `stsd` (`mp4a` with `esds` object type 0x40 or 0x66-0x68; QuickTime v1/v2 sample
entries and `wave`), `stts`, `stsc`, `stsz`, `stco` or `co64`, `mdhd`, `mvhd`, and the first
`elst` entry. The tables are never loaded: a 192-byte window of each is read as it is walked, so a
two-hour file costs no more RAM than a song. The edit list is applied like FFmpeg (priming cut,
length from the edit). `moov` before or after `mdat` both work.

**AAC and SBR.** PV aacdec assumes implicit SBR for LC streams at 24 kHz and below when SBR is
enabled. The backend therefore decodes the first AUs once with SBR on, reads what the decoder
found (output rate doubled, extension object type, PS), and restarts with the right setting.
Mono streams are delivered as mono unless PS makes them stereo.

## Seeking

| Format | How | Accuracy (tests) |
|---|---|---|
| WAV, FLAC, Vorbis, M4A | sample-exact from the container (block, SEEKTABLE or bisection, granule, sample tables) | bit-exact with the continuous decode |
| MP3 | frame index (128 entries, grows as frames are seen) or a forward scan up to 1 MiB, then 7 frames of pre-roll for the bit reservoir | bit-exact |
| MP3, beyond the scan | CBR: computed; VBR: Xing table of contents; else byte rate | measured 130-160 ms off in a 120 s file; tested within 500 ms, then bit-exact |
| ADTS | as MP3; beyond the scan, the average AU size seen by the scan | measured ≤ 50 ms off; tested within 500 ms |
| AAC with SBR | 8 AUs of pre-roll: PV's SBR envelopes take that long to reach their level | core band ≥ 35 dB, SBR band energy within 2 dB (SBR noise is not reproducible) |
| AMR | header scan, then 16 frames of pre-roll with a fresh decoder | position exact; AMR-NB ≥ 15-20 dB against the continuous decode, AMR-WB position only (its high band is seeded noise) |

Every seek re-initialises the codec, so what follows a seek does not depend on what was played
before. A seek past the end lands at the end (at most one frame is left to play).

## Tests

`test/host/audio/` (ctest `audio.decoders`, in `scripts/check.sh` tier "host"): the registry,
the readers and every decoder built with AddressSanitizer and UBSan, driven by `pcmdec` (decode,
play/seek scripts, JSON out, heap peak via `--wrap=malloc`), `decfuzz` (seven kinds of damage,
decode plus random seeks, leak check) and `regtest`. `test_decoders.py` generates the fixtures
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
`co64`, a VBRI header) come from `variants.py`. Nothing is downloaded or committed.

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
Nothing calls the decoders yet, so release images leave them out (`--gc-sections`); debug images
keep them through `-Wl,--undefined=dec_register_arm`. Sizes on 2026-12-06 (EL71; S75 is within
100 bytes):

| Image | without decoders | with decoders | difference |
|---|---:|---:|---:|
| release (`-Os` userland) | 87,112 | 557,328 (forced in for the measurement) | +470,216 |
| debug (`-Og` userland) | 98,284 (reference removed for the measurement) | 573,812 | +475,528 |

Static RAM grows by 144 bytes (registry table and dr_flac). Per library in the release image
(from the map): pvaac 144,646, Tremor 87,844, AMR-NB 60,276, AMR-WB 59,863, dr_flac 53,547,
pvmp3 39,410, registry and backends about 20 KB. The decoders allocate their state from the
heap at open (table in "On the phone's CPU").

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
