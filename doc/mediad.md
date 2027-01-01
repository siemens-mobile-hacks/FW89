# Media library: lib/tags and mediad

How FW89 knows the music on the phone and the card: the tag reader, the index and cover files,
scanning, playlists, the play queue, the bus messages and the service. Playing itself is audiod's
([audiod.md](audiod.md)).

`lib/tags` and mediad's core use only POSIX and `lib/`, so they are tested on the host
(`test/host/media`); `services/mediad/src/daemon.c` connects the core to the bus, the settings,
storaged and audiod on the phone.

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
- WAV (`LIST/INFO` and an `id3 ` chunk); AMR-NB and AMR-WB; MIDI.

**Stream info:** duration, bitrate, sample rate and channels come from Xing/VBRI headers or a CBR
estimate for MP3, ADTS frames, `mvhd`/`stsd`, STREAMINFO, the Vorbis id header with the last
granule, and the WAV `fmt ` chunk.

**For the decoders:** `audio_start` and `audio_end` bound the stream without its tags (a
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
  between Latin-1 and cp1251. UTF-16 without a BOM is little endian. A letter cut off at the end of a
  field of fixed length (ID3v1, and what tools shorten to fit) is left out, and the text before it
  still counts as UTF-8.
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

The index is one binary file.
It is read in place through a 512-byte cache. The format is in `include/mediad/index.h`:

- **Header:** magic `FW89MDX`, version, generation, record counts, then offset and size of 19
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
- **Path hash:** open addressing over FNV-1a of the full path in lower case (ASCII letters only: the
  phone's file systems ignore case, so `/data/Music/a.mp3` is the song in `/data/music`), for "is this file known?" (rescans,
  playlists, the saved queue).
- **Strings:** UTF-8, NUL-terminated, addressed by offset (0 = "").
- **Videos:** path hash, size and mtime of each `.mp4` that isn't a song ("Scanning", below).

Sorting uses `tx_collate`: case folded for Latin, Greek and Cyrillic, Latin accents folded, digit
runs compared by value. Albums are keyed by (name, album artist or else the track artist), so two
artists' "Greatest Hits" stay apart. A compilation tagged with an album artist is one album.

A track without a title tag is titled with its file name minus the extension
(`MDX_TF_TITLE_FROM_NAME`).

## Scanning

`mediad_scan_start` and then `mediad_scan_step(md, budget)` until it returns 0. Each step handles up
to `budget` files and directory entries, so the service thread can answer requests between steps.
The glue runs it at a low priority.

- **Roots:** up to 4 (`/card`, `/data/music` and `/data/Sounds`).
  - Directories up to 12 deep; names starting with `.` are skipped, and so is a path longer than
    the system takes (NuttX's `CONFIG_PATH_MAX`, 256 bytes). Any other error in reading the card
    ends the scan, and the old index stays.
  - Audio is recognised by extension: mp3, m4a, m4b, aac, flac, ogg, oga, wav, amr and awb. The
    SGOLD's RAM boot leaves out flac, ogg and oga.
  - An `.mp4` is a song if it has sound and no picture track (`tags_sound_only`, which reads the
    headers of its atoms). The index remembers the others, so that a new or changed file is opened
    once; one that couldn't be read is looked at again by the next scan.
  - `.m3u` and `.m3u8` files become playlists.
- **Incremental:** a file whose path, size and mtime match the old index is copied from it without
  being opened. Only its folder image is re-checked, so a `folder.jpg` added later is picked up.
- **Folder images:** the first of `cover.jpg`, `folder.jpg`, `front.jpg`, `albumart.jpg`,
  `cover.jpeg`, `folder.jpeg`, `cover.png`, `folder.png` and `front.png`. They are used when a file
  has no embedded picture.
- **Failed for now:** a song that couldn't be read (a read error), or whose picture couldn't be read
  or stored (no memory, no room for the pack), is marked `MDX_TF_RETRY`, and the next scan reads that
  file again. A picture that can't be decoded isn't tried again until the file changes.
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
  allocator). It decodes at the smallest of its M/8 scales whose crop still covers the player size,
  so a 2000×2000 cover decodes at 250×250. A progressive cover's coefficients must fit in 1.5 MiB
  (about 700×700 at 4:2:0) with 1.5 MiB of the heap to spare. A cover that is still over 1024×1024
  pixels after scaling, and CMYK covers, are left out.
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

**Fitting a picture to a screen** (`mediad/image.h`): `mdi_fit_file(path, w, h, bg, out)`
decodes a JPEG or PNG with the same code into a w×h RGB565 buffer, centre-cropped to the screen's
aspect (area-averaged down, nearest neighbour up), compositing transparency over `bg`. It runs
in the caller's thread; the UI uses it once when a wallpaper is set and keeps the result. Its
limits are its own: files up to 4 MiB; a JPEG is decoded at the smallest 1/1–1/8 scale that still
covers the screen, turned upright by its Exif orientation as it is written out (no second buffer),
and that must be at most 2048×2048 pixels (a 4000×3000 photo decodes at
500×375); PNG up to 800×800 (lodepng holds the whole image, about 5 MiB for the
largest RGBA one). `mediatool fit` and `test_library.Fit` check the crop on the host. What these
decoders refuse (other formats, larger progressive or CMYK JPEGs, larger PNGs) goes to the
[picture decoders](pictures.md), decoded to the cover size, then cropped the same way.

**Budget:** `thumb_pack_budget` (default 4 MiB). Past it, new covers are stored without the player
size (`mask` 3); the player then shows the next smaller size (`fw89_media_cover`).

**LVGL's decoders** aren't used: `services/` may not include LVGL (architecture §2), its JPEG
decoder is built without the scaling that keeps big covers cheap, and its lodepng is tied to LVGL's
allocator and file calls. The UI reads RGB565 from the pack and needs no decoder, so nothing is in
the image twice.

## Pictures

`services/mediad` also holds the picture decoders behind `mediad/picture.h` and the SDK's
`fw89/picture.h`, used by the Pictures viewer and wallpapers: [pictures.md](pictures.md).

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
  `MEDIAD_PE_FAILED` and skipped, and playback stops after a whole lap of failures without a song
  that played.
- **Persisted:**
  - `queue.m3u8` holds the paths, so it survives a new index. Its second line names the folder if
    files of one are in it ("A folder as the queue", below). Without an index that opens (damaged,
    or of another version) it is loaded after the first scan, as it is after a read error. Until then
    nothing is saved over it, unless the user makes or clears a queue.
  - `queue.state` and `queue.state2` hold the play order, position, current path, shuffle and repeat.
    They are written in turn and in place, and end with a number and a checksum: the newer whole one
    counts. On a full volume each removal and rename takes seconds, and a switch-off doesn't wait
    that long.
  - Both are written at `mediad_destroy` and by `mediad_save_state`, the glue's job
    ("Saving", below). After a restart, `mediad_resume` plays from the saved position.
  - The two files are written one after the other. A state whose current path isn't the song at its
    place in the queue is another queue's (a power cut came between them): the order is then the
    list's, from that song if the queue has it, else from the start.
- **Power cuts** (D28): every other file in the cache directory is replaced through lib/safefile, and
  `mediad_create` first finishes any rename a cut interrupted. lib/safefile removes the target
  before renaming (`rename()` never replaces one, D28), so a cut can leave only `<file>.tmp`; it is
  taken when it is whole: `library.idx` must open (`mdx_open`), `thumbs.pack` must have its records
  up to the end of the file, and `queue.m3u8` must end with the comment line `#FW89-QUEUE-END` (written only in this file; players
  skip it as a comment). Any other `.tmp` is removed. Saved playlists (`mediad_queue_save`) are
  written the same way but not recovered: they are on the card. `test/host/media/test_mediad.c` cuts
  every step of each of these updates.

### A folder as the queue

`mediad_play_file(path)` plays a file at once, and the sound files beside it become the queue:
what Files, the terminal and every app do with `fw89_media_play_file`. The library has no part in
it: files it doesn't have, or hasn't scanned yet, play too, and MIDI files and `.srt` tones, which
it leaves out. The folder and a library view replace each other as the queue. Everything above
(order, shuffle, repeat, gapless, skipping, saving) is the same code for both, and keys, headsets and
the terminal reach it by the same requests.

- **What is in it** (`src/folder.c`): the names in the folder that `tags_sound_name` takes, which
  `fw89_file_kind` asks too. `.srt`, MP4 and 3GP files are opened to tell a tone from subtitles and
  sound from a video (`tags_sound_only`). Folders inside it aren't entered, names with a dot
  first are left out, and the order is that of Files (`tx_collate`). Past `queue_max` the files around the
  opened one stay. The list is the folder as it was when the file was opened.
- **Ids:** a file has an id with `MEDIAD_FILE` set. It counts up with each folder, so an old
  one names nothing. The index's ids can be in the same queue ("Play next" of a library song), and a
  scan leaves the files' ids alone.
- **Reading:** in steps of 10 ms on mediad's thread, between requests and before a scan's steps
  (`mediad_step`). Each name goes to its place in the sorted list as it is read. Until the end the
  queue is the opened file alone and its place is unknown (`pos` is `MDX_NONE`). Next, Previous, the
  song's end or its failure count as steps then, and are taken from the opened file once the
  list is there. What changes the queue reads the rest first. 2,000 files on an MMC card take
  about 0.6 s in the emulator (EL71 and S75, at host speed).
- **Tags and covers:** for the current song mediad takes the library's entry, else the file's tags
  (`lib/tags`), then its picture or the folder's (as the scan does, `src/cover.c`), decoded 500 ms
  after the start at the earliest. `MEDIAD_EVT_NOW` is sent again after each. The next song's are
  read ahead. A cover that isn't in the pack stays in RAM and is never written there.
- **Readers:** names, tags and that cover are in memory behind a mutex that is never held during
  file access. `mediad/folder.h` reads them from any thread, as `index.h` and `thumbs.h` read the
  index. `mediad_song_now` answers for both kinds of queue: Bluetooth's AVRCP shows it on a headset's
  or a car's display.
- **Damage and loss:** a file that can't be opened is passed over. If its folder is gone too, the
  queue stops there. When the card goes out while the folder is read, the reading starts again once it is back.
- **After a restart** the queue comes back from `queue.m3u8` with all files, also without a card
  or an index, and without reading the folder again (`#FW89-FOLDER:`). If the phone went off during the reading, it is
  read then (`#FW89-UNREAD:`).
- **Memory** (host, `test_folder`): 98 KB for 2,000 files with names of 40 characters, 107 KB while
  they are read: 12 bytes a file and its name. 41 KB more for a cover outside the pack (9 KB at the
  compact sizes).

## Bus API

Messages are `struct mediad_msg` (msg.h). Each is at most 56 bytes, which leaves 8 for lib/bus's
header in a 64-byte message (static_assert).
- **Ids:** messages carry ids. Names, paths, years and covers are read from the index and
  the pack with the read-only readers in `index.h` and `thumbs.h`, and those of a folder's files
  from `folder.h`.
- **A path** goes to mediad in parts of 44 bytes (`PATH`).
- **Generation:** the index's generation changes with every scan. A client that sees
  `MEDIAD_EVT_LIBRARY` reopens the index.

| Request | Payload → reply |
|---|---|
| `STATUS` | → generation, tracks, files scanned so far, scanning |
| `RESCAN` | start a scan; while one runs, the service queues another after it (the core alone answers `EBUSY`) |
| `COUNT`, `PAGE` | view, parent, offset, n → total and up to 9 ids |
| `QUEUE_SET` | a view (with parent) becomes the queue; play from offset |
| `PATH` | a part of a path and its offset |
| `PLAY_FILE` | the path's `mdx_path_hash`, so that two clients' parts don't mix (`EBUSY`) → as `NOW` |
| `QUEUE_ADD` | track id; at the end, or after the current track (`flag`, "Play next") |
| `QUEUE_ADD_VIEW` | view, parent; all its tracks, at the end, or after the current track (`n` 1). What the queue has no room for is left out |
| `QUEUE_REMOVE`, `QUEUE_JUMP` | position in play order |
| `QUEUE_CLEAR`, `NEXT`, `PREV` | – |
| `SHUFFLE`, `REPEAT` | flag |
| `PLAY`, `STOP` | resume the current track where it stopped; stop there |
| `LEGACY` | `flag`: set or read the legacy encoding |
| `NOW` | → generation, track, position, length, elapsed ms, state, shuffle, repeat |
| `QUEUE_SAVE` | name (NUL-terminated, under 48 bytes, no `/`, not starting with `.`; an empty queue is refused) → `<playlist_dir>/<name>.m3u8` |

`QUEUE_SET`, `QUEUE_JUMP`, `NEXT`, `PREV`, `PLAY` and `PLAY_FILE` answer `ESOUND` while the sound is
in use ("Opening a track", below).

Views are the ten `enum mdx_view` values. In addition, `MEDIAD_V_QUEUE` (32) lists the queue in
play order, `MEDIAD_V_PLAYLIST_TRACKS` (33, with the playlist id as parent) a playlist, and
`MEDIAD_V_ARTIST_TRACKS` (34, with the artist id) the artist's albums one after the other, each whole.
Events: `MEDIAD_EVT_LIBRARY` (new generation) and `MEDIAD_EVT_NOW` (track, what is known of it, queue or
mode changed). The type numbers are in lib/bus's registry (`bus/types.h`).

## Memory and speed (host)

The heap is measured by mediad's counting allocator (`mediad_mem_stats`), which covers mediad and
both decoders. Stacks and static data are not included.

| Measure | Result |
|---|---|
| Resident with a 5,000-track index and a 5,001-entry queue (`test_mediad`) | **43,512 bytes** (target ≤ 512 KiB). The index stays in the file; the queue is 8 bytes per entry. |
| Index builder peak, 5,000 synthetic tracks | 514,064 bytes. During a scan it is the biggest user: tracks 52 bytes each, strings, and the views while writing. |
| Peak during a full scan of a generated 5,000-track card (`mediatool scan`) | 597,232 bytes (583 KiB): the builder plus one JPEG cover decode (about 100 KiB of 16-bit sums at 128 px, plus the 40 KiB output). The scan is transient. |
| Index file size | 559 KB (5,000 synthetic tracks), 608 KB (5,000-track generated card) |
| Pack | 40,780 bytes per cover at the regular density (36², 52² and 128² RGB565 plus a 12-byte record header), 8,820 at the compact one; 128 distinct covers = 4.4 MB (the budget dropped the player size of the last ones) |
| Full scan, host, ASan build | 1,001 files in 100 ms; 5,001 files in 362 ms (tmpfs, small files) |
| Cover decode peak (`mediatool cover`, the 40 KiB output included) | JPEG: 164 KB for 2000×2000 and 166 KB for 4000×3000 baseline (any size: libjpeg-turbo keeps MCU rows), 956 KB for a 500×500 progressive one (its coefficients). PNG: 348 KB for 200×200 RGB, 796 KB for a worst-case 256×256 RGBA; a larger PNG is refused after 24 bytes |

## lib/text, lib/path and the bus

- **Text:** lib/tags and mediad use `lib/text` (`text/text.h`): `tx_append_utf8`,
  `tx_guess_8bit` (the "Latin-1 that is really UTF-8" rule), `tx_utf8_next`, `tx_collate` and
  `tx_fold`. The Files app (`folder` screen: "sorted by name with numbers in order") uses the
  same `tx_collate`.
- **Paths:** `md_path_normalize` is `path_normalize` from `lib/path` for absolute paths.
- **Bus:** the message types are `MEDIAD_REQ_*` (0x0301–0x0314) and `MEDIAD_EVT_*` (0x0340, 0x0341)
  in lib/bus's registry (`bus/types.h`). `struct mediad_msg` is the payload of a bus message (at
  most `BUS_PAYLOAD_MAX`, 56 bytes); its `type` repeats the bus header's. Events go to
  `BUS_TOPIC_MEDIA`.
