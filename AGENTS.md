# Ground rules

These rules bind everyone who works on FW89, people and agents. Task agents also read
[BRIEF.md](BRIEF.md). The reasons behind each rule are in [doc/decisions.md](doc/decisions.md).

## Code and licenses

- FW89's own code is C17, MIT licensed, with an `SPDX-License-Identifier: MIT` line in every
  source file. Host tools are Python or TypeScript, whichever fits the job.
- Dependencies are chosen permissive first: MIT, BSD, Apache-2.0, zlib, CC0, OFL for fonts. GPL
  code is used only when nothing permissive exists, and only after the owner agrees. Every
  dependency is listed in [THIRD_PARTY.md](THIRD_PARTY.md) with its license; the same change that
  adds one adds its row.
- No Siemens, BenQ or Infineon code or data is ever committed. This includes the DSP startup
  stream, fullflash images, EEPROM contents and the `.inc` DSP streams in bsp/unit/dsp/hle. Such
  data is read from the user's own fullflash at build time.
- Reverse engineering is facts only. Studying the stock firmware (Ghidra project /es89/EL71) for
  hardware facts is allowed: init sequences, register values, timing, command formats. Every fact
  is written up in `doc/hw/` with the addresses it came from. Code is written from those
  write-ups. Decompiler output is never transcribed into FW89.
- The Ghidra projects live in `/workspace/ghidra-projects/`, one directory per project:
  `es89` (/EL71, the SE89 dump, served by GhidraMCP through `/workspace/ghidra-load/start-mcp.sh`),
  `fid-EL71` (/EL71), `EL71` (EL71 v45 and other programs), `S75v47`, `S75-w2182diag` and `S66`.
  Raw-byte searches over the stocks go through `tools/re/`.
- A function that is definitely identified gets a name in the Ghidra project, so later sessions
  find it by name instead of by address. "Definitely" means the evidence is in hand: callers,
  callees, the registers or data it touches. The name says what the function does, in the stock's
  own style where it is known (`PASIC_ClickControl`, `l1_apply_cipher_mode`, `dsp_start_tch26`),
  and the address and evidence go to `doc/hw/` next to the name. A guess stays `FUN_…`. An
  existing name is reused, not renamed. The project is saved after naming, so the names persist.
  On `es89` this goes through the server's rename and save tools; on another project, through a
  headless run that saves.
- **Every board and chip the stocks support, and hardware mods.** FW89 starts and works on every
  board revision a supported phone's stock accepts, and with every chip (flash, panel, backlight
  path, PMIC…) that any supported phone's stock supports, also fitted to another phone, as long
  as FW89 can drive it. What is accepted is matched on capability and comes from the stocks
  through an extractor in `tools/re/` whose `--check` compares it with the board data
  ([doc/stock-analysis.md](doc/stock-analysis.md)), never from one emulator profile or one
  handset.
