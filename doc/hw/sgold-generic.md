# SGOLD phones without a board (detected-generic)

FW89's SGOLD image (`sgold-132x176`, header id `s66`) carries a
board for every SGOLD model seen in the owner's dumps (boards/images.toml
"phones", tools/boardgen R65). A PMB8875 phone that matches none of them still
starts; hal/src/boot/sgold.c builds its board at the first instruction that
knows the facts, before .data and .bss exist.

1. Matching (hal/src/board/board_match.c): the model string at A0000210 and the
   mobile type, straps & 1F, which the stock requires of that model
   ([sgold-hwid.md](sgold-hwid.md) facts 4-6), a 32 MiB die FW89's NOR driver
   drives on CS0, and a BC65 bootcore of version 0200 or 0202. Straps that read
   differently a few microseconds apart match nothing.
2. Without a match the phone starts as "sgold" on a copy of a template: the
   board with its model, else the first with its mobile type, else the R65
   default (boardgen SGOLD_GENERIC_TEMPLATE, the CX65: the bsp's R65 keypad,
   an S1D13716 in 8-bit mode and an LR38826). Without a die on CS0 FW89 can't be
   running from this flash and the start stops as before.
3. The copy's hardware ID is 0 and, unless the template has its model, its
   phone kind is FW89_PHONE_SGOLD: no S66 battery table, light or card driver,
   and no memory card.
4. Detected on the phone itself and logged: the CS0/CS2/CS3 flash IDs, the
   straps, the model, the bootcore and its version (the "board:" banner line),
   the SDRAM size (the controller probe of hal/src/boot/ebu.c: "ram probed"),
   the PMIC's ID ("light: PMIC ID=") and the display bridge, from its product
   code register 0000 after reset ("generic: bridge register 0000 ="): 706A or
   706B (bits 1-0 are the revision) is the S1D13732. It is in the CX75 and M75
   and, wired otherwise, in the S65 family
   ([sgold-s66-card.md](sgold-s66-card.md) "The bridge's name"), so a template
   with a 16-bit bridge keeps its path. With an 8-bit template, 16 MiB of SDRAM
   means the CX75's wiring and 8 MiB the S65's; no emulator board shows the
   latter
   ([every part probes as 16 MiB](../emu-gaps/2026-12-17-sdram-geometry-never-aliases.md)). Anything else, and a phone whose model has
   a board, keeps the template's path. The panel itself is then found by the straps of that path
   ([sgold-small-panels.md](sgold-small-panels.md)).
5. Assumed from the template and listed in the banner's second line: keypad,
   display path (panel), light and audio. The line also says which board facts
   differ from the template (model or straps, flash, bootcore) and whether the
   straps read unstable.

Example (a CX70 stock renamed X65 in a scratch copy, test/emu/sgold_boards.py):

```
board: sgold image=s66, chip 1a00 rev 05, flash cs0 0089:880d 32M cs2 none cs3 none, model X65, hwid straps 20 (raw 20), bootcore BC65 0200
board: detected-generic from cx65 (same mobile type); differs in model; ram probed; assumed: keypad, display path, light, audio of cx65
```

The storage is the same on every SGOLD phone: the stock's own volumes, found
by their block headers ([sgold-ffs.md](sgold-ffs.md) facts 4-8).