- **Settings:** the legacy encoding (`TAGS_LEGACY_LATIN1` or `TAGS_LEGACY_CP1251`) is the
  daemon's (`mediad/daemon.h`), in the `SETTINGS_NS_MEDIA` namespace "media": `legacy`, and
  `index_legacy`, the encoding of the last complete scan. `MEDIAD_REQ_LEGACY` sets it (`u.item.flag`
  0 or 1) or reads it (`MEDIAD_LEGACY_GET`); a change starts a scan that reads every file again
  instead of reusing the index (`mediad_set_legacy`), and a start whose `index_legacy` differs
  does the same, so a scan cut short by a restart is finished. Settings > Language sets it
  (`FW89_SYS_LEGACY_CP1251`). Thumbnail sizes come from
  the generated theme, never from literals: the defaults in `mediad_config_default` mirror
  tokens.json only so the host tests can run.

## The service

`services/mediad/src/daemon.c` (`mediad/daemon.h`) runs the core on target. `fw89_main` starts it
after audiod, at priority 90 (below the UI's 100), with a 16 KiB stack.
- **Roots and cache:** `/card`, `/data/music` and `/data/Sounds` are indexed into
  `/data/fw89var/cache/mediad` (`library.idx`, `thumbs.pack`, `queue.*`). Playlists are saved in
  `/data/music`. Covers are packed at the theme's three sizes (`ui_cover_sizes`): 36/52/128 px on
  the EL71 and 22/28/56 px on the S75.
- **Scanning:** at start, on `MEDIAD_REQ_RESCAN`, and when storaged reports a card mounted or
  removed. One `mediad_scan_step` runs whenever no request is waiting.
- **A card that drops out:** after `STORAGED_EVT_REMOVED` no scan runs for `CARD_BACK_MS` (20 s):
  storaged probes for a lost card for about that long, and a scan without it would take its songs out
  of the queue. If the card is mounted again the scan starts at once, and one that is running starts
  over. If not, its songs leave the library and the queue when the time is up. Until then they are
  still listed.
- **The queue waits for its card.** A song on a card that is out, or that a PC has, stops the queue
  where it is, at its song and position; one damaged song is skipped. Play then says "No memory
  card" until the card is back, and goes on there afterwards. Next still reaches the songs of the
  phone.
  - storaged may tell after songs have failed already. So the glue remembers for `LOST_MS` (10 s)
    where the first one did, and `STORAGED_EVT_REMOVED` puts the queue back there.
  - Before the card's songs leave the queue it is saved, and that file is kept (`queue_held`)
    until something else is played or queued. The first scan that finds its song again loads it.
- **The player:** the glue backs `mediad_player_ops` with audiod. Play opens slot 0 and preload
  opens slot 1 (gapless). It remembers the number of the track it opened and ignores audiod's events
  about any other track. So a replaced track's late events, or a file another client opened, don't
  move the queue. A TRACK event with a higher number (they may wrap) is another client's track and
  stops the queue: the track stays, its position goes back to 0.
  - Another client's stop has no track number. The glue asks audiod whether it has a track at all; if
    not, the queue stops and keeps the track and the last position reported.
  - When audiod ends without a preloaded track (after a skip, for example), the glue resumes
    the next track itself.
  - An open that fails is reported as `MEDIAD_PE_FAILED` after the request returns, one file
    between two messages: mediad answers during a run of damaged ones.
  - Play/pause from the UI goes to audiod directly; mediad follows audiod's events.
  - `MEDIAD_REQ_PLAY` resumes the queue's current track where it stopped. Up on the idle screen
    and the media key use it.
  - `MEDIAD_REQ_STOP` stops playback where it is: the glue reads the position from audiod
    first (audiod's stop forgets it), stops audiod, and the queue keeps the track and that
    position for `MEDIAD_REQ_PLAY`. A store write uses it to release the codecs package
    (D111).
- **Opening a track:** mediad answers nothing while audiod opens a file: its calls to audiod
  wait for the reply. So a request that sets the queue is answered first, and its opens run
  after the reply.
  - The track itself opens at once: the sound starts as soon as it can.
  - **The sound is in use** (a call, a ringing alarm or call, a recording: `AUDIOD_FLAG_BUSY`): a
    request that would start a song is refused with `ESOUND` before the queue changes. If audiod
    refuses the open itself, also at the change to the next song, the queue stops at that song. It
    doesn't count as a failure, so no song is skipped.
  - A MIDI file can't play during a screen recording that mixes in the phone's sound
    (`AUDIOD_FLAG_NO_MIDI`). A request that chose one answers `ESOUND` too, but the queue has changed
    by then and stops at that song.
  - The next track's preload waits `PRELOAD_AFTER_MS` (500 ms) after the last change. A later
    play or stop drops it.
  - Preloading right after the open would make every request mediad gets meanwhile wait for both:
    1–2 s on the owner's S75.
  - Before a PC takes the card (`STORAGED_EVT_LEAVING`) the glue stops a queue whose song or
    preloaded song is on it, and drops a preload from it that is still waiting. If the track is another client's, whose path mediad doesn't know, it
    stops audiod when any file on the card is open (`storaged_card_in_use`).
- **Saving:** the queue is saved when it changes while nothing is playing, on pause and stop,
  and every 60 s while playing, with the position. Except for a stop, that waits until nothing was
  asked of mediad for 2 s: on a full volume a save takes seconds, and the UI waits for the answer to
  a key's request. The state is written on a thread of its own (`src/writer.c`), which ends
  after it, so requests are answered during the write; only a new list is written by the service. `queue.m3u8` is written only when the list
  changed.
- **Events:** `MEDIAD_EVT_LIBRARY` after a scan writes a new index, and `MEDIAD_EVT_NOW`. The UI
  turns them into `FW89_EV_MEDIA`, and the SDK reopens the index.
- **Quiet:** the service prints only failed scans (`mediad: scan …`). The emulator tests fail on
  asynchronous lines, so `fw89 media status|now|rescan|all N|next|prev|resume|stop` (builds)
  asks over the bus.

### Emulator results (`test/emu/player_test.py`)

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
    stereo. The cause isn't known; the test asks for 0.93 there.
- The S75's band-pass loudspeaker graph is followed only roughly by a 64-tap fit on music, so
  the S75 check is 0.9 (the samples are there, in full and in order). audiod_test checks that
  graph with noise in its passband.

## Open

- The pack's budget is 4 MiB on every phone.
- The scan time of 1,000 files on a card hasn't been measured.
