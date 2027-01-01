# Pictures

How FW89 decodes pictures for the Pictures viewer, wallpapers and Java: the decoders, their limits
and memory, the viewer's behaviour, speed and tests. The viewer's screens and keys are in
[ui/README.md](ui/README.md), "Pictures". Covers and wallpaper fitting are in
[mediad.md](mediad.md).

The calls are `mediad/picture.h` in `services/mediad`, and the same as `fw89/picture.h` in the SDK:

- `pic_probe` tells what a file is from its first bytes. For a GIF it also counts the frames, which
  reads the whole file; `pic_probe_still` stops at the first one.
- `pic_open` decodes it to RGB565, fitted into a box with its aspect kept and never enlarged.
- `pic_next` gives an animation's next frame.

They run on the caller's thread; a progress callback (0 to 1000) can cancel, also while a GIF's
frames are counted.

| Option | Effect |
|---|---|
| `crop` | decodes only a rectangle of the picture, in its own pixels before any Exif turn. Every decoder takes it; JPEG skips what lies outside |
| `PIC_OPEN_PREVIEW` | only a JPEG's Exif thumbnail; `-ENOENT` without one, for other formats from the first bytes |
| `PIC_OPEN_STILL` | an animated GIF's first frame as a still; the rest of the file isn't read |
| `PIC_OPEN_THUMB` | a JPEG's Exif thumbnail if it has one that decodes, else the picture. The box is for the picture turned upright |
| `PIC_OPEN_NATIVE` | a JPEG at libjpeg-turbo's own M/8 scale without a second scaling: up to about twice the box. Pictures uses it only at 1:1 |

## Decoders

One small decoder per format, each feeding one row-streaming scaler, so only the fitted copy
stays in memory. The scaler gives each pixel of the copy the mean of the picture under it, by area:
a source pixel under two of them is shared in steps of 1/32, so lines and text stay even at a
reduction by 1.3 as by 3.

| Format | Decoder | Licence | Code (EL71) | Kinds |
|---|---|---|---|---|
| JPEG | libjpeg-turbo 3.2.1, decoder only | IJG | 87 KB, ARM code at `-O2` | baseline, extended, progressive; Huffman and arithmetic; any sampling; greyscale, YCbCr, RGB, CMYK; Exif orientation. Not 12-bit, lossless or hierarchical |
| PNG | FW89's own on miniz's tinfl | MIT | 3.0 KB + 8.2 KB shared with Java | every colour type and depth, tRNS; rows streamed; Adam7 whole |
| GIF | FW89's own (`gif.c`) | MIT | 3.6 KB | transparency, disposal 1 to 3, local palettes, interlacing, animation |
| BMP (8, 24 bits), TGA (24, 32 bits), PPM, uncompressed | FW89's own (`raw.c`) | MIT | 2 KB | rows streamed, bottom-up ones too |
| other BMP, TGA, PNM (P5, P6) | stb_image 2.34 | MIT or public domain | 8.2 KB | decoded whole |
| WebP | SimpleWebP | BSD-3-Clause | 25.8 KB | lossy, lossless, alpha; not animated |
| Siemens BMX | stb_image | MIT or public domain | shared with BMP | four equal frames stacked vertically |
| WBMP, ICO, CUR | FW89's own | MIT | 0.4 KB | an ICO's largest entry, PNG or BMP |

- **JPEG** decodes at the smallest M/8 scale that covers the box, with the fast integer transform
  and plain upsampling, which the scaler averages away; whole when the box is more than half the
  picture, since two reductions that small would blur each other. It is the one JPEG decoder for pictures,
  covers and Java. A smaller decoder such as TJpgDec is no replacement: Siemens phones' own photos
  use one Huffman table pair for all three components, which it refuses.
