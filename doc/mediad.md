# Media library: lib/tags and mediad

T5.3 built the host part: `lib/tags` and mediad's core in `services/mediad`. Both use only POSIX
and `lib/`, so they are tested on the host (`test/host/media`, check.sh tier 3). The service glue
will use the bus and settings (T4.1) and waits for card events (T3.4) and audiod (T5.2). What
remains is listed in "Still to do" at the end.

```
lib/tags/                 tag reader (C17, no allocation, every read capped)
services/mediad/
  include/mediad/         index.h (file format + reader), thumbs.h (pack + reader),
                          msg.h (bus messages), mediad.h (the core's API)
  src/                    scan, index builder, thumbnails, playlists, queue, request handler
third_party/libjpeg-turbo, third_party/lodepng   cover decoders (vendored, see below)
test/fixtures/media/gen.py               generated fixtures (tags, covers, a synthetic card)
test/host/media/          tagdump, tagfuzz, mediatool, test_mediad and their Python tests
```

## lib/tags

`tags_read(io, options, out)` fills a fixed-size `struct tags` from a `pread`-style callback. It
never allocates. Pictures are not copied: `out->picture` records where the picture is, and
`tags_picture_open/read` stream it, undoing ID3 unsynchronisation, Ogg page boundaries and base64
on the way.

**Formats:**
- MP3 (with ID3v2.2/2.3/2.4 at the start or the end, ID3v1/1.1, and an APEv2 footer skipped);
- AAC in ADTS; MP4/M4A (`ilst`);
- FLAC (Vorbis comments, `PICTURE`); Ogg Vorbis (comments, `METADATA_BLOCK_PICTURE`);
- WAV (`LIST/INFO` and an `id3 ` chunk); AMR-NB and AMR-WB.

**Stream info:** duration, bitrate, sample rate and channels come from Xing/VBRI headers or a CBR
estimate for MP3, ADTS frames, `mvhd`/`stsd`, STREAMINFO, the Vorbis id header with the last
granule, and the WAV `fmt ` chunk.

**For the decoders (T5.1):** `audio_start` and `audio_end` bound the stream without its tags (a
leading or trailing ID3v2, ID3v1, APEv2); for MP3 and ADTS `audio_start` is where the frame search
starts. `tags_mpeg_frame()` and `tags_adts_frame()` parse one MPEG audio or ADTS frame header;
audiod's decoder registry uses them with `tags_read()` to probe a file, so the two never disagree
about a stream (see [audiod-decoders.md](audiod-decoders.md)).

**Policy:**
- **Text fields fill if empty, in priority order:** the container's own tags (MP4, Vorbis, RIFF
  INFO), then the leading ID3v2, then an appended ID3v2, then ID3v1. A damaged tag keeps what was
  read before the damage and sets `damaged`.
- **Several values** (ID3v2.4 NUL-separated, repeated Vorbis fields) are joined with "; ". Genre
  takes only the first value. ID3 genre references (`(17)`, `17`, `gnre`) become names from the
  192-entry Winamp table.
- **Encodings:** Latin-1 text that is valid UTF-8 with non-ASCII bytes is read as UTF-8 (common
  with tools that write UTF-8 into v2.3 frames). Otherwise the "legacy encoding" setting decides
  between Latin-1 and cp1251. UTF-16 without a BOM is little endian.
- **ID3v2.4 sizes:** iTunes wrote plain 32-bit frame sizes into v2.4 tags. A size that isn't
  syncsafe, or whose syncsafe reading doesn't land on a frame, is read as plain.
- **Pictures:** the front cover wins over other types, then "other", then the rest; icons come
  last. A container's own picture wins over an ID3 picture of the same type. Only JPEG and PNG
  (by magic bytes) are offered.

**Caps:** text fields are 256 bytes (genre 64); a picture up to `max_picture` (default 2 MiB).
At most 4,096 frames or atoms, atoms 8 deep, 1,024 Ogg pages, 256 FLAC blocks or RIFF chunks,
1,024 comments, 4 chained ID3v2 headers, and 64 KiB searched for MPEG sync. Clamped sizes set
`damaged`. A cover inside a clamped atom is rejected.

## The index file (`library.idx`)

Caches are single files (architecture §6 "Storage"), so the index is one binary file.
It is read in place through a 512-byte cache. The format is in `include/mediad/index.h`:

