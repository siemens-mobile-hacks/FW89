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

## Third round

For the owner's estimate of a phone ARM 3–4 times slower, use 25–33% busy
CPU as a screening target. This is a rough budget. The counter includes
background work, and the DSP, panel and card have their own timings. Frame
counts in the emulator alone cannot predict a handset's playback rate.

**Per-frame work.** The ARM926 loop for direct 4:2:0 pictures loads each
chroma pair once per 2 × 2 square and stores a row of two or three words at
a time. At 3:2 it repeats the right column and bottom row. The RGB555 path
for Microsoft Video 1 uses the fixed sampling patterns at 3:2 and 3:4 to
read and write pixel pairs without looking up horizontal coordinates.
Odd input strides can alternate aligned and unaligned rows. Unaligned rows
keep the mapped path.

| Conversion and size | ARM instructions before | After | Change |
|---|---:|---:|---:|
| VUY 160 × 120 → 160 × 120 | 92,728 | 74,229 | −20% |
| VUY 160 × 120 → 240 × 180 | 141,195 | 88,611 | −37% |
| RGB555 320 × 240 → 240 × 180 | 457,614 | 236,218 | −48% |
| RGB555 160 × 120 → 240 × 180 | 328,014 | 189,658 | −42% |
| RGB555 160 × 120 → 132 × 99 | 139,444 | 140,141 | +0.5% |

These are scaler instructions only. Use the current ARM test driver with
`scale.c` and `scale_armv5te.S` from eec6b7e6 and then from this round.
Build as for `video_arm_vscale` and compare the counts for three frames
minus one frame, divided by two. This removes startup and map creation.
Change `vuy 160 240` to the format and source and destination widths of
interest, keeping the frame count between the format and widths.

```sh
for n in 1 3
do
  qemu-arm -cpu arm926 -d in_asm,exec,nochain -D "tmp/scale-$n.trace" \
    build/host/video/test_vscale.elf bench vuy "$n" 160 240
  python3 test/arm/audio/icount.py "tmp/scale-$n.trace"
done
```

**Compact view.** The player can now keep smaller clips close to their
decoded size. This also works on codecs without a reduced-resolution
decoder. On EL71, 128 × 96 Microsoft Video 1 at 12 fps with 16 kHz PCM
took 3,151 µs per conversion and 12,545 µs per direct transfer at fitted
size. At 128 × 96 the same averages were 1,205 µs and 3,705 µs. The
whole-phone busy fraction moved only from 34% to 33%. At that size and
frame rate a silent control used 21% on each board. The audio tests gave
no consistent advantage to lowering AAC to 8 kHz or using PCM. Keep
32 kHz mono AAC and the original display defaults.

**Phone preset.** The converter's `--preset phone` produces Microsoft
Video 1 with a 128-pixel long side at 10 fps. A 4:3 source becomes 128 × 96.
In compact view at up to 12 fps the player polls every 40 ms while playing
without the technical overlay. In the six-clip test busy CPU stayed level
or fell by up to four percentage points on each clip. The new build showed
at least as many pictures in each comparison. These are single runs.

Each cell below gives UI pictures / busy CPU. The 12 fps source has 96
frames, 10 fps has 80 and 8 fps has 64. The first 128 × 96 clip was played
immediately after boot, and its CPU cost was higher than in the later
comparison. S75 used the experimental direct display for the six-clip set.

| Microsoft Video 1 | EL71 | S75 |
|---|---:|---:|
| 128 × 96 at 12 fps | 94 / 37% | 95 / 38% |
| 128 × 96 at 10 fps | 78 / 29% | 79 / 28% |
| 128 × 96 at 8 fps | 63 / 27% | 63 / 29% |
| 96 × 72 at 10 fps | 79 / 27% | 79 / 26% |
| 96 × 72 at 8 fps | 63 / 28% | 63 / 26% |
| 160 × 120 at 12 fps | 93 / 30% | 95 / 29% |

Repeating the 128 × 96, 10 fps clip after MPEG-4 with default display
settings gave 78 / 28% on EL71 and 79 / 35% on S75. The stricter 25%
target remains unmet. Across the six-clip set and two further runs with
four and five clips per board, all 30 plays finished with zero reported
DSP PCM underruns. The phone clips had continuous tones. The first MPEG-4
clip on EL71 had one or two 20 ms windows below threshold in each of the
two further runs. A physical phone still needs a listening and sync check.

