# FW89 UI design

The written reference for the UI tasks (T4.2, T5.4, T6.x). The interactive page is the visual
reference: where this text and the page differ, the page wins.

| What | Where |
|---|---|
| Mockup page (works from the file alone) | [mockups/index.html](mockups/index.html) |
| Published copy (private artifact) | https://claude.ai/artifact/SAE2CoPcxzJSTNiCti7ufA (version `1796574778-1d23`, draft 1) |
| Design tokens (T4.2 generates the LVGL theme from them) | [tokens.json](tokens.json) |
| Icons | [assets/icons/phosphor/](../../assets/icons/phosphor/) |

**Status: draft 1, waiting for the owner's approval (D9).** The coordinator records the approval
as a decision, with the page version.

## Using the page

Open `mockups/index.html` in a browser. Both phones run the same state: the S75 (132×176,
`compact`) and the EL71 (240×320, `regular`), each at 1:1 and 3×.

- Keys are the emulator's (pmb887x-emu `docs/usage.md`): arrows, Enter (centre), F1/F2
  (softkeys), F3 (Send), F4 or Esc (END, hold for power), F5 (MUSIC), F6 or P (PLAY_PAUSE),
  F7 (PTT), F8 (CAMERA), Backspace (C), digits, `*`, `#` (or `/`), `+`/`-` for volume, H for the
  headset button. The numpad rows map as in the emulator (7 8 9 = 1 2 3). The keypad beside the
  phones does the same with the mouse; holding a button is a long press (700 ms).
- *Hardware* switches the charger, the memory card and the EL71 slider, and sets the battery level
  (10 % shows the low-battery warning, 3 % the shutdown countdown).
- Controls at the top: phone theme (dark/light), interface language (English/Russian), main menu
  (list/grid), zoom (3×/2×), pixel grid on the 3× view.
- *Every screen* lists all screens at 1:1 on both phones; clicking one loads it on the bench.
  Each has a stable link, `index.html#<id>` (the ids are in the table below).
- *Fit check* renders every screen at both sizes in English and Russian and measures all fixed
  interface text. Draft 1: 216 renders, nothing clipped.

**Rebuilding the page:** the fonts, icons and tokens are embedded between `@generated` markers.
After editing `tokens.json` or the icon list, run

```sh
python3 tools/ui/mockup_assets.py                       # icons and tokens
python3 tools/ui/mockup_assets.py --phosphor DIR \      # also re-copy icons from the package
    --noto 'NotoSans[wdth,wght].ttf' --noto-jp 'NotoSansJP[wght].ttf'   # and re-subset fonts
```

Font work needs `pip install fonttools brotli`. The CJK subset holds only the characters the page
uses, so re-run with the fonts after adding CJK sample text.

## Conventions

- **Softkeys:** left is *Options* (or the confirm action, such as Done, where a screen has no
  options); the centre key does the main action, shown as an icon in the middle of the softkey
  bar; right is *Back* or *Cancel*.
- **END:** back one level, like the right softkey; on the idle screen it does nothing. Holding
  END anywhere opens the power-off confirmation; when the phone is off it switches it on.
- **Media keys work everywhere,** also while the keypad is locked: volume (with an overlay),
  PLAY_PAUSE and the headset button (short: play/pause, hold: next track). Outside the player a
  toast confirms play/pause. MUSIC (EL71) opens Now playing and goes back on the second press.
  CAMERA, PTT and Send do nothing in v1.
- **Keypad lock:** hold `#` on the idle screen, or auto-lock after the set time. While locked,
  any other key shows the overlay "Keypad locked, hold # to unlock" with a progress bar that
  fills during the hold. On the EL71, closing the slider locks (a setting) and opening it
  unlocks.
- **Lists:** wrap around at both ends; scroll by whole rows; a 2–3 px scroll bar on the right and
  a position counter (`3/10`) in the header when the list is longer than the screen. Digits 1–9
  open rows directly in the main menu, Library and Settings.
- **Text that may not fit:** fixed interface text must fit (the fit check enforces it). Names
  from data (file names, tags, paths) end in an ellipsis and scroll sideways when their row is
  focused (28 px/s, 1.2 s pause at each end; LVGL `LV_LABEL_LONG_SCROLL`-style). Tag values are
  shown as stored, never translated.
- **Overlays** (system-modal layer of the app manager): dialogs are centred, options menus are
  bottom sheets, toasts and the volume overlay sit above the softkey bar. A dialog's actions are
  on the softkeys. The scrim is `scrim` from the tokens.

## Screens

Ids are the page's links (`index.html#id`). "Keys" lists what each screen adds to the
conventions above.

### Boot and idle