- **Header:** magic `FW89MDX`, version, generation, record counts, then offset and size of 18
  sections. Sections are 4-byte aligned. The reader checks every bound when it opens the file;
  the unit test flips header bits and truncates the file.
- **Tables** of fixed-size records:
  - tracks (52 bytes);
  - artists, albums, genres, folders and playlists.
  - Id 0 of artists, albums and genres is "unknown" (an empty name), sorted last.
- **Top-level views,** arrays of ids:
  - songs by title (then artist, album);
  - artists that have tracks, by name;
  - albums by name, then artist;
  - genres by name;
  - folders by path;
  - playlists by name.
- **Grouped views,** each table record holding its `first, count` range:
  - album → tracks by disc, track number (none last), title;
  - artist → albums by year (none last), name;
  - genre → tracks by artist, album, disc, track;
  - folder → tracks by file name.
- **Path hash:** open addressing over FNV-1a of the full path, for "is this file known?" (rescans,
  playlists, the saved queue).
- **Strings:** UTF-8, NUL-terminated, addressed by offset (0 = "").

Sorting uses `tx_collate`: case folded for Latin, Greek and Cyrillic, Latin accents folded, digit
runs compared by value. Albums are keyed by (name, album artist or else the track artist), so two
artists' "Greatest Hits" stay apart. A compilation tagged with an album artist is one album.

A track without a title tag is titled with its file name minus the extension
(`MDX_TF_TITLE_FROM_NAME`).

## Scanning

`mediad_scan_start` and then `mediad_scan_step(md, budget)` until it returns 0. Each step handles
up to `budget` files, so the service thread can answer requests between steps. The glue runs it
at a low priority.