For an end-to-end check, convert the benchmark's `hevc320.mkv` with
`tools/video/convert.py --preset phone`. The host decoder showed all 80
frames with sound. After a warm-up clip, the converted file in compact
view with default display settings reached 9.95 fps at 28% busy on EL71
and 9.79 fps at 35% on S75. These figures include playback of the AAC
track. They measure the converted file. HEVC decoding itself is unchanged.

```sh
python3 test/emu/video_bench.py --board el71 --name phone-el71 --no-build --compact --phone-set
python3 test/emu/video_bench.py --board s75 --name phone-s75 --no-build --compact --direct --phone-set
```

## Fourth round

The S75 player in Compact view now lends an unobscured RGB565 frame to the normal
panel flush. The SDK checks the image bounds, clipping, front screen, animations
and covering elements. It rejects a queued VUY frame on this path. When the UI
needs the picture again, it copies the newest pixels even if the sequence number
did not change. In `video_test.py --only modes`, S75 displayed 83 frames directly
and composed 36 frames with the controls visible. The global YUV switch stayed
off and the RGB test recorded zero VUY frames.

**Native Microsoft Video 1 conversion.** Read eight aligned RGB555 pixel pairs
before expanding green and storing RGB565. The existing loop handles remaining
pairs. Run the third-round instruction test with `rgb555` and equal source and
destination widths against edbc8de9. The host test covers a 20-pixel row, including
the tail, padding and a misaligned destination.

| Native size | ARM instructions before | After | Change |
|---|---:|---:|---:|
| 128 × 96 | 93,551 | 59,855 | −36% |
| 160 × 120 | 145,727 | 92,567 | −36% |
| 320 × 240 | 579,407 | 362,687 | −37% |

These figures cover conversion only. Trials with paired colour stores in the
decoder itself and with skipping runs of unchanged blocks produced mixed results.
The FFmpeg sources stay unchanged.

**S75 codec comparison.** The same compact view and smooth preference on the
previous debug flash (edbc8de9) and this build, in order, without the experimental
display switch. Each cell gives UI presentations / busy CPU. The first four inputs
have 200 pictures each and the last has 80. Small differences are subject to run
variation. H.264 went from 16.55 to 20.00 displayed fps here but still used 93% CPU.

| Source | Previous | Updated |
|---|---:|---:|
| MPEG-4 Part 2 320 × 240 | 185 / 95% | 193 / 88% |
| MJPEG 320 × 240 | 193 / 87% | 196 / 80% |
| VP8 160 × 120 | 194 / 91% | 194 / 86% |
| H.264 Baseline 160 × 120 | 136 / 94% | 162 / 93% |
| Microsoft Video 1 128 × 96 | 79 / 33% | 79 / 29% |

**Converted files.** Convert the same eight-second `hevc320.mkv` with
`tools/video/convert.py`. Play a warm-up clip first, then the outputs twice in
Compact view with default panel settings. For the two 128 × 96 encodes play
AAC, IMA, IMA, AAC in order. The 96 × 72 comparison used its own boot and
warm-up. Both audio formats were mono at 32 kHz. Each cell gives the two
whole-phone busy percentages. The smaller picture and lower rate together
let lite reach the 25% target in these runs. The extra IMA audio bytes make
its file larger than phone with AAC.

| Converter options | Picture | File | EL71 | S75 |
|---|---|---:|---:|---:|
| `--preset phone` | 128 × 96 at 10 fps | 239 KiB | 28%, 28% | 29%, 30% |
| `--preset phone --audio ima` | 128 × 96 at 10 fps | 317 KiB | 27%, 25% | 28%, 27% |
| `--preset lite` | 96 × 72 at 8 fps | 252 KiB | 25%, 25% | 24%, 25% |

The lite runs displayed 62 and 63 out of 64 frames on EL71 and 63 twice on S75.
The converted clips reported zero DSP PCM underruns with continuous 440 Hz
tone in 20 ms windows between onset and fade. The 128 × 96 AAC warm-up clip
used 35–38% CPU. These short runs give no guarantee about cold starts, complex
scenes or sustained playback on a physical phone.

