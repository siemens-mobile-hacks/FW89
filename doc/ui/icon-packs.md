# Icon packs

An icon pack replaces icons of FW89. Some come with FW89; others are installed from `.7cicons`
files. The format is 7cmOS's (MIT), so a pack made for 7cmOS installs in FW89 as it is.

## Using them

Settings > Appearance > Icons has three groups, each with its own choice:

| Group | What it replaces |
|---|---|
| Applications | apps in the main menu, *Other*, the switcher, *Search* and *Apps*; an app that the pack lacks has FW89's own picture |
| System icons | lists, softkeys, dialogs, and the status bar where no status bar pack has the icon |
| Status bar | the status bar |

Under the list is a preview: some of the group's icons as they would be with the focused pack, those
it lacks included. Centre on a pack uses it at once. *FW89* brings FW89's own icons, back, with [Vinyl](README.md#the-apps-pictures-vinyl) for the applications, and so do deleting
the pack in use and Settings > Reset settings.

Options installs a file, and shows (a pack that another one completes names it under *Needs*), exports or deletes a pack. The image's packs can't be deleted or
replaced by a file. Centre on a `.7cicons` file in Files opens the same installer; the pack is then in
use.

## FW89's packs

| Pack | Look | Groups | Licence |
|---|---|---|---|
| Fluent Emoji | flat, coloured | applications | MIT |
| Lucide | thin lines in the text's colour | all three | ISC, MIT |
| Pixelarticons | pixel art in the text's colour | all three | MIT |
| Tango | shaded, coloured, of the 2000s | applications, system icons | public domain |

- They are in the list of a fresh phone and after Reset settings, on every board with the full UI. The
  S66's RAM image leaves them out, as it needs its memory for the heap.
- An icon the set has no fitting picture for is FW89's own: Tango has none for Converter, Countdown,
  SIM menu and Stopwatch, Fluent Emoji none for SIM menu and USB drive, Pixelarticons none for SIM
  menu.
- Lucide's and Pixelarticons' batteries have at most three bars: one up to 50 %, two up to 80 %, three
  above. Pixelarticons has no battery being charged and no airplane. The status bar shows a pack's battery only
  while Settings → Appearance → Status bar → Battery % is *Off* or *Beside the icon*: the number in the icon needs FW89's own.
- They have the sizes of the image's screen only, so one exported from a 132x176 phone has small
  pictures on a 240x320 one.

7cmOS's nine Nokia sets aren't among them. They can be made into files with its own script:

```sh
python3 assets/icons/nokia/review.py /tmp/review.html --packages OUT    # in 7cmOS's sources
```

## The file

A ZIP file with `manifest.json` and square PNGs in `icons/`:

```json
{
  "schema_version": 2,
  "id": "demo.shapes",
  "type": "application_icons",
  "name": "Shapes",
  "version": "1.0",
  "author": "Ada",
  "license": "MIT",
  "fallback": "7cmos.tango",
  "monochrome": false,
  "resources": {
    "app.org.7cmos.settings": { "24": "icons/24/settings.png", "40": "icons/40/settings.png" }
  },
  "animations": {
    "app.org.7cmos.settings": {
      "40": { "fps": 8, "frames": ["icons/40/s1.png", "icons/40/s2.png", "icons/40/s3.png"] }
    }
  }
}
```

| Field | Rule |
|---|---|
| `schema_version` | 1 or 2; version 1 has no animations and no 48 and 96 pixels |
| `id` | letters, digits, `.`, `_`, `-`, with a dot inside; 63 bytes at most; not `builtin.…` |
| `name`, `version` | required; 95 and 31 bytes at most |
| `type` | `application_icons`, `system_icons` or `statusbar_icons` |
| `fallback` | the pack that has the icons this one lacks; it must be installed first and be of the same type. 7cmOS's `builtin.…` ids stand for FW89's own icons |
| `monochrome` | the pictures are masks, drawn in the colour of the text around them |
| `resources` | icon to size to file. Sizes: 12, 14, 16, 20, 24, 28, 32, 40, in application packs also 48 and 96 |
| `animations` | application packs only: 2–12 frames at 6–12 a second, played once when the icon gets the focus in the main menu, each frame for 1/`fps` of a second |

Limits: 16 MiB and 4096 files, 128 KiB a file, 2 MiB of decoded pictures (3 bytes a pixel, 1 when
`monochrome`), 32 installed packs. Paths that leave the archive, links, encrypted or repeated entries,
and repeated JSON names are errors.

### Icons and sizes

A picture is never scaled. The largest one that fits is drawn, centred:

| Place | 240x320 | 132x176 |
|---|---|---|
| Main menu | 40 | 24 |
| Lists, *Other*, *Apps* | 20 | 14 |
| Softkeys, the switcher | 16 | 12 |
| Status bar | 14 | 12 |
| Empty screens, the lock | 56 | 32 |

