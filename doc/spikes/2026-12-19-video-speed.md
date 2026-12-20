# Video playback cost on EL71 and S75

## Method

Eight seconds of the same moving crop of a noisy test pattern, 25 fps, 4:3,
mono 32 kHz AAC at 48 kbit/s, Matroska, one video thread. The smaller
inputs are scaled from the same crop before encoding. Quality parameters
differ by codec, so file sizes describe these encodes only. The two phones
play the same files. This measures sustained playback at normal speed.

Debug images and packages from 5d173a36, benchmark at 3383e782 (same
player, FFmpeg and display sources). Use `test/emu/video_bench.py` with
memory timing enabled, normal portrait view, EL71 headset, S75 speaker.
The default view is 240 × 180 on EL71 and 132 × 99 on S75. The benchmark
plays from the emulated SD card, waits for the first picture, resets CPU
and graphics counters and reads them after the end summary.

Each cell gives **UI presentations / CPU busy %** for one play. The UI
count includes copied and direct pictures and excludes decoded frames
that never reached the UI. The 25 fps target is 200. A few frames can be
lost to startup, UI timing or the end of playback. The CPU window is
slightly different from the frame window. A low busy fraction with few
presentations can mean the player is waiting for the next keyframe. Small
differences need repeated runs. These are emulator measurements. The
physical ARM can be much slower (see [video benchmarks](../video.md#benchmark-set-2026-12-17)).

## Same content at two input sizes

| Video | KiB at 320 / 160 wide | EL71 320 × 240 | EL71 160 × 120 | S75 320 × 240 | S75 160 × 120 |
|---|---:|---:|---:|---:|---:|
| Microsoft Video 1, RGB555 | 1595 / 786 | 197 / 61 | 197 / 57 | 196 / 56 | 198 / 53 |
| MPEG-4 Part 2 | 817 / 302 | 194 / 86 | 190 / 57 | 180 / 97 | 196 / 67 |
| H.263+ | 926 / 366 | 199 / 82 | 191 / 62 | 176 / 93 | 197 / 72 |
| Motion JPEG | 1083 / 489 | 193 / 89 | 191 / 56 | 178 / 97 | 197 / 67 |
| MPEG-2 | 1027 / 409 | 116 / 92 | 192 / 67 | 76 / 94 | 197 / 74 |
| VP8 | 304 / 219 | 116 / 99 | 189 / 87 | 82 / 98 | 181 / 91 |
| H.264 Baseline | 348 / 161 | 30 / 78 | 169 / 94 | 31 / 82 | 162 / 92 |
| H.264 Baseline, fastdecode | 356 / 161 | 26 / 77 | 191 / 89 | 28 / 77 | 170 / 95 |
| HEVC, no B-frames | 309 / 145 | 1 / 89 | 27 / 80 | 0 / 86 | 29 / 81 |

For material that can be converted, MPEG-4 Part 2 at 160 × 120 is a good
starting point on both boards. It took about 38 KiB/s including sound.
Microsoft Video 1 at 320 × 240 used about 199 KiB/s but kept almost every
picture with lower CPU use than other 320 × 240 encodes. Its 4 × 4 blocks
have a limited palette. See the [conversion examples](../video.md#native-25-fps-on-el71).
VP8 and H.264 benefit substantially from smaller sources. HEVC is still
too slow at 160 × 120 on this material.

## Half-size decoding of existing files

The ordinary [engine](../../services/video/src/engine.c) halves each
dimension only if the result still covers the display's longer side.
For a 320 × 240 file the candidate width is 160, below both 320 and 176.
Changing the display size alone leaves the decoder doing all the work.

The original experiment inserted the following in the stream open path
at 3383e782 after the declaration of `lowres` and before its existing loop.
With the updated player use the benchmark's `--smooth` flag instead.

```c
if (vp->width == 320 && vp->height == 240 && vcodec->max_lowres > 0)
	lowres = 1;
```

This uses FFmpeg's reduced-resolution decoding before memory estimation
and decoder setup. It keeps the compressed file, audio and display area
unchanged. A 160 × 120 reconstruction loses detail and uses different
motion compensation. It still pays for parsing the original stream and
reading every packet. H.264, HEVC, VP8 and Microsoft Video 1 have no
such decoder mode here. The test used a scratch copy of the engine and
relinked the video package. Before changing the source, the rebuilt
engine ELF and every package entry matched the originals byte for byte.

The first comparison uses the 320-wide rows above as controls. The second
plays both variants in the same order on fresh boots, starting with MPEG-2.
Each cell contains the two plays in order, again UI count / CPU busy %.

| Video | EL71 ordinary | EL71 half | S75 ordinary | S75 half |
|---|---:|---:|---:|---:|
| MPEG-2 | 116 / 92, 68 / 96 | 197 / 83, 192 / 96 | 76 / 94, 50 / 99 | 171 / 94, 141 / 98 |
| Motion JPEG | 193 / 89, 195 / 80 | 196 / 75, 198 / 74 | 178 / 97, 186 / 90 | 195 / 84, 196 / 86 |
| H.263+ | 199 / 82, 194 / 83 | 195 / 72, 197 / 72 | 176 / 93, 173 / 94 | 197 / 81, 197 / 82 |
| MPEG-4 Part 2 | 194 / 86, 197 / 76 | 194 / 76, 198 / 68 | 180 / 97, 197 / 91 | 195 / 88, 198 / 79 |

MPEG-2 is the strongest candidate for an **opt-in smoother playback mode**.
Both trials more than doubled the S75 presentation count. MPEG-4, H.263+
and Motion JPEG mainly save CPU time when already close to 25 fps. Keep
full quality as the default. Changing decoder resolution midstream requires
reinitializing reference pictures. The player now reopens the file at a
keyframe when the mode changes the decode size.

## Direct display at full decoder resolution

The debug switch `fw89 gfx-proto yuv on` lets an unobscured picture go
straight to the panel. Compare the normal build with `--yuv off` on EL71
and `--yuv on` on S75. These runs use the original 320 × 240 files with
the ordinary decoder. EL71 already enables this path. On S75 the most
promising change without sacrificing picture detail is to validate the
panel path on hardware ([step 6](S-display-path.md)) before enabling it by
default. Check colours, overlays and restoration of normal UI colours.

| Video | EL71 copied | EL71 direct | S75 copied | S75 direct |
|---|---:|---:|---:|---:|
| MPEG-4 Part 2 | 68 / 99 | 194 / 86 | 180 / 97 | 196 / 89 |
| H.263+ | 76 / 90 | 199 / 82 | 176 / 93 | 197 / 83 |
| Motion JPEG | 115 / 94 | 193 / 89 | 178 / 97 | 195 / 81 |
| MPEG-2 | 29 / 94 | 116 / 92 | 76 / 94 | 120 / 90 |
| VP8 | 56 / 94 | 116 / 99 | 82 / 98 | 131 / 93 |
| H.264 Baseline | 22 / 69 | 30 / 78 | 31 / 82 | 31 / 80 |

## H.264 Baseline

At 320 × 240 more frequent restarts help but cost space. Dropping to 15 fps
alone still leaves most of the pictures unseen. With the smaller picture
at 15 fps both boards delivered 119 of 120. For unchanged files see the
motion compensation and entropy results below. The player sets `AV_CODEC_FLAG2_FAST` and
discards non-reference pictures and skips loop filtering when late.
Skipping arbitrary reference pictures would break later predictions.

| Source, frames between keys | KiB | EL71 | S75 |
|---|---:|---:|---:|
| 320 × 240, 25 fps, 25 | 348 | 30 / 78 | 31 / 82 |
| 320 × 240, 25 fps, 5 | 500 | 57 / 89 | 48 / 82 |
| 320 × 240, 25 fps, 2 | 751 | 52 / 75 | 52 / 75 |
| 320 × 240, 15 fps, 15 | 324 | 33 / 94 | 36 / 90 |
| 160 × 120, 15 fps, 15 | 137 | 119 / 80 | 119 / 84 |

For these additional runs use the benchmark's avc recipe with the indicated
`-g` and frame rate. Keep the source at 25 fps and append `fps={rate}`
to the filter chain to keep the motion the same.

## Implementation and second round

The [player controls and conversion presets](../video.md#faster-playback)
let users choose between smaller inputs and reduced decoding. To repeat
the player tests, pass `--smooth` on EL71 and `--smooth --direct` on S75 to
the benchmark using the commands below. Use `video_test.py --only modes`
on each board to check a paused seek, rotation, a resolution change, direct
VUY transfers and return to the default selections.

The final debug builds produced the following **UI presentations / UI fps**
in one eight-second run per clip. Each source has 200 frames. The first
four rows use half-size decoding. S75 also uses the experimental direct
display path, so the combined results do not isolate the display savings.

| Clip | EL71 | S75 |
|---|---:|---:|
| MPEG-2 320 × 240 | 191 / 24.30 | 194 / 23.89 |
| MPEG-4 Part 2 320 × 240 | 197 / 24.87 | 197 / 24.29 |
| MJPEG 320 × 240 | 196 / 24.78 | 197 / 24.23 |
| H.263+ 320 × 240 | 197 / 24.94 | 198 / 24.35 |
| Microsoft Video 1 320 × 240 | 195 / 24.68 | 198 / 24.41 |
| H.264 Baseline 320 × 240 | 26 / 3.30 | 27 / 3.33 |
| VP8 320 × 240 | 171 / 21.59 | 171 / 21.03 |
| VP8 160 × 120 | 189 / 23.89 | 193 / 23.83 |

All 16 plays ended with zero reported DSP PCM underruns. The 440 Hz tone
had no missing 20 ms windows between onset and fade in the captured audio.
This test does not establish lip sync on physical hardware.

**H.264.** Compile the ARM CAVLC, CABAC and quarter-pixel interpolation
objects at `-O2`. In a standalone ARM926 QEMU run, a single decoder thread
with the fast flag consumed the following guest instructions for the first
12 packets including setup and drain. The clips used the 320 × 240 avc
recipe in the benchmark with the indicated profiles. Visible YUV checksums agreed
over 50 pictures per profile. The linked test executable gained 20,416
bytes of text. The full player still drops most pictures at this size.

| Profile | Original | Updated | Reduction |
|---|---:|---:|---:|
| Baseline | 46,782,467 | 45,023,766 | 3.8% |
| Main | 51,308,192 | 50,017,835 | 2.5% |
| High | 51,955,797 | 50,402,533 | 3.0% |

**Microsoft Video 1.** For aligned upright RGB555 scaling, combine two
mapped pixels per store and copy the previous output row when the source
row repeats. An ARM926 test including startup and map creation fell from
904,249 instructions to 718,972 for 320 × 240 to 240 × 180 and from
419,953 to 363,727 for 320 × 240 to 132 × 99. Doubling 160 × 120 to
320 × 240 fell from 1,425,695 to 747,646. These counts measure a single
scaling operation with fixed overhead. The host test compares the output
with scalar sampling including destination padding.

**VP8.** Copying roughly 94 KiB of code for multiple codecs to SDRAM
gave mixed results. The SGOLD2 FFmpeg package now puts only
`vp8_decode_mb_row_no_filter` and `vp8_decode_block_coeffs_internal`
there. This costs 30,692 bytes while the library is open for any codec.
In paired runs with default display settings the 320 × 240 UI count rose
from 136 to 149 on EL71 and 87 to 94 on S75. At 160 × 120 the changes
were small and went in opposite directions (190 to 193 and 185 to 183).
Keep these figures as single-run observations given the variation above.

## Reproduction

All 80 original plays ended normally with zero reported DSP PCM underruns. The
22 files had identical extracted AAC bytes. Using `video_test.tone_windows`
at 440 Hz with 20 ms windows, splitting clips at four or more consecutive
quiet windows, all 16 half-size plays had continuous tone between onset
and fade. EL71 spans were about 8 s and S75 about 6.7 s with its speaker
fade. Six other plays had one or two below-threshold windows. These tests
do not establish lip sync or audible quality.

Use the debug builds with DSP audio, host FFmpeg 8.0.1 and emulator
902ba35e62. Use `--speed-set` in
[video_bench.py](../../test/emu/video_bench.py) for all 18 matched clips.
The first table used the following groups, with 320 then 160 for each encoder.

- mp4v, h263p, avc, fast
- mjpeg, msv1, mp2v
- vp8, hevc

Set the corresponding `FW89_FULLFLASH_*` variable and use a fresh instance
name for each run. The following commands show the recipes and reproduce
the final eight-clip runs after building both debug images.

```sh
python3 test/emu/video_bench.py --board el71 --speed-set --list
clips=mp2v320.mkv,mp4v320.mkv,mjpeg320.mkv,h263p320.mkv,msv1320.mkv,avc320.mkv,vp8320.mkv,vp8160.mkv
python3 test/emu/video_bench.py --board el71 --name speed-el71 --no-build --smooth --clips "$clips"
python3 test/emu/video_bench.py --board s75 --name speed-s75 --no-build --smooth --direct --clips "$clips"
```