For a direct comparison using the benchmark's synthetic inputs, the updated
`--phone-set` adds two IMA clips to the six AAC clips. To rerun the S75 codec
comparison and a short phone preset comparison, use

```sh
python3 test/emu/video_bench.py --board s75 --name compact-codecs --no-build --compact --smooth \
  --clips mp4v320.mkv,mjpeg320.mkv,vp8160.mkv,avc160.mkv,p128-10.mkv
python3 test/emu/video_bench.py --board el71 --name compact-phone --no-build --compact \
  --clips p128-12.mkv,p128-10.mkv,p128-10-ima.mkv,p96-8-ima.mkv
```

## EL71 at 320 × 240

The EL71 preset keeps the landscape frame at 320 × 240. With Start full screen
enabled, the first view is already 240 × 320, turned counter-clockwise with
no scaling or time overlay. The player checks for frames every 40 ms at up
to 12 fps in full screen with the technical overlay off.

**Rotation cost.** For an exact turn, process a complete 16-column strip
with a fixed loop count and handle any short strip separately. Using the
third-round ARM926 procedure with `bench rgb555 N turn` and `bench vuy N turn`,
subtract the one-frame count from the two-frame count. The same driver was
used with the scaler from 89fa0c53 and the updated scaler.

| 320 × 240 → 240 × 320 | ARM instructions before | After | Change |
|---|---:|---:|---:|
| RGB555 → RGB565 | 729,870 | 471,050 | −35% |
| 4:2:0 → VUY | 473,223 | 439,541 | −7% |

The counts cover rotation and colour conversion only. Full-screen RGB565
also copies 153,600 bytes into the UI frame cache in one pass while the
panel DMA reads the same picture. In matched EL71 10 fps runs with a
manual turn after open, average direct transfer time fell from 21,062 µs
to 15,611 µs. Whole-phone CPU stayed at 34% and UI presentations went
from 75 to 76 out of 80.

**Playback with sound.** Two EL71 debug boots with memory timing enabled,
the eight-second `hevc320.mkv` moving crop converted to Microsoft Video 1
with 32 kHz mono IMA ADPCM, no compact view or decoder reduction. Every UI
presentation used direct RGB. The first run starts cold at 12 fps. The
second plays a warm-up clip first. Times use the player's measured interval,
so UI fps can differ slightly from presentations divided by eight.

| Encoded fps | UI frames / input | UI fps, runs 1 and 2 | Busy CPU, runs 1 and 2 |
|---:|---:|---:|---:|
| 6 | 46, 46 / 48 | 5.94, 5.94 | 28%, 29% |
| 8 | 61, 61 / 64 | 7.83, 7.82 | 32%, 32% |
| 10 | 75, 76 / 80 | 9.59, 9.72 | 34%, 35% |
| 12 | 91, 91 / 96 | 11.61, 11.61 | 42%, 37% |

The 440 Hz tone had no gaps in 20 ms windows between onset and fade, and
the DSP reported zero PCM underruns. At 8 fps the sample is 676 KiB. This
rate fits the rough 3× budget on a warm run. Playing it first on another
boot took 37% CPU for the same 61 presentations. The separate EL71 modes
test converted an eight-second MPEG-4 test pattern with the default preset
and presented all 63 decoded frames through direct RGB. Even 6 fps exceeds
the 25% target for 4×. Test on the phone before assuming any sustained rate.
The 4 × 4 block encoding sacrifices
detail, and card bandwidth depends on motion.

```sh
python3 test/emu/video_bench.py --board el71 --name speed-native --no-build --full --el71-set
python3 test/emu/video_bench.py --board el71 --name speed-repeat --no-build --full \
  --clips p128-10.mkv,el71-8.mkv,el71-10.mkv,el71-6.mkv,el71-12.mkv
```

## Higher quality EL71 playback

Use `tools/video/convert.py --preset el71-hq` for H.263+ at 25 fps and
32 kHz mono AAC. The preset fits 320 × 240 and rotates it to 240 × 320
before encoding. The phone's direct 4:2:0 path can then process adjacent
rows. This keeps the original pixel count. The resulting picture is
sideways in desktop players unless they turn it back.