| Id | Screen | Keys |
|---|---|---|
| `boot` | Logo, "FW89", version, progress line | – |
| `idle` | Status bar (no clock), big clock (Noto Sans Condensed), date, card status line, now-playing widget (cover, title, artist, elapsed time, progress, play/pause and next icons), softkeys Music / menu icon / Files | Centre: main menu. Left softkey: Now playing (Library when nothing is queued). Right softkey: Files. Up: play/pause. Left/Right: previous/next. Down: Now playing. Hold `#`: lock |
| `idle-paused` | Paused and charging (status bar shows both) | as idle |
| `idle-empty` | Nothing queued, no card: the widget shows "Nothing playing / Up plays all songs", the card line "No memory card" | as idle |

### Main menu

| Id | Screen | Keys |
|---|---|---|
| `menu` | **List (proposed):** Music, Files, Settings, each with a 28/40 px icon tile and a live status line (playing song, free space) | Up/Down, centre opens, 1–3 open directly |
| `menu-grid` | Grid, for comparison only | joystick in two columns |

Why a list at 132×176: a three-column grid cell is 41 px wide, too narrow for "Настройки" at the
10 px label size; even the two-column grid on the page clips it by 1 px (the fit check reports
it), and it shows only four items per screen. A list row gives each label about 90 px, carries a
status line, and scrolls when loadable apps arrive after v1.

### Player

| Id | Screen | Keys |
|---|---|---|
| `now-playing` | Cover (56/128 px; a placeholder note when there is no art), queue position, format and bitrate, shuffle and repeat icons (accent when on), EQ preset; title (scrolls), artist, album; progress bar, elapsed and total time | Centre: play/pause. Left/Right: previous (restart after 3 s) / next. Up/Down: volume. Left softkey: options. 1: Library. 2: Queue |
| `now-playing-volume` | Volume overlay (15 steps), and a song without cover art | – |
| `player-options` | Options sheet: Library, Queue, Shuffle (On/Off), Repeat (Off/All/One), Equalizer, Go to album, Song info. Shuffle and Repeat change in place | Up/Down, centre or left softkey chooses, 1–9 |
| `equalizer` | Curve of the focused preset over 60 Hz–14 kHz; radio list Flat, Bass, Treble, Vocal, Rock, Pop, Jazz, Classical | Moving previews; centre keeps; Back restores |
| `song-info` | Label/value rows: title, artist, album, year, genre, track, length, format, tag type, cover source, file path, size | Up/Down scroll; long values scroll sideways |
| `library` | All songs, Artists, Albums, Genres, Folders, Playlists, Queue, each with a count | centre or 1–7 |
| `artists`, `albums`, `album`, `genres`, `folders`, `playlists`, `all-songs` | Lists: artists with album and song counts; albums with cover thumbs, artist and year; album tracks with numbers and lengths; genres with counts; folders with paths; playlists; all songs with artist and length | Centre plays from the focused song (the list becomes the queue). Left softkey on songs: Play, Play next, Song info |
| `queue` | Numbered queue, the current song marked with a play icon in the accent colour | Centre plays the song. Left softkey: Remove from queue, Clear queue |
| `library-empty` | Empty state: "No music yet. Copy songs to 4:\Music or 0:\Music" | – |

### File manager

| Id | Screen | Keys |
|---|---|---|
| `files` | Drives: Phone 0:\ and Memory card 4:\ with free space and a usage bar; "Not inserted" when the card is out | Centre opens |
| `folder` | Folders first (accent folder icon, item count), then files (type icon, size), sorted by name with numbers in order. Shows Latin, Cyrillic and CJK names | Centre: open folder, play audio (the folder becomes the queue); other files: "No viewer in v1" toast. Left softkey: options. Back: up one level |
| `file-options` | Play/Open, Copy, Move, Delete, Rename, Info, New folder (only New folder in an empty folder) | as options sheets |
| `copy-to` | Destination picker: path line, "Up one level", sub-folders only; at the top level the two drives | Centre/Right: open folder. Left: up. Left softkey: Copy here / Move here. Right softkey: Cancel |
| `progress` | Progress dialog: file being copied, bar, "2 of 3", percent, bytes done/total | Right softkey: Cancel. Ends with a toast ("3 files copied") |
| `delete` | Delete confirmation: name, size (and file count for folders), "This can't be undone." | Left softkey: Delete. Right softkey: Cancel |
| `rename`, `rename-latin`, `new-folder` | Multi-tap editor, see below | see below |
| `symbols` | Symbol table (6 columns) over the editor | Joystick, centre/left softkey inserts, Back closes |
| `file-info` | Name, type, size (with bytes), length for audio, file count for folders, modified, location | scroll |
| `folder-empty`, `no-card` | Empty states: "Folder is empty / Options → New folder"; "No memory card / Insert a card to see its files" | – |
| `toast` | Toast above the softkey bar | – |