- When a hardware sequence isn't understood, follow the stock firmware's sequence exactly. Running
  a stock routine (copied from the user's fullflash at build time) is a temporary last resort,
  listed in `doc/stock-code.md` with what would replace it (D19).
- Comments only where the intent is not obvious from the code.

## Layering

Only `os/` may include NuttX headers. Only `hal/` and the NuttX chip port touch hardware
registers. `apps/` sees only `sdk/include/fw89` and POSIX. The full table is in
[doc/architecture.md](doc/architecture.md#layers); `scripts/check.sh` enforces it.

## Flash safety

- The stock bootcore is never rewritten.
- **Kept regions:** BCORE (the bootcore), EELITE and EEFULL (EEPROM) are never written. The image
  tool checks that they are byte-identical to the base fullflash and refuses to write otherwise.
  Only the owner allows an exception. There are two, both saved the stock's way at run time
  ([doc/hw/eefull-write.md](doc/hw/eefull-write.md)):
  - the E71's AFC sub-range, EEFULL 5436 +0x12 ([D130](doc/decisions.md));
  - the AFC learning's sums, EEFULL 5439 +0x34, 16 bytes ([D137](doc/decisions.md)), in the NSG
    layout (EL71, E71, S68, C81) and the S75's SG layout ([D132](doc/decisions.md)), never on the S66.
- **The rest of the flash is FW89's,** laid out by the board overlays. The stock partition layout
  is not followed ([D8](doc/decisions.md)).
- Real hardware is touched only by the owner or with the owner present. Every task is done and
  accepted in the emulator first.

## Emulator

- Testing is done in pmb887x-emu, on a copy of the user's fullflash. The original files are
  never written.
- One image per screen size and build type, with every feature: no build variants (D66, D84). A
  test runs on the debug image unless it is about the release one.
- **One emulator for everything:** `/workspace/pmb887x-emu-latest/build` (upstream master,
  whose boards come from hwdb; the coordinator updates it from git), the default of
  `tools/emu/emu.py`. Don't set `PMB887X_EMU` to another build to make a test pass. A difference
  between emulator builds is an emulator gap, not a reason to rerun elsewhere.
- Iterate quickly: build the board you changed and run the tests that cover the change. No run
  longer than a few minutes in the middle of the work.
- **`scripts/check.sh` without a flag starts every phone once** (`phone-smoke`); the full check is
  `CHECK_FULL=1`, and `CHECK_FULL=all` adds the SGOLD tests on every phone
  ([doc/testing.md](doc/testing.md#checks)).
- **Task agents never run the full check,** and don't rerun main's failures to show
  they aren't theirs. They run lint, the host tests their change touches, and the emulator tests
  that cover the change (`CHECK_TESTS=…`), then hand off.
- **The coordinator runs the full check (`CHECK_FULL=1`; before a release `CHECK_FULL=all`) once per handed-off branch,** after the agent has
  finished, on the branch merged with current main. Failures go to a new task agent, which
  reruns only the failed tests (`CHECK_TESTS`, `CHECK_BOARDS`), never the full check. Screenshot
  goldens are regenerated in that step too
  ([doc/testing.md](doc/testing.md#checks)). After the merge the coordinator runs
  `scripts/save-layout.sh` on main and commits what it changes; branches leave `sdk/slots.txt` and
  `sdk/layout/` alone ([doc/image-layout.md](doc/image-layout.md#recording-the-places)). Without it
  `scripts/check.sh` fails on main and `tools/kit.py` makes no install files.
- Every emulator acceptance test is one `emu_test` line in `scripts/check.sh`. The tests run in
  parallel: each takes `--board`, `--name` and `--no-build`, builds nothing shared (shared
  inputs go into `emu_prepare`), writes only its own files and judges time by the phone's clock,
  not the host's, or is marked `--alone`
  ([doc/testing.md](doc/testing.md#emulator-tests-in-checksh)).
- Emulator bugs and missing hardware models are not worked around. Write the problem up in
  `doc/emu-gaps/` with a minimal reproducer, say so in your report, and stop work on that item.
  Do not send patches or reports to the emulator or bsp projects yourself: the owner forwards
  them.

## Disk space

The disk is shared by every task and fills quickly: emulator runs copy a fullflash and write
traces of hundreds of MB each.

- **Worktrees end with their branch.** A task's worktree is removed once its branch is merged
  (`scripts/worktree-prune.py --remove --delete-branches`; the main tree's post-merge hook runs
  it after every merge). A worktree that must outlive its branch's merge is locked with
  `git worktree lock --reason "…"`. Never delete a worktree with `rm -rf`, and never remove
  another task's worktree.
- **Run folders are temporary.** Delete `build/run/<name>` as soon as its logs have been read;
  keep only what a report or an emu-gap needs, copied to `tmp/` or `doc/`. Turn on traces
  (`--trace-io`, `-d`, `-D`) only for the run that needs them.
- **Build folders are a cache.** Keep them while builds reuse them: they make rebuilds fast. A
  `build/<name>` folder no build has touched for 2 days (`--build-max-age`) and an emulator test's
  folder untouched for a day (`--run-max-age`) are deleted by the same script, in the main tree
  and in every worktree that isn't locked.
- **Scratch stays inside the worktree** (`tmp/`, `build/`), so removing the worktree removes it.
  Nothing goes into /workspace's top level or into other repositories' trees.

## Documentation

- Documents describe the system as it is now: no history, task numbers or run diaries.
  [doc/README.md](doc/README.md) is the index; a new document gets its line there.
- A change that adds or changes a design decision updates `doc/decisions.md`.
- A hardware fact goes to `doc/hw/`, an emulator gap to `doc/emu-gaps/`, anything else to the
  document of its subject.
- Before each shell command, say in one sentence what it does and why.
