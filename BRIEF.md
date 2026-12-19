# FW89 task agent brief (read fully before starting)

FW89 is an open-source replacement firmware for Siemens phones on the PMB887x baseband. Version 1
is a media player with the phone shell around it, on the EL71 and the S75, in the pmb887x-emu
emulator.

You work on **one task**, named in your prompt, in your **own git worktree**. Other agents work on
other tasks at the same time; at most three run at once.

**Read first:**
1. [AGENTS.md](AGENTS.md): the rules.
2. This file.
3. Your task brief in `doc/tasks/`.
4. The documents the brief points to: usually [doc/architecture.md](doc/architecture.md) and
   files in [doc/research/](doc/research/).

The owner's decisions are in [doc/decisions.md](doc/decisions.md). They are settled: do not
propose to change them in passing. If your task shows that one is wrong, say so in your report
with the evidence.

## Your worktree

- **Setup** (the coordinator may already have done this):
  ```sh
  git -C /workspace/FW89 worktree add -b fw89-<name> /workspace/FW89-wt/<name> main
  ```
  Then run `scripts/worktree-setup.sh` in the new worktree. It fetches the submodules, sharing
  objects with the main tree, and creates `tmp/`. Run `scripts/setup-toolchain.sh` if the
  compiler or `.venv` is missing; each worktree has its own `.venv`.
- **The main tree `/workspace/FW89` is read-only for you.** So are the other worktrees and every
  project outside FW89 (pmb887x-emu, es89, node-sie-*, …).
- **Temporary files** go in your worktree's `tmp/` (gitignored). Never write into `/tmp` or other
  projects.

## Inputs you can use

| What | Where |
|---|---|
| EL71 fullflash (stock v45) | `FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin` |
| S75 fullflash (stock v40) | `FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin` |
| Emulator | `/workspace/pmb887x-emu-latest/build` (upstream master, real flash program/erase times), the default of `tools/emu/emu.py`: leave `PMB887X_EMU` unset (AGENTS.md, Emulator; docs: `/workspace/pmb887x-emu/docs/usage.md`) |
| bsp (board data, registers, validated tests) | `third_party/bsp` after T0.1; before that `/workspace/pmb887x-emu/bsp` |
| Schematics (reference only, never copied into the repo) | `/workspace/reference/schematic/<MODEL>_schem/` (about 50 models; index and readability in `doc/research/schematics.md`). Facts already extracted: `doc/hw/board-el71.md`, `doc/hw/board-s75.md`. `pdftotext -layout` reads the text-based PDFs; confirm pins on rendered crops. Cite page, sheet and net names. |
| Stock firmware in Ghidra | MCP program `/es89/EL71`: the SE89 dump `EL71_2022-01-29_22-45-49.bin` (MD5 45b9ff28…), EL71v45 code with 32 patched 4 KiB code pages, so v45 addresses resolve. Name definitely identified functions and save, as AGENTS.md says; no other changes. The other projects (`EL71`, `S75v47`, `S66`, …) are listed in AGENTS.md; names there go through a headless run that saves. |
| Toolchain | `scripts/setup-toolchain.sh` (from T0.1) installs `arm-none-eabi-gcc`, newlib, CMake and the Python venv. The container doesn't have them by default and sometimes loses packages: rerun the script. |
| Emulator driver | `tools/emu/emu.py` (from T0.2). Before T0.2 lands, run the emulator directly on a copy in your `tmp/`. **Don't run** `/workspace/es89/tools/emu.py`: it writes its run state into es89. |

**Fullflash files are never written.** Every tool works on a copy. Never pass `--rw` with an
original.

## Rules (in addition to AGENTS.md)

**Scope and records**
- **Stay in scope.** Problems outside your task go into your final report, one line each; don't
  fix them.
- **Facts only from the stock firmware.** Anything you learn from Ghidra or a disassembly goes
  into `doc/hw/<topic>.md` with the addresses it came from, before you write code that depends on
  it. Never copy decompiled code.
- **Emulator problems:**
  - Write the problem up in `doc/emu-gaps/<date>-<topic>.md` (template in
    `doc/emu-gaps/README.md`) and name it in your report.
  - Stop work on that item. Don't add workarounds or special cases for the emulator.
  - Don't contact the emulator or bsp projects.
