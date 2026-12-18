# Stock analysis per phone

What a board accepts and how it drives its hardware comes from that phone's stock firmware, read
over the owner's dumps by a tool, not from one emulator profile or one handset (D84 amendment
2026-12-16). Before this, each new phone met "Invalid HW" or a dark screen first and was fixed
afterwards, one handset at a time. This page is the procedure that avoids it.

## Inputs

| What | Where |
|---|---|
| Clean stock dumps, every supported phone | `/workspace/fullflashes/clean-fullflashes` (`FW89_STOCK_DUMPS`) |
| The owner's own dumps | `/workspace/fullflashes-untracked` |
| Ghidra projects, one per phone | `/workspace/ghidra-projects/<PHONE>` (prepared as in `/workspace/ghidra-load/README.md`, steps 1-10, then auto-analysis) |
| Raw-byte tools | `tools/re/` (`dis.sh`, `arm_xref.py`, `stock_hwid.py`, `stock_bootsvc.py`) |
| Headless Ghidra | `tools/re/ghidra_facts.sh` (read only), `tools/re/ghidra_rename.sh` (names and saves) |

## Per topic: find, extract, check

Each topic that differs between phones gets the same three steps.

1. **Find it once in Ghidra** on one phone: the function, the registers and data it touches.
   Name what is definitely identified (AGENTS.md) and write the facts with addresses to
   `doc/hw/<topic>.md`.
2. **Extract it from every stock with a tool** in `tools/re/`, by a signature that doesn't depend
   on addresses (a message string, a table shape, an instruction pattern), so a new dump or
   phone needs no Ghidra session. The tool prints facts as JSON; it never copies code.
3. **Check the board data against it**: `--check` compares the extracted facts with boardgen's
   tables and fails on any difference. A host test synthesises the pattern (no stock bytes) and,
   with `FW89_STOCK_DUMPS` set, runs `--check` over every dump.

A board then accepts what its stock accepts. A difference found by `--check` is fixed in the
board data before anything is flashed.

| Topic | Extractor | Checked against | State |
|---|---|---|---|
| Hardware check (straps, mobile type, stock ID) | `tools/re/stock_hwid.py` | boardgen `R65` | SGOLD checked; SGOLD2 reported ([hw/sgold-hwid.md](hw/sgold-hwid.md)) |
| Flash chips the stock supports | `tools/re/stock_flash.py` | overlay `[detect] flash`, boardgen dies | every dump checked; boards by layout and command set ([hw/flash-chips.md](hw/flash-chips.md)) |
| Backlight path (which switch starts VBOOST, master, PWM order) | `tools/re/stock_light.py` (trace-based: the EL71/E71 choice is initialised data, [hw/backlight.md](hw/backlight.md) fact 2) | overlay `[light]`, boardgen R65 boards | checked on every stock that reaches light-on in the emulator; 2026-12-17 over the 79 distinct SGOLD dumps of the local fullflash folders: 71 VBOOST_EN, none LED2, 8 not classified (no light-on within 45 s, an emulator start timeout, or a first light-on at the user's level 1 with 07 outside the 50 ms window) |
| Bootcore service hook (header address, boot key in EELITE) | `tools/re/stock_bootsvc.py` | `FW89_HOOK` in the tool, kept in step with `platform/power/bootsvc.c` and its placement | SGOLD checked (header 0xA0080100, EELITE 0xA0FE0000 or 0xA0020000); EL71/E71 checked (0xA008FE00); S75 (0xA0080100) and S68 (0xA008FE00) reported: FW89's 132x176 SGOLD2 image has no hook ([hw/uart-boot.md](hw/uart-boot.md) facts 20-28) |

## Running it

```sh
# All dumps, compared with boardgen
FW89_STOCK_DUMPS=/workspace/fullflashes/clean-fullflashes \
    .venv/bin/python -m unittest -v test_stock_hwid   # in test/host/tools
# One dump, the facts
.venv/bin/python tools/re/stock_hwid.py --check "$FW89_FULLFLASH_S66"
```

A new phone or a new stock version: add its dump, run the checks, then build.

## Ghidra projects

A project for a phone is prepared like `EL71` (`/workspace/ghidra-load/prepare-project.sh`: the
wiki's analysis options, IO region, RAM dump, swilib types and symbols), then auto-analysed
headless. The `S66` project was only imported; it was auto-analysed on 2026-12-16 without the
wiki's options (embedded media on). The other SGOLD phones have no project yet: the extractors
work on the dumps alone, and a project is made when a topic needs one.