- **BMX** uses a BMP container with a [four-frame strip](https://fileinfo.com/extension/bmx).
  Recognition requires the .bmx suffix and a height divisible by four. The pixel budget
  includes the entire strip. Scaling each frame separately prevents bleeding between
  frames. Pictures advances every 250 ms, a playback default. The host test generates a
  strip of solid colors and checks the frames and rejection of invalid heights.
- **GIF:** a still streams its rows, an interlaced one in bands of 1 MB, reading the file once a
  band. An animation keeps one RGB565 canvas of its size.
- **SimpleWebP** is the smallest usable decoder. If it shows more bugs, libwebp's decoder costs 28
  KB more and is the better fuzzed one.
- LVGL's decoders aren't used: they decode whole pictures, and `services/` may not include LVGL.

## What makes them fast

The ARM926's data cache takes in lines on reads only. A write that misses it costs about 20 cycles,
be it a byte or a word, so a decoder that writes bytes to fresh memory waits most of the time.

- **PNG** inflates 4 KB at a time into its window, whose lines are read first so that the writes hit
  the cache (`TINFL_FLAG_WINDOW_32K`, an FW89 change to miniz), and uses each piece up at once. Rows
  of 8-bit RGB and RGBA go into the scaler without a conversion. Most of the data goes through
  `tinfl_fast()`, FW89's loop in miniz that keeps its state in registers.
- **JPEG** below full scale decodes subsampled colour at the copy's scale and doubles it
  (`fw89_jpeg_plain_chroma`), instead of at twice that scale: the colours have half the copy's
  resolution, seen only as one-pixel fringes at sharp edges. A 1:1 view and crops keep all of it.
- **WebP** lossy leaves out the loop filter and uses each colour sample as it is for a copy at most
  half as large: the scaler's mean takes both differences away.
- **The scaler** sums a row's pixels in registers and divides by a reciprocal.
- **Reads** are 31 sectors, one command to the card, straight into a buffer the decoder reads from.
  libjpeg's fast Huffman loop needs 512 bytes a block at hand and rarely ran on 4 KB pieces.
- **Read-ahead:** for files of more than 31 KB left to read, a thread just above the decoder's
  priority reads the next piece meanwhile (`want_ahead`; not for animations, which keep their file
  open).
- The decoders run from NOR: copying them to SDRAM (D83) made no difference that could be measured.

## Limits and errors

Checked before anything is allocated:

| Limit | Result |
|---|---|
| a side over 16,384; over 64 MP streamed (baseline JPEG, PNG, WBMP, still GIF); over 4 MP for decoders that hold the whole picture, interlaced PNGs and animated GIFs too | `-EFBIG`, "Picture too large" |
| the decoder's estimate doesn't fit one free block, or less than 1.5 MB is free besides it, anywhere | `-ENOMEM`, "Not enough memory" |
| a file that is damaged or ends early | `-EBADMSG`; a JPEG shows the rows it got and the rest grey |

- **JPEG heap:** libjpeg-turbo's allocations are counted and capped: 16 MiB for a picture
  (`PIC_JPEG_HEAP`), 1.5 MiB for a cover, 4 MiB for Java. A baseline photo of any size needs only a
  few rows; a progressive one keeps every coefficient, about 3 bytes a pixel. A progressive photo
  past the cap or the free heap shows its Exif thumbnail, marked as a preview; without one, "Picture
  too large".
- **JPEG errors** return through `setjmp`/`longjmp`, never `abort()`. On the phone these are FW89's
  own (`third_party/libjpeg-turbo/fw89/jfw89jmp.S`): NuttX has none here, and GCC's builtins don't
  switch between libjpeg's ARM code and Thumb callers. Warnings don't fail a decode.

Peak heap on the host (x86-64):

| Picture | Box of 240 | Box of 1024 |
|---|---:|---:|
| JPEG baseline 4000 × 3000 | 119 KB | 1.6 MB |
| JPEG progressive 1280 × 1024 | 4.0 MB | 5.6 MB |
| JPEG progressive 2000 × 1500 | 8.9 MB | 10.4 MB |
| PNG RGB 4000 × 3000 | 189 KB | 1.6 MB |
| PNG RGBA 2000 × 2000 | 174 KB | 2.1 MB |
| WebP lossy 2000 × 1500 | 7.3 MB | 8.7 MB |
| WebP lossless 1000 × 1000 | 4.6 MB | 6.4 MB |
| GIF 240 × 320, 10 frames | 266 KB | 335 KB |
| GIF 2000 × 2000, interlaced | 1.2 MB | 3.2 MB |
| BMP 1600 × 1200 | 5.6 MB | 7.0 MB |
| TGA 1000 × 1000 | 3.0 MB | 4.8 MB |

So a phone refuses a WebP of a few megapixels with "Not enough memory" instead of failing half way.

## The viewer

- **Nothing slow runs on the UI thread.** Probing and the folder's list run on threads, decoding at
  priority 95, below the UI (100) and powerd (215). The progress dialog appears only for slow
  decodes, after 1 s with nothing on the screen, and redraws at most every 500 ms: drawing it takes
  some 100 ms from the decode. The folder's list is read below the decode (94). Keep decoding below the UI, so
  that keys stay quick.
- **The fitted copy has the size it is shown in,** pixel for pixel, turned or not, between the bars
  or in full screen. When the view or the turn changes, the copy there is shows scaled, without a
  progress dialog, until the one for the new view is decoded. Drawing a copy at another size takes
  the mean by area too, so nothing drops or doubles lines.
- **Neighbours** are decoded for the view in use while idle. Up to six copies of together 640 KB are
  kept, those for another view dropped first, so stepping and going in and out of full screen show
  them at once. A copy that fills 240 × 320 takes 150 KB: four pictures fit; 132 × 176 takes 45 KB.
- **Zooming** draws the fitted copy enlarged at once, then replaces it with a sharper decode: the
  whole picture when it is at most four screens, else a window of 1.5 screens around the view,
  decoded again when a pan leaves it. Beyond 1:1 the picture's pixels stay hard squares, so that
  small pictures and icons can be looked at pixel by pixel.
- **Keys:** Centre switches between Fit and 1:1 (2:1 for a picture that fits), `7` zooms in, `*`
  out, `#` or `9` toggles full screen.
- **Gallery and the grid in Files** open each picture with `FW89_PICTURE_MODE_THUMBNAIL`
  (`PIC_OPEN_THUMB` and `PIC_OPEN_STILL`) on a thread of their own, and keep the copies of the page
  that shows. Leaving doesn't wait for a read: the thread ends by itself and frees what it held.
  Only a video opened from the grid waits for it, since the video needs the memory.

## Speed

From opening to the screen, the EL71 image in the emulator with memory timing, a card with
32 KB clusters; not measured on a phone. "Before" is the reader with 2 KB reads and byte-wise rows:

| Picture | Before | Now |
|---|---:|---:|
| JPEG 1280 × 1024, 93 KB | 0.63 s | 0.50 s |
| JPEG 2048 × 1536, 270 KB | 0.98 s | 0.50 s |
| PNG RGB photo 1024 × 768, 1 MB | 4.17 s | 1.55 s |
| PNG RGBA 800 × 600 | 4.05 s | 1.48 s |
| PNG screenshot 720 × 1280 | 2.90 s | 0.91 s |
| GIF 800 × 600 | 2.13 s | 1.0 s |
| BMP 1024 × 768, 24 bits | 4.35 s | 1.96 s |
| WebP lossy 1024 × 768 | 4.07 s | 1.72 s |

Older figures, both boards:

| Picture | EL71 | S75 |
|---|---:|---:|
| 1280 × 1024 camera photo, to the screen | 1.21 s | 0.83 s |
| the same, 1:1 sharp | 0.47 s | 0.32 s |
| 12 MP baseline photo: its Exif thumbnail | 0.16 s | 0.23 s |
| 12 MP baseline photo: whole | 4.05 s | 4.14 s |
| 12 MP baseline photo: 1:1 sharp | 1.57 s | 1.34 s |

`fw89 pictures state` prints the last decode's time and peak heap.

## Security and tests

- `third_party/` holds two fixes for bugs FW89's fuzzing found: SimpleWebP read past its input at
  the end of a file, and stb_image 2.34 refuses some valid progressive JPEGs (its JPEG code isn't
  compiled here). Keep them when updating.
- Units with inverse transforms build with `-fwrapv`, because damaged data overflows their
  arithmetic before it is clamped. `STBI_MAX_DIMENSIONS` is set to the side limit.
- **Host** (`test/host/media/test_pictures.py`): every format and kind against Pillow, cut and
  oversized files, cancelling, crop, preview, peak heap. `FW89_PICTURE_FUZZ=N` runs N mutations of
  each file. `ui.pictures.<board>` checks the screens. `test/host/apps/pictures_view.py`
  (`apps.pictures_view`) compares what the viewer shows with an exact reduction on both screen
  sizes, between the bars, in full screen and turned; `--measure` prints the errors.
- **Emulator:** `test/emu/pictures_test.py` (EL71, S75).
