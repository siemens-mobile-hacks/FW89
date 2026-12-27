# Colour schemes

FW89's colours come from a colour scheme with a dark variant, a light variant or both. The schemes,
their tokens and the `.7cscheme` file format are those of 7cmOS's Theme Engine 2.0 (MIT), so a file
made for 7cmOS installs in FW89 and resolves to the same colours. Icons are a choice of their own:
[icon-packs.md](icon-packs.md).

## Using them

Settings > Display > Appearance > Color scheme lists the built-in schemes and the installed ones, and a toggle for the
light variant. Options installs a file, and shows, exports or deletes an installed scheme. Centre
on a `.7cscheme` file in Files opens the same installer.

- **Trial:** colours of a file can make the phone unreadable, so an installed scheme is shown for
  15 s first. Without *Keep* the scheme before it returns, also after a restart. END counts as
  Cancel.
- **A new version of the scheme in use** goes through the same trial. Its file replaces the old one
  only on *Keep*; until then it is in RAM.
- **Deleting** the scheme in use applies FW89's own.
- **Settings > Reset settings** applies FW89's own scheme and leaves the installed ones.
- **Export** writes the original file, unknown tokens included, to the chosen folder.

## Built-in schemes

| Id | What it is |
|---|---|
| `builtin.fw89` | FW89's own look, the default (`tokens.json`) |
| `builtin.mint`, `blue`, `violet`, `amber` | 7cmOS's four older schemes |
| `builtin.nordic_mint` and eight others | 7cmOS's designed schemes (`themes/palettes.json`) |

The first five are *plain*: secondary text on the focus bar is the text colour at 78 %, unavailable
rows are half opaque, and the status bar has no background of its own. The others take tokens for
these.

## The file

UTF-8 JSON, 64 KiB at most:

```json
{
  "schema_version": 1,
  "id": "user.terra",
  "name": "Terra",
  "version": "1.0",
  "author": "FW89",
  "license": "MIT",
  "description": "Clay and sand.",
  "inherits": "builtin.nordic_mint",
  "common": { "accent.muted": "#D6ECDB" },
  "variants": {
    "light": { "surface.primary": "#F6E6BC", "statusbar.background": "#F6E6BCE0" }
  }
}
```

| Field | Rule |
|---|---|
| `schema_version` | 1 |
| `id` | `user.` and lower-case letters, digits, `-`, `.`, `_`; 47 bytes at most |
| `name`, `version` | required; 99 and 31 bytes at most |
| `author`, `license`, `description` | optional; 99, 63 and 239 bytes at most |
| `inherits` | a built-in scheme; `builtin.base` or no field means `builtin.nordic_mint` |
| `common`, `variants` | token to colour; at least one of `dark` and `light` in `variants` |

Colours are `#RRGGBB`. `dialog.scrim` and `statusbar.background` also take `#RRGGBBAA`. Repeated
keys, bad colours and another `schema_version` are errors. Unknown tokens are kept and reported.

A file that inherits `builtin.fw89` works only in FW89: 7cmOS has no such scheme.

A token's colour is the first of these: the variant, `common`, the parent's own value, the token it
falls back to ([themes/tokens.json](themes/tokens.json)), the parent's base colour.

Check a file on the PC, contrast included:

```sh
.venv/bin/python tools/ui/theme_check.py my.7cscheme
```

## What FW89 doesn't draw

These tokens are accepted, and `fw89_theme_lookup()` returns them, but nothing in FW89 shows them:

- the clock's own colours (`idle.*`), which FW89 draws in the text colours;
- the player's controls (`media.*` except the album placeholder and the home widget's progress),
  which use the base colours;
- `terminal.ansi_*`, `list.selection.border` and the pressed states of controls and softkeys.

Settings has no preview pages and no "create a
copy"; the trial takes the preview's place.

## How it works

| Part | Where |
|---|---|
| Reference model of the resolver, and the check | `tools/ui/theme_model.py`, `tools/ui/theme_check.py` |
| Built-in palettes, generated | `tools/ui/gen_theme.py` |
| JSON reader and resolver on the phone | `ui/theme/scheme.c` |
| The scheme in use, the installed ones, the trial | `ui/theme/schemes.c` |
| Settings' screens | `apps/settings/themes.c` |
| Apps' calls | `fw89/theme.h`; for FW89's own apps `fw89/system/theme.h` |

- UI code names a colour by its role (`UI_C_LIST_SELECTION_BACKGROUND`); the colours of the scheme in
  use are one array. `ui_theme_serial()` changes with it and invalidates what is drawn from colours:
  the wallpaper's tint and the boot image.
- Installed files are `/data/fw89var/settings/themes/ID.7cscheme`, 64 at most. The choice is the
  setting `theme` in the namespace `system`: `user.terra/light`. If it can't be loaded at the start,
  FW89's own scheme is shown.
- The built-in wallpaper is tinted to the scheme; a user's picture isn't.

Tests: `ui.scheme` compares the phone's resolver with the model on the built-in schemes and on valid
and broken files; `ui.themes` walks the screens; `test/emu/themes_test.py` installs a file from the
card and restarts.