- **Decisions:** if your task requires a design decision the architecture doesn't cover, take the
  simplest option that keeps the layering rules. Record it under "Proposed decisions" in your
  report; the coordinator adds accepted ones to `doc/decisions.md`.

**Code**
- **Style:** C17, `SPDX-License-Identifier: MIT` in every file, and the style in `.clang-format`
  and `.editorconfig` (from T0.1): tabs, 100 columns.
- **Comments:** only where the intent is not obvious.
- **Layering:** keep to the table in [doc/architecture.md](doc/architecture.md#layers).
  `scripts/check.sh` enforces it.
- **No Siemens data in the repo:** no fullflash pieces, DSP streams or EEPROM dumps. Tests read
  them from `FW89_FULLFLASH_*` at run time and skip when the variable is unset.

**Shell, emulator and checks**
- Before each shell command, say in one sentence what it does and why.
- **Emulator instances:**
  - Prefix instance names with your worktree name.
  - Stop every instance you start.
  - Boot both phones when your task touches anything board-specific.
- **Checks:** while working, only the build of the board you changed and the tests that cover
  the change (`CHECK_TESTS="name ..." CHECK_BOARDS=el71 scripts/check.sh build emu`, or the test
  script itself with `--no-build`); nothing that takes more than a few minutes. **Never run
  the full `scripts/check.sh`,** and don't rerun main's failures to prove they aren't yours: the
  coordinator runs the full check after you hand off (AGENTS.md, Emulator). Before handing off,
  run lint, the host tests your change touches and the emulator tests that cover it, and list
  them in your report. Regenerate only the goldens your change alters. check.sh runs up to
  `CHECK_JOBS` jobs at once (default half the cores; `CHECK_JOBS=1` runs one at a time, for
  debugging). doc/development.md, "Checks".
- **Adding an emulator test** is one line in `emu_tests` of `scripts/check.sh`:
  `emu_test NAME BOARDS PATTERN SCRIPT [ARGS...]` (check.sh adds `--board B --name <tree>-NAME-B`;
  log `build/check-emu-B-NAME.log`; `PATTERN` picks the lines it prints). The tests run in
  parallel, so a test takes `--no-build` and builds nothing shared (anything new it needs goes into
  `emu_prepare`), writes only files named after its `--name` or its test (`fw89.py flash --out`),
  and judges time by the phone's clock or output, never by the host's (a test that must compare
  with the host's clock is `emu_test --alone ...` and runs on its own; doc/development.md,
  "Emulator tests in check.sh"). When you merge main, convert other tasks' test lines to this
  format.

## Conventions

These names are fixed so that tasks fit together. If a task introduces one of them, it uses
exactly these names.

| What | Name |
|---|---|
| Build | `python3 tools/fw89.py build --board el71|s75 [--debug]` → `build/<board>/fw89-<board>.img` and `.elf` |
| Emulator flash | `tools/fw89img/fw89img build-flash --board el71 --base $FW89_FULLFLASH_EL71 --image … --out build/el71/flash.bin` (or `python3 tools/fw89.py flash --board el71` from T2.2) |
| Emulator driver | `python3 tools/emu/emu.py start NAME --device siemens-el71 --flash FILE [--serial] [--wav] [--sdcard DIR\|IMG] [--accessory A] [--trace-io CH]`, then `serial`, `key`, `shot`, `script`, `wait`, `mon`, `stop` on NAME |
| Serial pass/fail lines | Debug output that a test matches starts with a fixed tag and is documented in the brief that defines it, for example `FW89 …` (banner), `SDRAM OK`, `HB <n>` |
| All checks | `scripts/check.sh` (tiers: lint, build, host tests, emulator tests) |
| Host tests | `test/host/`, run by ctest |
| Emulator tests | `test/emu/<board>/`; committed goldens in `test/emu/<board>/goldens/` |
| Docs | hardware facts `doc/hw/`, emulator gaps `doc/emu-gaps/`, spike results `doc/spikes/`, UI design `doc/ui/` |
| Board names | `el71`, `s75` (emulator devices `siemens-el71`, `siemens-s75`) |

## Final report (your last message)

1. What you did, and the commits on your branch.
2. How you checked it: commands and results, screenshot or WAV paths.
3. What does not work yet, and why.
4. Emulator gaps written up (file names).
5. Hardware facts written up (file names).
6. Proposed decisions.
7. Problems noticed outside your task, one line each.