**Multi-tap editor** (rename and new folder):
- *Header:* the title and the input-mode pill: `Abc`, `abc`, `ABC`, `123` (Russian letters:
  `Абв`, `абв`, `АБВ`).
- *Field:* three lines, accent border. The name has a blinking cursor; the letter being chosen is
  underlined on a tinted background. The extension is kept and shown dimmed after the cursor; it
  can't be edited.
- *Below the field:* the alphabet (`EN`/`RU`) and a length counter out of 255 (FAT long names).
- *Candidate strip:* while a key is cycling, all its characters, with the current one
  highlighted. Otherwise a key legend: `#` Mode, `*` Symbols, `0` Space, `C` Delete.
- *Keys:*
  - 2–9: letters. A press within 1 s cycles to the next one; a pause or another key commits.
  - 0: space, 0. 1: `. , - _ ! ' ( ) & @ 1`.
  - `#`: Abc → abc → ABC → 123. Hold `#`: English ↔ Russian letters.
  - `*`: symbol table. C: delete the character before the cursor; hold C: clear.
  - Left/Right: move the cursor (and commit). Up/Down: to the start or end.
  - Left softkey or centre: save. Right softkey: cancel.
- *Letters:*
  - English: 2 `abc2äàáâåæç`, 3 `def3éèêë`, 4 `ghi4íìîï`, 5 `jkl5`, 6 `mno6ñóòôöø`, 7 `pqrs7ß`,
    8 `tuv8úùûü`, 9 `wxyz9ý`.
  - Russian: 2 `абвг`, 3 `деёжз`, 4 `ийкл`, 5 `мноп`, 6 `рсту`, 7 `фхцч`, 8 `шщъы`, 9 `ьэюя`.
- *Sentence case:* `Abc` capitalises the first letter and the one after `. `, `! ` or `? `.
- *FAT names:* the 1 key and the symbol table leave out the characters FAT forbids
  (`\ / : * ? " < > |`). Saving refuses an empty name and a name already in the folder,
  ignoring case.

### Settings