- **Applications:** `app.org.7cmos.ID` or `app.ID` with FW89's id of the app, `_` written as `-`;
  `app.` and the package's name for one whose name has a dot (the name alone, with `-` for `_`, is
  taken too); `menu.extras`, else `menu.folder`, for *Other*. An app whose 7cmOS counterpart has
  another name takes that one's picture if it has none of its own: Messages `sms`, Apps `store`, SIM
  menu `sim-services`, Gallery `pictures`, Speed dial
  (`speeddial`) `contacts`.
- **System and status bar:** `system.NAME` and `status.NAME` with the names in
  [ICONS](../../assets/icons/phosphor/ICONS), such as `system.trash` and `status.battery-high`. The
  filled variant of an icon has the same key.

An icon that no pack in the chain has is FW89's own.

## How it works

| Part | Where |
|---|---|
| Reader of the file, without the UI | `ui/theme/icon_pack.c` |
| Installed packs, the choice, the pictures in memory, drawing | `ui/theme/icons.c` |
| Settings' screens | `apps/settings/icon_packs.c` |
| FW89's packs | `assets/icons/packs`, `tools/ui/icon_packs.py`, `ui/icon_packs.cmake` |
| Calls for FW89's own apps | `fw89/system/icon_packs.h`; `fw89_row.app` in `fw89/ui.h` for a list of apps |

- **FW89's packs are files, too,** of the default package `icons`: `/app/share/icons/ID.7cicons`, read
  where they are in the flash ([../apps-store.md](../apps-store.md#app-the-packages-as-files)); in a RAM
  boot `/rom/ID.7cicons`. Their ids start with `fw89.`, such as `fw89.tango.apps`. FW89's pack goes before
  an installed one with the same id.
- **The package can't be read while the store writes,** and may be installed or removed at any time. The
  UI pins its library (`ui/theme/icons_package.c`) to learn when it is there again, and then loads the
  packs in use anew if they changed or a picture couldn't be read. Until then FW89's own icons are shown.
- **The package has another file, `large.icons`:** FW89's own icons at the hero size that the image
  lacks ([Adding an icon](README.md#adding-an-icon); the format is in `tools/ui/gen_large_icons.py`).
  They are read and kept in memory like a pack's pictures, but aren't a pack: no list shows them.
- Installed files are `/data/fw89var/settings/icons/ID.7cicons`, as they came. The choices are the
  settings `icons_apps`, `icons_system` and `icons_status` in the namespace `system`.
- **Installing decodes every picture first,** so a broken one is found before the pack is used. That
  takes about 11–14 s for 250 pictures in the emulator with a build, in steps with a progress
  dialog that can be cancelled.
- **Pictures are decoded when first drawn.** They stay in memory while something shows them; up to
  96 KB (32 KB on 132x176) of others are kept for the next screen. The file is open only while one
  is read, so a pack never keeps a volume busy.
- **The preview reads its pack** once the focus has rested on the row for 120 ms, one picture at a time
  between the keys, and shows them together. Until then the last pack's stay.
- **An animation's frames are decoded one by one, each when it is due,** the first as the icon gets the
  focus. A frame that comes late doesn't delay the next ones. One that can't be read, or takes longer
  to read than it is shown, ends the animation, and the still picture returns.
- `ui_icon()` keeps its label and draws the picture over it, so layout doesn't depend on the pack.
  Without a pack nothing is added.

### Making FW89's packs

[packs.toml](../../assets/icons/packs/packs.toml) names, for each set and group, the set's picture for
an icon of FW89, and the sizes of each screen. Beside it each set has its SVGs as they came, `LICENSE`
and `PROVENANCE`.

```sh
tools/ui/icon_packs.py --vendor SET DIR    # copies the named SVGs from the set's unpacked package
tools/ui/icon_packs.py --render SET        # draws them into the sheets SET/PIXELS.png
tools/ui/icon_packs.py --check
```

The sheets are committed and the build cuts the packs from them. So it needs no SVG renderer
(`--render` does: `rsvg-convert`), and every machine makes the same packs. How a set is drawn is its
`style`:

- **`colour`:** averaged down, and enlarged a little into the picture's margin.
- **`line`:** moved by parts of a pixel to where its lines are sharpest.
- **`pixel`:** only at 1/2, 1 and 1 1/2 times its 24 pixels, where every line has one width; centred in
  the size's square.

The sheets have every system icon at the hero size too; a pack gets it for the icons that FW89 draws
so large ([Adding an icon](README.md#adding-an-icon)).

To add an icon or a set: name it in `packs.toml`, then `--vendor` and `--render`. A new set also needs
its rows in `THIRD_PARTY.md` and `tools/licenses/licenses.toml`. A picture that says something else than
FW89's icon is worse than FW89's own.

Tests: `ui.icon_pack` reads valid, broken and randomly damaged files, and every picture of the image's
packs; `ui.icon_packs_check` compares `packs.toml` with the SVGs and sheets; `ui.icons` walks the
screens with the image's packs and those of `test/ui/icons` (drawn by `make.py` there); `ui.icon_art`
checks when an animation's frames are decoded and drawn, packages' keys, what the image's packs refuse,
the package's large icons, and what Reset settings leaves; `test/emu/themes_test.py --icons` installs from the card, chooses packs
of the image, and restarts.
