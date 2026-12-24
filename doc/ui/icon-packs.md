# Icon packs

A `.7cicons` file replaces icons of FW89. The format is 7cmOS's (MIT), so a pack made for 7cmOS
installs in FW89 as it is.

## Using them

Settings > Display > Icons has three groups, each with its own choice:

| Group | What it replaces |
|---|---|
| Applications | apps in the main menu, *Other*, the switcher and *Apps* |
| System icons | lists, softkeys, dialogs, and the status bar where no status bar pack has the icon |
| Status bar | the status bar |

Options installs a file, and shows, exports or deletes an installed pack. Centre on a `.7cicons` file
in Files opens the same installer. An installed pack is used at once; *FW89* in the list brings
FW89's own icons back, and so do deleting the pack in use and Settings > Reset settings.

FW89 has no other packs built in. 7cmOS's nine Nokia sets can be made into files with its own script:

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
| *Other* | 40 | 28 |
| Lists, *Apps* | 20 | 14 |
| Softkeys, the switcher | 16 | 12 |
| Status bar | 14 | 12 |

- **Applications:** `app.org.7cmos.ID` or `app.ID` with FW89's id of the app, `_` written as `-`;
  `app.` and the package's name for one whose name has a dot (the name alone, with `-` for `_`, is
  taken too); `menu.extras`, else `menu.folder`, for *Other*. An app whose 7cmOS counterpart has
  another name takes that one's picture if it has none of its own: Messages `sms`, Apps `store`, SIM
  menu `sim-services`, Gallery `pictures`, Speed dial `contacts`.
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
| Calls for FW89's own apps | `fw89/system/icon_packs.h`; `fw89_row.app` in `fw89/ui.h` for a list of apps |

- Installed files are `/data/fw89var/settings/icons/ID.7cicons`, as they came. The choices are the
  settings `icons_apps`, `icons_system` and `icons_status` in the namespace `system`.
- **Installing decodes every picture first,** so a broken one is found before the pack is used. That
  takes about 11–14 s for 250 pictures in the emulator with a debug build, in steps with a progress
  dialog that can be cancelled.
- **Pictures are decoded when first drawn.** They stay in memory while something shows them; up to
  96 KB (32 KB on 132x176) of others are kept for the next screen. The file is open only while one
  is read, so a pack never keeps a volume busy.
- **An animation's frames are decoded one by one, each when it is due,** the first as the icon gets the
  focus. A frame that comes late doesn't delay the next ones. One that can't be read, or takes longer
  to read than it is shown, ends the animation, and the still picture returns.
- `ui_icon()` keeps its label and draws the picture over it, so layout doesn't depend on the pack.
  Without a pack nothing is added.

Tests: `ui.icon_pack` reads valid, broken and randomly damaged files; `ui.icons` walks the screens with
the packs of `test/ui/icons` (drawn by `make.py` there); `ui.icon_art` checks when an animation's
frames are decoded and drawn, packages' keys and what Reset settings leaves;
`test/emu/themes_test.py --icons` installs from the card and restarts.