| Id | Screen | Keys |
|---|---|---|
| `settings-list` | Sound, Display, Date and time, Language, Keypad lock, About; each row shows its value | centre or 1–6 |
| `settings-scrolled` | The same list scrolled to the end (scroll bar and counter) | – |
| `sound` | Media volume and Tones (15-step bars), Key clicks (toggle). The volume keys change Media from anywhere | Up/Down choose, Left/Right change, centre toggles |
| `display` | Brightness (5 steps, applied at once), Backlight → timeout list | Left/Right brightness; centre on Backlight |
| `backlight` | 10 s, 15 s, 30 s, 1 min, 2 min, 5 min | centre chooses |
| `date-time` | Date ›, Time ›, 24-hour clock (toggle), Time zone (UTC offset) | centre edits; Left/Right on time zone: ±30 min |
| `date`, `time` | Field editors: the focused field is in the accent colour with carets above and below; the weekday follows the date | Up/Down change, Left/Right move between fields, digits type a field, left softkey or centre sets, right softkey cancels |
| `language` | Interface: English, Русский (switches at once). Tags without encoding: Latin-1 or Windows-1251 (mediad's legacy-encoding setting) | centre chooses |
| `keypad-lock` | Lock automatically: Never, after 30 s, 1, 2 or 5 min; EL71 only: "Lock on close" for the slider | centre chooses |
| `about` | Logo, version; device (EL71 or S75, PMB8876), build, free space on both drives, battery voltage and level, Licenses › | scroll |
| `licenses` | Every component and its license, plus "DSP startup code: from this phone's flash" | centre opens the text |
| `license-text` | Scrolling license text with a scroll bar | Up/Down scroll 3 lines |

### Power

| Id | Screen | Keys |
|---|---|---|
| `power-off` | Dialog "Switch off? Playback stops and files are saved." | Left softkey: switch off. Right softkey: Cancel |
| `shutdown` | Dimmed logo, "Switching off…", the current step (Saving files, Stopping audio) | – |
| `charging` | Phone off, charger in: clock, battery with the level in green, percent, "Charging" or "Charged", "Hold ⏻ to switch on" | Hold END: switch on |
| `low-battery` | Dialog at 10 %: "Battery low. 8 % left. Connect the charger." | Left softkey: OK |
| `battery-empty` | Dialog at 3 %: "Switching off in N s", counting down, then shutdown; plugging in the charger cancels it | – |
| `keypad-locked` | Keypad-lock overlay with the unlock hint | Hold `#`: unlock |

Common elements (status bar states, softkey bars, toast, volume overlay, list rows normal and
focused) are also shown on their own in the page's *Common elements* section.

**Status bar**, left to right:
- the clock (not on the idle screen, which has a big one);
- play or pause while something is queued;
- a lock while the keypad is locked;
- the memory card while one is inserted;
- on the EL71, the battery percentage;
- the battery icon: 5 levels, red with a warning sign at 10 % and below, green with a bolt while
  charging.

## Look

- **Theme:** dark by default, light as a variant; both are in `tokens.json`. One accent, a coral
  (`#FF6A3D` dark, `#D2461F` light).
- **Focus:** a full-width accent bar with `onAccent` text and icons. Secondary text on it is 78 %
  opaque.
- **Wallpaper:** the idle screen's is a dark gradient with a coral glow and faint rings in the
  bottom left corner. In the firmware it is an image, not drawn.
- **Covers:** in the mockup they are drawn shapes standing in for embedded art. Songs without art
  get a neutral placeholder with a note icon.
- **Type:** two densities, `compact` and `regular`:

  | Style | compact | regular |
  |---|---|---|
  | caption | 10/12 | 13/16 |
  | body | 12/15 | 16/20 |
  | title | 13/16 | 17/22 |
  | headline | 16/19 | 22/27 |
  | clock | 34, condensed | 60, condensed |

  Bold styles are SemiBold 600.
- **Sizes:** status bar 14/20, header 18/28, softkey bar 16/26. List rows 21/35 (one line) and
  32/49 (two lines); these fill the list area exactly (6 or 4 rows on the S75, 7 or 5 on the
  EL71). Icons 10–32 and 14–56. The rest is in `tokens.json`.

## Icons: Phosphor (MIT)

[Phosphor Icons](https://github.com/phosphor-icons/core) 2.1.1, MIT. FW89 uses two weights:
`bold` for line icons (lists, softkeys, empty states) and `fill` for status icons, transport
controls, folder icons and focused tiles. The 72 icons in use are vendored in
`assets/icons/phosphor/` with their license and `PROVENANCE`.

Why Phosphor over the other allowed sets:
- **Tabler (MIT) and Lucide (ISC)** are outline icons with a 2 px stroke at 24 px. At the 10–14 px
  sizes the S75 needs, that stroke becomes a 1 px hairline, which a 4 bpp LCD renders grey and
  fuzzy. Neither has a matching filled set for status icons.
- **Material Symbols (Apache-2.0)** come as a variable font: each weight, fill and optical size
  has to be rasterised separately.
- **Phosphor** ships plain SVGs in six weights of the same shapes, so lines and fills match. It
  has everything v1 needs: equalizer, queue, playlist, shuffle, repeat-once, vinyl record,
  microphone stage, five battery levels plus charging and warning, file types.
- **One gap:** Phosphor has no SD-card icon. The `sim-card` shape (a card with a cut corner)
  stands for the memory card.

## Fonts: Noto (OFL-1.1)

| Font | Use | Source | Subset in the page |
|---|---|---|---|
| Noto Sans (variable, weight 400–700, width 75–100) | All text. Width 75 (Condensed) only for the idle clock | google/fonts `ofl/notosans/NotoSans[wdth,wght].ttf`, commit `8b0a1d0f5983c89bc2b93f1b5fb55f9e252744b5`, SHA-256 `bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d` | Latin, Latin-1, Latin Extended-A, Greek, Cyrillic, general punctuation, arrows, `€ № ™ −`: 78 KB WOFF2 |
| Noto Sans JP (variable, weight 400–700) | CJK fallback for tags and file names | google/fonts `ofl/notosansjp/NotoSansJP[wght].ttf`, commit `66a36c8c94b1a5d992ee4e7f392fccfe4945767c`, SHA-256 `c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f` | only the 23 CJK characters of the sample content: 7 KB |

The license texts are in [mockups/licenses/](mockups/licenses/) (Noto Sans: Copyright 2022 The
Noto Project Authors; Noto Sans JP: Copyright 2014-2021 Adobe, Reserved Font Name "Source",
which FW89 does not use).

### For T4.2

- The UI needs these glyphs beyond letters: `← → ↑ ↓` (editor hints), `« » № €` (symbol table),
  `…`, `–`, `·`, `×`. The power symbol in "Hold ⏻ to switch on" is the `power` icon, not a glyph.
- CJK at the 10 px caption size (artist lines on the S75) is at the edge of legibility; see the
  open questions.
- The condensed clock needs only digits, `:`, `AM`, `PM`.

## Open questions for the owner

1. CJK at 10 px on the S75: keep it, or let CJK fall back to 12 px there?
2. Should END go straight to the idle screen instead of back one level? The brief says back.
3. Is the light theme worth its cost in v1, or should it wait?
