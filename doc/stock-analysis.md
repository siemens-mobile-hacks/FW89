# Stock analysis per phone

What a board accepts and how it drives its hardware comes from that phone's stock firmware, read
over the owner's dumps by a tool, not from one emulator profile or one handset. This page is the
procedure for a new topic, phone or stock version.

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
| Hardware check (straps, mobile type, stock ID) | `tools/re/stock_hwid.py` | boardgen `R65` | SGOLD checked; SGOLD2 reported only ([hw/sgold-hwid.md](hw/sgold-hwid.md)) |
| Flash chips the stock supports | `tools/re/stock_flash.py` | overlay `[detect] flash`, boardgen dies | every dump checked; boards by layout and command set ([hw/flash-chips.md](hw/flash-chips.md)) |
| Backlight path (which switch starts VBOOST, master, PWM order) | `tools/re/stock_light.py` (trace-based: the EL71/E71 choice is initialised data, [hw/backlight.md](hw/backlight.md) fact 2) | overlay `[light]`, boardgen R65 boards | checked on every stock that reaches light-on in the emulator. Of 79 distinct SGOLD dumps: 71 VBOOST_EN, none LED2, 8 not classified (no light-on within 45 s, an emulator start timeout, or a first light-on at the user's level 1 with 07 outside the 50 ms window) |
| An SGOLD stock's restart: the watchdog's hand-over, flash bus, clocks and reset | `tools/re/stock_restart.py` (runs the stock in the emulator; `--code` executes its reset routine and FW89's in Unicorn, optional) | `hal_scu_reset()` of the image and the updater | all 16 phones the same ([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart)) |
| How an SGOLD stock tells a headset from a cable: its code table, pins, edges and waits | `tools/re/stock_accessory.py` (runs the table routine in Unicorn, optional; `--run` records the stock in the emulator) | `platform/accessory/accessory_sgold.c`, by `test_accessory_sgold` and the emulator test `sgold-accessory` | all 16 phones the same, but the CF75 refuses a stereo headset ([hw/sgold-accessory.md](hw/sgold-accessory.md)) |
| What an SGOLD stock measures with, its vibrator and its loudspeaker's route | `tools/re/stock_measure.py`, `stock_speaker.py` (runs the stock in the emulator) | hashes of the S66's routines; boardgen `R65_SPEAKER` | every SGOLD board ([hw/sgold-board-facts.md](hw/sgold-board-facts.md)) |
| How loud an SGOLD stock plays: its volume steps and the DSP's filter | `tools/re/stock_volume.py` (simulates the stock's routing script) | boardgen `R65_SPEAKER`, `R65_SPEAKER_DSP`, `R65_SPEAKER_FILTER` | every SGOLD board; two old versions differ ([hw/sgold-board-facts.md](hw/sgold-board-facts.md) fact 37) |
| What a firmware sends to its panel for given display straps | `tools/re/stock_panel.py` (runs the stock, or FW89, in the emulator) | the two runs' words, compared by `test/emu/sgold_panels.py` | the stocks' runs in [hw/sgold-small-panels.md](hw/sgold-small-panels.md) |
| When an SGOLD stock reduces the panel in the dark, how often it sends the panel's registers again, and the words of both | `tools/re/stock_panel_rest.py` (from the code; `--run` in the emulator) | boardgen `R65_PANEL_REST_TICKS`, `R65_PANEL_REFRESH_TICKS`, `test_sgold_panel_lists`, `test/emu/sgold_panel_rest.py` | all 16 SGOLD boards ([hw/sgold-small-panels.md](hw/sgold-small-panels.md#the-panels-reduced-mode)) |
| Which camera sensors an SGOLD stock looks for and everything it tells them; its camera functions next to FW89's | `tools/re/stock_sgold_camera.py`, `sgold_camera_compare.py` (runs both in Unicorn, optional) | hashes of the tables; the build makes siecamera's scripts from the owner's dumps; `test_sgold_camera_compare` | the 14 SGOLD boards with a camera ([hw/sgold-camera-sensors.md](hw/sgold-camera-sensors.md)) |
| Bootcore service hook (header address, boot key in EELITE) | `tools/re/stock_bootsvc.py` | `FW89_HOOK` in the tool, kept in step with `platform/power/bootsvc.c` and, on SGOLD, `os/start/start.S` | checked on every phone: header 0xA0080100 on the SGOLD phones and the S75, 0xA008FE00 on the EL71, E71 and S68; EELITE at 0xA0FE0000 or 0xA0020000 on SGOLD, 0xA0040000 on SGOLD2 ([hw/uart-boot.md](hw/uart-boot.md) facts 20-31) |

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
headless. The `S66` project was analysed without the wiki's options. The extractors work on the
dumps alone and need no project.