**Codec selection.** Compare the eight-second `hevc320.mkv` source at
25 fps with each decoded file in landscape orientation. With FFmpeg's
SSIM filter in 4:2:0, the pre-rotated H.263+ encode scored 0.9922, MPEG-4
Part 2 0.9916, Motion JPEG 0.9923 and Microsoft Video 1 0.9893. These are
whole-frame averages on one moving test pattern. They can understate the
visibility of MS Video 1's block edges. Use the same source for every
encode. Set the encoders to quantizer 4, no B-frames and one thread.
H.263+ and MPEG-4 also used rate-distortion macroblock selection, trellis
quantization and SATD motion search. MS Video 1 used the regular 25 fps
recipe. Compare the turned file against the source with

```sh
ffmpeg -i hevc320.mkv -i el71-hq.mkv -filter_complex \
  '[0:v]setpts=N/25/TB[a];[1:v]transpose=clock,format=yuv420p,setpts=N/25/TB[b];[a][b]ssim' \
  -an -f null -
```

In exploratory warm plays with AAC the H.263+ and MPEG-4 files each
reached 197 direct presentations at 24.87 fps, using 82% and 86% CPU
respectively. Motion JPEG reached 195 at 24.65 fps and 87% CPU. Lowering
the H.263+ quantizer to 3 raised SSIM to 0.9941 but cost five dropped
frames in that comparison. Keep 4. Compiling the H.263 block decoder
at `-O2` gave mixed results, so its build flags are unchanged.

**ARM work.** Native 4:2:0 rows divisible by eight pixels now pack four
chroma pairs per iteration, writing a cache line to each output row.
The ARM926 trace for `bench vuy N 320 320`, two frames minus one, fell
from 292,391 to 263,831 instructions per picture. Enlarge-by-3:2 and
short rows keep the single-pair loop. The ARM test checks both against
the sampling map with padding and unaligned inputs.

**Final EL71 runs.** With full detail, full screen and direct LCD transfers,
the following rates count pictures delivered by the UI. The player can
replace a pending frame before it reaches the screen, even with zero
decoder drops. The first play in a fresh instance is marked cold. The
eight-second tests ran in both orders shown below.

| Input fps | Turn picture on | Start | UI frames | UI fps | Busy | Conversion ms | Dropped / skipped |
| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: |
| 25 | phone | cold | 173 | 21.57 | 98% | 8.66 | 16 / 5 |
| 25 | phone | warm | 187 | 23.58 | 90% | 7.99 | 9 / 0 |
| 25 | computer | cold | 189 | 23.71 | 93% | 4.82 | 5 / 0 |
| 25 | computer | warm | 195 | 24.65 | 84% | 4.28 | 0 / 0 |
| 20 | computer | warm | 158–159 | 20.00–20.15 | 72–75% | 4.25 | 0 / 0 |
| 15 | computer | warm | 119 | 15.08–15.10 | 62–64% | 4.17–4.41 | 0 / 0 |
| 12 | computer | warm | 95 | 12.06 | 55% | 4.18 | 0 / 0 |

For a longer cold run, repeat the source video to 30 seconds and add a
continuous 440 Hz tone at 32 kHz before conversion. With the default HQ
preset the UI delivered 695 frames in 29.91 seconds, **23.24 fps** at
92% busy. The engine dropped 33 frames and skipped six. The captured
tone lasted 30 seconds without any quiet 20 ms windows. All ten plays
reported zero DSP underruns. Only the cold phone-rotated file had a
below-threshold window in the recording.

This is emulator timing. None of the rates meets a conservative 25–33%
busy target if the phone needs three to four times as much CPU time.
The busy figure includes work that may scale differently on hardware.
Measure on the handset before relying on a particular frame rate.

To compare with and without the turn on the computer, use

```sh
python3 test/emu/video_bench.py --board el71 --name speed-hq --no-build --full --el71-hq
python3 test/emu/video_bench.py --board el71 --name speed-hq-first --no-build --full \
  --clips hq-25.mkv,hq-15.mkv,hq-20.mkv,hq-landscape.mkv
```

**Separate low-rate improvement.** Bounding PCM read-ahead on Microsoft
Video 1 with local audio brought late drops down from 3, 2, 1, 0 at 12,
10, 8 and 6 fps to zero on the same four files. The original audio
reserve remains available when decoding consumes 65% of the frame budget.
This change does not affect AAC.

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