- **Roots:** up to 4 (`/card`, `/data/music`).
  - Directories up to 12 deep; names starting with `.` are skipped, and so is a path longer than
    the system takes (NuttX's `CONFIG_PATH_MAX`, 256 bytes). Any other error in reading the card
    ends the scan, and the old index stays.
  - Audio is recognised by extension: mp3, m4a, m4b, mp4, aac, flac, ogg, oga, wav, amr, awb.
  - `.m3u` and `.m3u8` files become playlists.
- **Incremental:** a file whose path, size and mtime match the old index is copied from it without
  being opened. Only its folder image is re-checked, so a `folder.jpg` added later is picked up.
- **Folder images:** cover, folder, front or albumart with a `.jpg`, `.jpeg` or `.png` extension,
  in that order. They are used when a file has no embedded picture.
- **Cover keys:** a cover's key is the FNV-1a hash of the picture bytes. Identical pictures are
  decoded once, and so are the tracks of an album that carry the same picture: the (album,
  picture length) shortcut skips even the hashing.
- **Finishing:** the new index replaces `library.idx` through lib/safefile (written to
  `library.idx.tmp`, fsynced and renamed into place), so a power cut leaves the old index or the
  new one. The queue is then remapped by path (`md_queue_remap`). When more than half of the pack
  is unused, it is compacted, also through lib/safefile.
- **Out of memory:** the scan ends, and the old index stays: never one with songs or playlists
  missing. A scan that fails for any reason leaves a request to read every file again
  (`mediad_set_legacy`) to the next one.

## The thumbnail pack (`thumbs.pack`)

**Format:** a header (`FW89THB`, version, the three edge sizes), then appended records.
- Each record: key, a mask of the sizes present, then square RGB565 little-endian pixels,
  smallest size first.
- The reader indexes the records when it opens the pack (12 bytes each).
- The UI can show a thumbnail without a decoder, so LVGL's image decoders can stay disabled.

**Sizes** come from `doc/ui/tokens.json` `cover`:

| Density | Thumb | Widget | Player |
|---|---|---|---|
| Compact (S75) | 22 | 28 | 56 |
| Regular (EL71) | 36 | 52 | 128 |

A pack made for other sizes is deleted when mediad starts.

**Decoding:**
- **JPEG:** libjpeg-turbo (`third_party/libjpeg-turbo`, its heap through mediad's counted
  allocator). It decodes at the smallest of its M/8 scales whose crop still covers the player
  size, so a 2000×2000 cover decodes at 250×250. A progressive cover's coefficients must fit in
  1.5 MiB (about 700×700 at 4:2:0) with 1.5 MiB of the heap to spare; CMYK covers are left out.
- **PNG:** lodepng needs the whole file and the whole image in memory. mediad first checks the
  size in the IHDR chunk (the first 24 bytes) against `thumb_png_max_pixels` (default 256×256),
  then reads the file into one buffer of its known size.
  - It decodes to RGB, or to RGBA when the picture can be transparent, and composites RGBA over
    the configured background.
  - Peak: the file plus the inflated scanlines plus the image, about 800 KiB for a worst-case
    (incompressible) 256×256 RGBA PNG. A 512×512 one would need 4.6 MB, hence the default.
- **Scaling:** pixels are area-averaged into a centre-cropped grid of the player size (16-bit
  sums), then box-filtered down to the two smaller sizes. A source smaller than a size is
  enlarged by nearest neighbour.
- **Refused:** over-limit images. Their tracks have no cover.

**Fitting a picture to a screen** (`mediad/image.h`, T6.1): `mdi_fit_file(path, w, h, bg, out)`
decodes a JPEG or PNG with the same code into a w×h RGB565 buffer, centre-cropped to the screen's
aspect (area-averaged down, nearest neighbour up), compositing transparency over `bg`. It runs
in the caller's thread; the UI uses it once when a wallpaper is set and keeps the result. Its
limits are its own: files up to 4 MiB; a JPEG is decoded at the smallest 1/1–1/8 scale that still
covers the screen, and that must be at most 2048×2048 pixels (a 4000×3000 photo decodes at
500×375); PNG up to 800×800 (lodepng holds the whole image, about 5 MiB for the
largest RGBA one). `mediatool fit` and `test_library.Fit` check the crop on the host. What these
decoders refuse (other formats, larger progressive or CMYK JPEGs, larger PNGs) goes to the
picture decoders below, decoded to the cover size, then cropped the same way.

**Budget:** `thumb_pack_budget` (default 4 MiB). Past it, new covers are stored without the
player size (`mask` 3); the player can then decode that one cover live.

### Why not LVGL's bundled decoders

The architecture names LVGL's TJpgDec and lodepng. mediad vendors its own decoders instead:

1. `services/` may not include LVGL (layering, architecture §2).
2. LVGL builds its TJpgDec with `JD_USE_SCALE 0`, but scaled decoding is what keeps big covers
   cheap. (mediad's own TJpgDec R0.03 gave way to libjpeg-turbo in D76's amendment.)
3. LVGL's lodepng is rewired to `lv_malloc`, `lv_fs` and `lv_draw_buf`.

The pack holds RGB565, so the UI needs neither decoder: if LVGL's copies stay disabled, nothing
is duplicated in the image. lodepng's decoder is 34.7 KB (`arm-none-eabi-gcc -Os
-mcpu=arm926ej-s`); libjpeg-turbo's size is under "Pictures".

## Pictures (`mediad/picture.h`, D76)

`pic_probe` tells what a file is from its first bytes; `pic_open` decodes it into an RGB565 copy
that fits a box (the aspect kept, never enlarged), `pic_next` an animation's next frame. The SDK's
`fw89/picture.h` is the same calls; the Pictures viewer (`apps/pictures`) and the wallpaper use
them. They run on the caller's thread; a progress callback (0-1000) can cancel.

Options (SDK 0.32): `crop` decodes only a rectangle of the picture (in its own pixels, before an
Exif turn) into the box, for a zoomed view's window; every decoder takes it (the scaler drops
the rows and columns outside it; JPEG doesn't decode them, with `jpeg_crop_scanline` and
`jpeg_skip_scanlines`, though rows above it are still read). `PIC_OPEN_PREVIEW` decodes only a
JPEG's Exif thumbnail (-ENOENT without one), a camera photo's first look. `PIC_OPEN_NATIVE` gives
a JPEG at libjpeg-turbo's own M/8 scale, written as RGB565 by it, with no second scaling: up to
about twice the box a side.

| Format | Decoder | Licence | Code (EL71, linked) | Kinds |
|---|---|---|---|---|
| JPEG | libjpeg-turbo 3.2.1, its decoder (D76's amendment) | IJG | ARM code, the image +87 KB net (TJpgDec and stb's JPEG gone) | baseline, extended and progressive, Huffman and arithmetic coded, any sampling, restart markers, greyscale, YCbCr, RGB, CMYK and Adobe's inverted CMYK; scaled to the smallest M/8 (1/8-8/8) that covers the box while decoding, with the fast integer IDCT and plain (not "fancy") upsampling, which the box filter after it averages away; Exif orientation. Not 12-bit, lossless or hierarchical JPEG |
| BMP, TGA, PNM | stb_image 2.34 | MIT or public domain | 8.2 KB (its BMP, TGA and PNM) | whole |
| PNG | FW89's own on miniz 3.1.2's tinfl | MIT | 3.0 KB + 8.2 KiB (ARM tinfl shared with Java) | every colour type and depth, tRNS, rows streamed; Adam7 whole |
| GIF | FW89's own (`gif.c`, D76 amended 2026-12-11) | MIT | 3.6 KB (stb's GIF gone) | frames, transparency, disposal 1-3, local palettes, interlacing; a still's rows streamed (an interlaced one in bands of 1 MB, the file read once a band); an animation on one RGB565 canvas of its size (4 MP at most) |
| WebP | SimpleWebP | BSD-3-Clause | 25.8 KB | lossy (via its YUV planes), lossless, alpha; not animated |
| BMP, TGA, PNM (P5, P6) | stb_image | | (above) | whole |
| WBMP, ICO and CUR | FW89's own | MIT | 0.4 KB | an ICO's largest entry, PNG or BMP |

With the probe (3.7 KB), the scaler and memory checks (2.2 KB), the SDK wrapper and the viewer
(6.6 KB), the image grows by 72 KB: EL71 5,445,968 to 5,518,008 bytes, S75 3,956,788 to
4,029,052, S68 3,942,844 to 4,015,108. Static RAM: +8 to +24 bytes.

**Limits, before anything is allocated:** a side over 16384, over 64 MP for the streaming
decoders (baseline JPEG, PNG, WBMP, a still GIF) or over 4 MP for those that hold the whole
picture (an animated GIF too): -EFBIG, "Picture too large". Each decoder then estimates its peak
and `pic_room` wants it in one free block and 1.5 MiB more free besides, anywhere (on the phone
from `mallinfo`: `mxordblk` and `fordblks`; libjpeg-turbo's hooks the same): else -ENOMEM, "Not
enough memory". Until 2026-12-11 the estimate and the 1.5 MiB had to be one block, which a heap
cut into pieces (the EL71's RAM boot) rarely has. A file that ends early or is damaged:
-EBADMSG.

**JPEG** goes through libjpeg-turbo's memory manager, which FW89's hooks
(`third_party/libjpeg-turbo/fw89`) hold to `PIC_JPEG_HEAP` (16 MiB) a decode: a baseline photo
of any size needs only its MCU rows (under 150 KB for 48 MP into a phone's screen), a
progressive one every coefficient (2 bytes a sample, about 3 bytes a pixel at 4:2:0), which
must also leave 1.5 MiB of the heap free. A progressive photo past either shows its Exif
thumbnail instead, decoded the same way and marked `PIC_F_PREVIEW` (the viewer's toast *Too
large to show: its preview instead*); without one: -EFBIG. Errors never abort: the error
manager returns through `__builtin_longjmp`, warnings (corrupt data the decoder gets past)
don't fail the decode, and data that ends or breaks after some rows have been decoded leaves
them shown, the rest grey. `pic.mem_peak` is the decode's peak heap; the viewer's
`fw89 pictures state` prints it with the decode's time.

**Memory** (the peak heap of `pic_open` on the host, x86-64, for a box of 240 and of 1024):

| Picture | Peak at 240 | Peak at 1024 |
|---|---|---|
| JPEG baseline 4000x3000 | 119 KB | 1.6 MB |
| JPEG progressive 1280x1024 (4:2:0) | 4.0 MB | 5.6 MB |
| JPEG progressive 2000x1500 (4:2:0) | 8.9 MB | 10.4 MB |
| PNG RGB 4000x3000 | 189 KB | 1.6 MB |
| PNG RGBA 2000x2000 | 174 KB | 2.1 MB |
| WebP lossy 2000x1500 | 7.3 MB | 8.7 MB |
| WebP lossless 1000x1000 | 4.6 MB | 6.4 MB |
| GIF 240x320, 10 frames | 266 KB | 335 KB |
| GIF 2000x2000, interlaced | 1.2 MB | 3.2 MB |
| BMP 1600x1200 | 5.6 MB | 7.0 MB |
| TGA 1000x1000 | 3.0 MB | 4.8 MB |

The streaming decoders need little beyond the copy; the whole ones need the picture (stb: 3-4
bytes a pixel; progressive JPEG: its coefficients; lossy WebP: 1.5 bytes a pixel of planes; an
animated GIF: 2 bytes a pixel of canvas, and once more the part a frame of disposal 3 covers).
stb's GIF, until 2026-12-11, took 12 bytes a pixel and the whole file: 16 MB for a 2000x2000
still, 2.6 MB for a 640x480 animation of 200 frames (now 733 KB), 722 KB for the row above. On
a phone a WebP of a few megapixels is refused with "Not enough memory" rather than failing half
way, and a progressive JPEG past about 4 MP shows its Exif thumbnail (above).

**Security:** each library is the latest release with its known CVEs fixed (PROVENANCE);
`stb_image` is built with `STBI_MAX_DIMENSIONS` at the cap; the units with IDCTs build with
`-fwrapv`, since damaged data overflows their `int` arithmetic before the result is clamped.
`test_pictures.py` runs a mutation fuzz (`FW89_PICTURE_FUZZ=N`; 3000 runs of each of its 15
files clean under ASan and UBSan, four of them JPEGs: baseline, progressive, arithmetic and a
Siemens camera's layout). It found two upstream bugs, patched in `third_party/` and noted
there: SimpleWebP read past its input buffer at the end of a file, and stb_image 2.34 refuses
some valid progressive JPEGs (its commit 3f9200a, reverted; stb's JPEG is no longer compiled).

**Tests** (`test/host/media`): `pictool` decodes, and `test_pictures.py` compares every format
and kind with Pillow, cut-short files, oversized headers, cancelling and the fuzz; for JPEG also
every Exif orientation (both byte orders), arithmetic coding, 4:4:0 and 4:1:1, restart markers,
CMYK, 64 KB Exif blocks, MPF, 12 and 48 MP photos, the progressive preview, and a generated file
with a Siemens camera's layout (`jpeg/make.py` makes the kinds Pillow can't). `test_library.py`'s
Fit covers the wallpaper's fallback. The viewer: `test/ui/pictures.walk` on the host
(`ui.pictures.<board>`) and `test/emu/pictures_test.py` in the emulator (EL71 and S75, opened
from Files on a card, by extension and by the first bytes, Camera/'s photos with their decode
times and a zoom, Web/'s 2000x2000 interlaced GIF and 30-frame animation). `test_pictures.py`
also covers GIFs larger than the screen, interlaced and animated, their peak heap against frame
count, local palettes, `crop` on every decoder, `PIC_OPEN_PREVIEW` and `PIC_OPEN_NATIVE`.

**Speed** (the emulator in memory-timing mode, D76 amended 2026-12-11): the owner's 1280x1024
camera photo 1.21 s to the screen on the EL71, 0.83 s on the S75; a 12 MP baseline photo shows
its Exif thumbnail at 0.16 s and itself at 4.05 s (at 1/8 scale the IDCT keeps one coefficient
a block, so this is mostly reading and entropy-decoding 12 MP of coefficients; not profiled). The viewer's own
drawing of a screen takes 70-150 ms on the EL71 (its box filter, Thumb code at -Os).

**Thumbnails** in Files would need a decode of every picture in a folder (seconds for a large
photo on the phone) and a cache like `thumbs.pack` (2.6 KB a picture at the EL71's 36x36): not
done.

## Playlists

- **Reading:** M3U and M3U8.
  - A `.m3u` file is read as UTF-8 if it is valid UTF-8; otherwise the legacy encoding setting
    decides. A BOM means UTF-8.
  - `#` lines are skipped, `\` becomes `/`, CRLF is accepted, and lines over 1,024 bytes are
    skipped.
  - Relative paths are resolved against the playlist's folder, and `.` and `..` are normalised.
  - URLs and paths with drive letters (D17) are skipped.
- **Missing files:** entries not in the index are left out of `MEDIAD_V_PLAYLIST_TRACKS`.
- **Saving:** the queue is saved as M3U8 with `#EXTINF` lines (`MEDIAD_REQ_QUEUE_SAVE`). Paths
  inside the playlist folder are written relative to it, with `./` before a name that would read
  back as something else (`#`, a space or a drive letter first).

## The play queue

- **Length:** 5,000 songs (`queue_max`); the library holds 20,000. Of a longer view the queue takes
  the 5,000 around the chosen song: half before it, half after, less at an end of the view.
- **Order:** the queue holds track ids in their original order, plus a play order.
  - **Shuffle:** Fisher–Yates with the current track first.
  - **Shuffle off:** the original order resumes at the current track.
- **Repeat:** off, one or all.
  - When a track ends, repeat one replays it, and repeat all wraps around the queue.
  - "Next" and "previous" are user actions: they move on even with repeat one.
  - "Previous" restarts the song after 3 s (doc/ui/README.md, now-playing).
- **Gapless:** after every change mediad calls `player->preload(next)` (the service opens it
  500 ms later: "Opening a track", below). audiod continues with that
  track by itself and reports `MEDIAD_PE_ENDED`; a track that can't be played is reported with
  `MEDIAD_PE_FAILED` and skipped, and playback stops after a whole lap of failures.
- **Persisted:**
  - `queue.m3u8` holds the paths, so it survives a new index.
  - `queue.state` holds the play order, position, current path, shuffle and repeat.
  - Both are written at `mediad_destroy` and by `mediad_save_state`, the glue's job at shutdown
    and on pause. After a restart, `mediad_resume` plays from the saved position.
  - The two files are written one after the other. A state whose current path isn't the song at its
    place in the queue is another queue's (a power cut came between them): the order is then the
    list's, from that song if the queue has it, else from the start.
- **Power cuts** (D28): every file in the cache directory is replaced through lib/safefile, and
  `mediad_create` first finishes any rename a cut interrupted. lib/safefile removes the
  target before renaming (`rename()` never replaces one, D28), so a cut can leave only `<file>.tmp`; it is taken when it is whole:
  `library.idx` must open (`mdx_open`), `thumbs.pack` must have its records up to the end of the
  file, `queue.state` must have the size its queue length gives, and `queue.m3u8` must end with
  the comment line `#FW89-QUEUE-END` (written only in this file; players skip it as a comment).
  Any other `.tmp` is removed. Saved playlists (`mediad_queue_save`) are written the same way but
  not recovered: they are on the card. `test/host/media/test_mediad.c` cuts every step of each
  of these updates.

## Bus API

Messages are `struct mediad_msg` (msg.h). Each is at most 56 bytes, which leaves 8 for lib/bus's
header in a 64-byte message (static_assert).
- **Ids only:** messages carry ids. Names, paths, years and covers are read from the index and
  the pack with the read-only readers in `index.h` and `thumbs.h`, which any process can open.
- **Strings:** no message carries a name, so there is no string length limit on the bus.
- **Generation:** the index's generation changes with every scan. A client that sees
  `MEDIAD_EVT_LIBRARY` reopens the index.

| Request | Payload → reply |
|---|---|
| `STATUS` | → generation, tracks, files scanned so far, scanning |
| `RESCAN` | start a scan (`EBUSY` while one runs) |
| `COUNT`, `PAGE` | view, parent, offset, n → total and up to 9 ids |
| `QUEUE_SET` | a view (with parent) becomes the queue; play from offset |
| `QUEUE_ADD` | track id; at the end, or after the current track (`flag`, "Play next") |
| `QUEUE_REMOVE`, `QUEUE_JUMP` | position in play order |
| `QUEUE_CLEAR`, `NEXT`, `PREV` | – |
| `SHUFFLE`, `REPEAT` | flag |
| `NOW` | → generation, track, position, length, elapsed ms, state, shuffle, repeat |
| `QUEUE_SAVE` | name (NUL-terminated, no `/`, not starting with `.`) → `<playlist_dir>/<name>.m3u8` |

Views are the ten `enum mdx_view` values. In addition, `MEDIAD_V_QUEUE` (32) lists the queue in
play order, and `MEDIAD_V_PLAYLIST_TRACKS` (33, with the playlist id as parent) lists a playlist.
Events: `MEDIAD_EVT_LIBRARY` (new generation) and `MEDIAD_EVT_NOW` (track, queue or mode
changed). The type numbers are in lib/bus's registry (`bus/types.h`).

## Memory and speed (host, 2026-12-06)

The heap is measured by mediad's counting allocator (`mediad_mem_stats`), which covers mediad and
both decoders. Stacks and static data are not included.

| Measure | Result |
|---|---|
| Resident with a 5,000-track index and a 5,001-entry queue (`test_mediad`) | **43,512 bytes** (target ≤ 512 KiB). The index stays in the file; the queue is 8 bytes per entry. |
| Index builder peak, 5,000 synthetic tracks | 514,064 bytes. During a scan it is the biggest user: tracks 52 bytes each, strings, and the views while writing. |
| Peak during a full scan of a generated 5,000-track card (`mediatool scan`) | 597,232 bytes (583 KiB): the builder plus one JPEG cover decode (about 100 KiB of 16-bit sums at 128 px, plus the 40 KiB output). The scan is transient; see the T5.3 report for ways to lower it. |
| Index file size | 559 KB (5,000 synthetic tracks), 608 KB (5,000-track generated card) |
| Pack | 40,780 bytes per cover at the regular density (36², 52² and 128² RGB565 plus a 12-byte record header), 8,820 at the compact one; 128 distinct covers = 4.4 MB (the budget dropped the player size of the last ones) |
| Full scan, host, ASan build | 1,001 files in 100 ms; 5,001 files in 362 ms (tmpfs, small files) |
| Cover decode peak (`mediatool cover`, the 40 KiB output included) | JPEG: 164 KB for 2000×2000 and 166 KB for 4000×3000 baseline (any size: libjpeg-turbo keeps MCU rows), 956 KB for a 500×500 progressive one (its coefficients). PNG: 348 KB for 200×200 RGB, 796 KB for a worst-case 256×256 RGBA; a larger PNG is refused after 24 bytes |

The emulator scan time of 1,000 files on a card image waits for T3.4.

## lib/text, lib/path and the bus (T4.1)

- **Text:** lib/tags and mediad use `lib/text` (`text/text.h`): `tx_append_utf8`,
  `tx_guess_8bit` (the "Latin-1 that is really UTF-8" rule), `tx_utf8_next`, `tx_collate` and
  `tx_fold`. The Files app (`folder` screen: "sorted by name with numbers in order") uses the
  same `tx_collate`.
- **Paths:** `md_path_normalize` is `path_normalize` from `lib/path` for absolute paths.
- **Bus:** the message types are `MEDIAD_REQ_*` (0x0301-0x030F) and `MEDIAD_EVT_*` (0x0340,
  0x0341) in lib/bus's registry (`bus/types.h`). `struct mediad_msg` is the payload of a bus
  message (at most `BUS_PAYLOAD_MAX`, 56 bytes); its `type` repeats the bus header's. Events go
  to `BUS_TOPIC_MEDIA`.
- **Settings:** the legacy encoding (`TAGS_LEGACY_LATIN1` or `TAGS_LEGACY_CP1251`) is the
  daemon's (`mediad/daemon.h`), in the `SETTINGS_NS_MEDIA` namespace "media": `legacy`, and
  `index_legacy`, the encoding of the last complete scan. `MEDIAD_REQ_LEGACY` sets it (`u.item.flag`
  0 or 1) or reads it (`MEDIAD_LEGACY_GET`); a change starts a scan that reads every file again
  instead of reusing the index (`mediad_set_legacy`), and a start whose `index_legacy` differs
  does the same, so a scan cut short by a restart is finished. Settings > Language sets it
  (`FW89_SYS_LEGACY_CP1251`). Thumbnail sizes come from
  the generated theme, never from literals: the defaults in `mediad_config_default` mirror
  tokens.json only so the host tests can run.

## The service (T5.4)

`services/mediad/src/daemon.c` (`mediad/daemon.h`) runs the core on target. `fw89_main` starts it
after audiod, at priority 90 (below the UI's 100), with a 16 KiB stack.
- **Roots and cache:** `/card` and `/data/music` are indexed into `/data/fw89var/cache/mediad`
  (`library.idx`, `thumbs.pack`, `queue.*`). Playlists are saved in `/data/music`. Covers are
  packed at the theme's three sizes (`ui_cover_sizes`): 36/52/128 px on the EL71 and 22/28/56 px
  on the S75.
- **Scanning:** at start, on `MEDIAD_REQ_RESCAN`, and when storaged reports a card mounted or
  removed. One `mediad_scan_step` runs whenever no request is waiting.
- **The player:** the glue backs `mediad_player_ops` with audiod. Play opens slot 0 and preload
  opens slot 1 (gapless). It remembers the number of the track it opened and ignores audiod's
  events about any other track. So a replaced track's late events, or a file another client
  opened, don't move the queue. Another client's track stops the queue where it is.
  - When audiod ends without a preloaded track (after a skip, for example), the glue resumes
    the next track itself.
  - An open that fails is reported as `MEDIAD_PE_FAILED` after the request returns.
  - Play/pause from the UI goes to audiod directly; mediad follows audiod's events.
  - `MEDIAD_REQ_PLAY` resumes the queue's current track where it stopped. Up on the idle screen
    and the media key use it.
  - `MEDIAD_REQ_STOP` stops playback where it is: the glue reads the position from audiod
    first (audiod's stop forgets it), stops audiod, and the queue keeps the track and that
    position for `MEDIAD_REQ_PLAY`. A store write uses it to release the codecs package
    (D111, owner 2026-12-19).
- **Opening a track:** mediad answers nothing while audiod opens a file: its calls to audiod
  wait for the reply. So a request that sets the queue is answered first, and its opens run
  after the reply.
  - The track itself opens at once: the sound starts as soon as it can.
  - The next track's preload waits `PRELOAD_AFTER_MS` (500 ms) after the last change. A later
    play or stop drops it.
  - Before 2026-12-11 the preload ran right after the open. A Now playing that asked mediad
    anything then waited for both: about 420 ms in the emulator on the S75 for MP3s with cover
    art, and 1–2 s on the owner's S75. Music no longer asks there (doc/ui/README.md, "Opening a
    song"), but other screens a new song brings up still do.
- **Saving:** the queue is saved when it changes while nothing is playing, on pause and stop,
  and every 60 s while playing.
- **Events:** `MEDIAD_EVT_LIBRARY` after a scan writes a new index, and `MEDIAD_EVT_NOW`. The UI
  turns them into `FW89_EV_MEDIA`, and the SDK reopens the index.
- **Quiet:** the service prints nothing. The emulator tests fail on asynchronous lines, so
  `fw89 media status|now|rescan|all N|next|prev|resume` (debug builds) asks over the bus.

### Emulator results (`test/emu/player_test.py`, 2026-12-06)

Up on the idle screen plays All songs. The six built-in samples play to the end, in order and
gaplessly, on both phones. Each one is found in the WAV capture against the host render
(`audiod_render`).

| Sample | EL71, headset: raw / through a fitted response | S75, loudspeaker (fitted) |
|---|---|---|
| 06-blue-hour.ogg, Vorbis 44.1 kHz stereo | 0.920 / 0.962 | 0.960 |
| 05-night-bells.amr, AMR-NB 8 kHz | 0.9999 / 0.9998 | 0.995 |
| 04-pocket-march.wav, PCM 16 kHz mono | 1.0000 / 1.0000 | 0.983 |
| 02-sunrise-parade.m4a, AAC 44.1 kHz stereo | 0.924 / 0.964 | 0.980 |
| 01-morning-waltz.mp3, MP3 44.1 kHz stereo | 0.937 / 0.953 | 0.922 |
| 03-spring-sea.flac, FLAC 22.05 kHz mono | 0.955 / 0.9965 | 0.990 |
| card-tone.wav from /card (32 kHz stereo) | 0.994 / 0.9997 | 0.9993 |

- The lossy files at 44.1 kHz stereo reach only about 0.95–0.965 on the EL71's headset, even
  through a fitted response. For comparison, 44.1 kHz WAV noise reaches 0.9995 (doc/audiod.md),
  the mono and resampled files 0.996–1.0, and the 32 kHz pipeline fixtures 0.994–1.0.
  - It is the same at volume 12 and at volume 20, so it isn't clipping.
  - The capture doesn't drift against the render (the lag stays within ±1 frame per 2 s), and a
    fit that includes the other channel doesn't help.
  - The residual is broadband, about 12 dB below the signal.
  - That points at a difference between the decoders on the phone and on the host at 44.1 kHz
    stereo. It is left to audiod (T5.2), and the test asks for 0.93 there.
- The S75's band-pass loudspeaker graph is followed only roughly by a 64-tap fit on music, so
  the S75 check is 0.9 (the samples are there, in full and in order). audiod_test checks that
  graph with noise in its passband.

## Still to do

**The service:**
- The pack budget per phone, and moving the cache to the card if the owner decides so.

**T3.4 (card):**
- The emulator test with a card image made from `gen.py library`, and the scan time of 1,000
  files.
