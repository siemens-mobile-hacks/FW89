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
| Emulator | `PMB887X_EMU=/workspace/pmb887x-emu/build-fresh/pmb887x-emu` (docs: `/workspace/pmb887x-emu/docs/usage.md`) |
| bsp (board data, registers, validated tests) | `third_party/bsp` after T0.1; before that `/workspace/pmb887x-emu/bsp` |
| Schematics (reference only, never copied into the repo) | `/workspace/reference/schematic/<MODEL>_schem/` (about 50 models; index and readability in `doc/research/schematics.md`). Facts already extracted: `doc/hw/board-el71.md`, `doc/hw/board-s75.md`. `pdftotext -layout` reads the text-based PDFs; confirm pins on rendered crops. Cite page, sheet and net names. |
| Stock EL71 firmware in Ghidra | MCP program `/es89/EL71` (EL71v45). **Read-only:** no renaming, comments or saving. There is no S75 program; ask the coordinator if you need one. |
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
  script itself with `--no-build`); nothing that takes more than a few minutes. Run the full
  `scripts/check.sh` once before you finish a major change (a merge, a change across layers or
  boards, the task's end): it must pass, or its failures must be explained in your report.
  Regenerate screenshot goldens once, at the end, not while iterating. It runs up to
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

## Committing

- **Branch:** commit on your branch `fw89-<name>` only. Never merge into `main` and never touch
  other branches.
- **Granularity:** small commits, each with a clear message, and generated files together with
  their generator.
- **Message trailer:** every commit message ends with the attribution lines the coordinator puts
  in your prompt (a `Co-Authored-By:` line and a `Claude-Session:` line for the current
  session), for example:
  ```
  Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
  Claude-Session: https://claude.ai/code/session_…
  ```

## Final report (your last message)

1. What you did, and the commits on your branch.
2. How you checked it: commands and results, screenshot or WAV paths.
3. What does not work yet, and why.
4. Emulator gaps written up (file names).
5. Hardware facts written up (file names).
6. Proposed decisions.
7. Problems noticed outside your task, one line each.

## Notes from earlier tasks

(The coordinator adds lessons here as tasks finish.)

- **T0.1:**
  - Never use `--recurse-submodules`: the bsp has its own nested submodule that FW89 doesn't
    need.
  - TypeScript packages pin pnpm 10 with a `packageManager` field (Ubuntu's corepack can't run
    pnpm 12).
  - LVGL bundles FreeType (FTL or GPL-2.0+) and an MPL-2.0 component; both stay disabled in
    `lv_conf.h` (T4.2).
  - `CMakeLists.txt` files need an SPDX line like every other source file.
  - The lint's hash rule covers every file. When a tool extracts a new vendor blob (for example
    the S75 stream in S0.2), add its SHA-256 to `scripts/blob-hashes.txt`.
- **T0.2:**
  - Read `doc/research/emulator-audit.md` before any emulator work.
  - The stock firmware of both phones hangs in its sleep routine about 15–20 s after start
    unless the default `data-cable` accessory is attached
    (`doc/emu-gaps/2026-12-06-sleep-stall-without-data-cable.md`). Keep `data-cable` for
    stock-firmware runs.
  - The stock EL71 locks its keypad after about a minute at idle: start key scripts early, or
    unlock with a long `#` first.
  - `--gdb` always listens on port 1234, so only one gdb session can run on the machine at a
    time. Say so in your report if you hit it; to pick a port, use `-- -gdb tcp:127.0.0.1:PORT -S`
    as T0.4 did.
  - Screenshots of the stock firmware show Siemens graphics: keep them in `tmp/`, never
    commit them.
  - `test/host/` is a standalone CMake/ctest project run by check.sh tier 3; add host tests
    there.
  - The main tree and every worktree need their own `.venv` (`scripts/setup-toolchain.sh`).
- **S0.1** (`doc/spikes/S0.1-nuttx.md`; spike code on branch `fw89-nuttx-spike`, `os/nuttx/spike/`):
  - NuttX 13.1.1 runs unmodified with an out-of-tree ARM926 chip; build with Make and
    `make export`, never NuttX's CMake.
  - Atomics: C11 `<stdatomic.h>` on integer and pointer types only. `atomic_flag`, the
    `__sync_*` builtins and fetch-NAND don't link. NuttX's helpers mask IRQ only, so they are
    not FIQ-safe.
  - `hal/os.h` opaque storage: 48 bytes, aligned to 8 (covers `sem_t` and `mutex_t`).
  - DMA: `hal_dcache_clean` drains the write buffer after `up_clean_dcache`.
  - NuttX compiles without `-nostdinc`, so newlib headers can leak in; the layering lint can't
    rely on include paths alone.
- **T0.3** (approved design, D20/D21):
  - The UI spec is `doc/ui/README.md`; colours, sizes, spacing and timings come only from
    `doc/ui/tokens.json`. Never hard-code them.
  - Approved artifact version `1796576191-bfc8`. Where the page and the README differ (drive
    letters, D17), the README wins.
  - For browser screenshots, `/workspace/web-tools/node_modules/playwright` can be used read-only.
- **T1.1** (`tools/fw89img/README.md`):
  - The command is `tools/fw89img/fw89img`; run `scripts/setup-toolchain.sh` once per tree for
    its node_modules.
  - `boards/<b>.toml` holds the flash map, expected bootcore and DSP stream entry; extend it,
    don't fork it. The header's flash map is 12-byte region entries with numeric ids.
  - `mkimage` writes bytes 0x00–0xFF (trampoline, 0x38 pointer, `CJKT`, header) from the ELF; the
    linker script only reserves the space.
  - Real-flash tests need `FW89_FULLFLASH_EL71` and `FW89_FULLFLASH_S75` set; without them they
    are skipped, so set both before claiming a pass.
  - A dummy-image flash reaches PC 0xA0080100 in the emulator on both phones.
- **S0.2** (`doc/hw/dsp-*.md`, D22):
  - `--trace-io` with the `AMP` channel makes the emulator exit; leave it out.
  - S75 MP3 playback halts the stock firmware in the emulator; use WAV for S75 stock traces.
  - Ghidra addresses in the community DSP docs are for EL71_2022 firmware, not EL71v45: check
    before using them.
  - Stream hashes for both phones are in `scripts/blob-hashes.txt`; the extraction recipe is in
    `doc/hw/dsp-boot.md`.
- **T1.2** (`tools/boardgen/README.md`):
  - Board data comes from `build/<board>/gen/` (`board.h`, `board.c`, `defconfig.fragment`,
    `flashmap.json`), generated by `tools/boardgen/boardgen.py`; never hand-copy bsp values.
  - `enum fw89_key` codes are append-only: they become SDK key codes.
  - ADC `value` in the bsp is the emulator's fake input, not calibration.
- **T5.3:**
  - `.clang-format` is the C style; run it on new C files.
  - Third-party code goes under `third_party/<name>/` with LICENSE and PROVENANCE files plus a
    THIRD_PARTY.md row.
  - Measure heap with a counting allocator and run host tests under ASan and UBSan.
  - Licensing is decision D6, not D5.
- **S0.3** (D23):
  - FW89 DSP code goes in with WRITE_PROG after the BRANCH; PLOAD before it is zeroed.
  - Build DSP code with `dsp/tools/build-teakra.sh` + `dspasm.py`; Teakra aborts on some
    TeakLite-only operands (`dvm`, `icr`, ext registers, register-matrix multiplies).
  - Bare-metal emulator harnesses live in `test/emu/<board>/<name>/` with `run.py` (exit 77 =
    skipped); the lint's register-header exception lists each harness directory.
- **T1.3:**
  - `test/emu/bare_hello.py` is the pattern for emulator acceptance tests (build flash, start
    with `--serial --trace-io GPIO --trace-time`, wait for serial text, fw89img verify).
  - `emu.py wait --serial` regexes don't treat `^`/`$` per line; match `\n` instead.
  - gdb: see `doc/development.md` "Debugging FW89 with gdb"; for a second gdb instance pass
    `-- -gdb tcp:127.0.0.1:PORT -S`.
  - `scripts/check.sh` runs all four tiers now; set both `FW89_FULLFLASH_*` and expect build
    and emu to PASS, not SKIP.
- **T4.1:**
  - Use `lib/text`, `lib/path`, `lib/bus`, `lib/settings`; don't write local stand-ins.
  - Message types and topics are registered in `lib/bus/include/bus/types.h`: each owner has a
    block of 256 numbers written out explicitly (0x05xx is T5.1's decoders); settings namespace
    ids are append-only in `settings.h`.
  - `lib/` may include only POSIX and other `lib/` code (lint `layering-lib`).
  - check.sh tier 3 prints `lib/` line coverage (`scripts/coverage.py`).
- **T2.1:**
  - NuttX images: `tools/fw89.py build --board B [--config nsh|fw89] [--debug]` (T2.2);
    acceptance pattern `test/emu/nuttx_nsh.py --board B [--uptime S] [--ostest] [--idle S]`.
  - Drivers use `hal/include/hal/os.h` (IRQ attach/enable, delays, time, 48-byte opaque
    mutex/semaphore, DMA cache clean that drains the write buffer, logging); `os/bare` and the
    NuttX adapter both implement it. `hal_sem_post` is interrupt-safe.
  - The PMIC watchdog is served from the NuttX tick interrupt; GPTU0 T2A is the tick, STM is the
    clock (it has no interrupt: `doc/hw/timers.md`).
  - Board Kconfig declares every `CONFIG_FW89_*` option from boardgen; add new ones there.
- **T2.2** (`doc/development.md`, "Building FW89"):
  - `tools/fw89.py build|flash|run|clean --board el71|s75 [--debug] [--config fw89|nsh]`;
    release in `build/<b>/`, debug in `build/<b>-debug/`, flashes `flash.bin` /
    `flash-nsh.bin` there.
  - New `lib/*`, `services/*`, `ui`, `apps/*` directories with a `CMakeLists.txt` are picked up
    automatically; `tools/check_includes.py` enforces layering at compile time; FW89 code builds
    with `-Werror` (note `uint32_t` is `unsigned long` on arm-none-eabi: use `PRIu32`).
  - Codec code goes in `third_party/codecs/CMakeLists.txt` (built as ARM) or the
    `FW89_ARM_CODE` list.
  - `fw89_main` lives in `services/init/`.
- **T2.3** (`doc/development.md`, "HAL tests"):
  - Every `hal/` driver gets a suite in `test/hal/suites/<name>.c`, run on both phones by
    `tools/emu/haltest.py --board B [--suite S]` and by check.sh. Add the driver's sources to
    `hal_src` in `os/bare/build.sh`.
  - `os/bare` runs low vectors in ITCM at 0 with real VIC dispatch (`hal/vic.h`); bare waits spin
    without WFI.
  - `hal_usart0_flush` returns at the FIFO level, not when the last bit is out: wait two
    character times before reprogramming USART0.
- **T5.1** (`doc/audiod-decoders.md`; D24):
  - The decoder registry API is `services/audiod/decoder/include/audiod/decoder.h`: backends
    with a rank (`DEC_RANK_DSP` 200 over `DEC_RANK_ARM` 100); a backend returning
    `DEC_ERR_FORMAT`/`UNSUPPORTED`/`CORRUPT` hands the stream to the next one. Output is
    interleaved s16 PCM at the stream's own rate, mono or stereo.
  - Codecs in `third_party/codecs/` build as ARM `-O2 -fwrapv`; pvmp3 and PV aacdec are C++
    without exceptions, RTTI or runtime, and the image links as C. FW89's own code stays C17.
  - Debug images link the decoders through `-Wl,--undefined=dec_register_arm` (top-level
    `CMakeLists.txt`) until audiod calls them; T5.2 removes that.
  - audiod's decoding thread needs a 16 KB stack.
- **T3.2** (`doc/hw/display.md`; D26):
  - `platform/include/platform/display.h`: `display_init`, `display_info`, `display_flush_async`
    (callback on completion) / `display_flush`, sleep, backlight levels 1–5. Buffers are
    little-endian RGB565; the DIF swaps bytes.
  - `platform/` sources are compiled by `os/nuttx/arch/pmb887x/Make.defs` (VPATH + `CHIP_CSRCS`);
    add new `platform/` modules there.
  - Debug commands: register a `fw89 <command>` in `services/init/src/debug_cmd.c`; screenshot
    tests follow `test/emu/display_test.py` (goldens in `test/emu/<board>/goldens/`).
  - No `hal/gpio` yet: the DIF, W2182 and light drivers write pins directly.
- **T3.3** (`doc/hw/keypad.md`; D27):
  - `hal/gpio` (`hal/include/hal/gpio.h`): pin configuration, read/write and SCU external
    interrupts. Use it for new pin work instead of writing pin registers directly.
  - Keys reach userland through `/dev/keys` (`struct input_event`; one queue per open file) and
    carry a **role** from `boards/<board>.toml` `[keys]`; code uses roles, never key names.
  - Board-local headers under `os/nuttx/boards/` must not be named `pmb887x*.h`: the lint treats
    that prefix as a register header.
  - Emulated time runs slower than the wall clock: tests wait for the phone's output, never
    sleep a fixed time.
  - `test/emu/nuttx_nsh.py --idle` fails on any log line in its 5 s idle window after boot.
- **T3.1** (`doc/hw/nor-flash.md`; D28):
  - `/data` is sieffs, the phones' own file system, on the data region (`/dev/data`; D67, D68); `platform/flashmap` hands out only that
    region and panics on any other address. `hal/cfi` runs from SRAM (`-mlong-calls`).
  - **Updating a file on `/data`:** always through `lib/safefile` (`safefile/safefile.h`):
    `safefile_replace` or begin/write/commit to write, `safefile_open` with a validity check to
    read. Never rewrite in place with `O_TRUNC` (D28). Host tests can cut every step with
    `test/host/lib/cut.{c,h}`.
  - NuttX changes go in `os/nuttx/patches/` (D28), never in `third_party/nuttx`.
  - Emulator: `emu.py start --rw` keeps the phone's flash writes in the run copy (without it the
    flash is read-only, so nothing persists across restarts); `fw89.py flash|run --data-dir DIR`
    pre-loads `/data` through `fw89.py mkdata` (`build/tools/mksieffs`). Debug commands `fw89 fs …` and `fw89 rww`.
  - The emulator finishes flash operations instantly and ignores the EBU write-protect bit:
    timing and protection are hardware-only checks.
- **T3.6** (`doc/hw/dsp-*.md`; D29):
  - `platform/dsp`: the DSP boots at start from the stock region (hash-checked); command pipes
    with completion and timeout; mono PCM output (`pcm.c`); `platform/pmic` routing and 16
    volume steps (`platform/include/platform/audio_route.h`). Stereo is not done yet (T5.2).
  - `hal/dsp` and `hal/pmic_audio` hold the register and PMIC sequences.
  - Debug commands `fw89 tone`, `fw89 dsp-info`, `fw89 dsp-power`; audio tests follow
    `test/emu/dsp_test.py` and use `tools/emu/audio.py` (`tone_spans()` finds tone edges and
    dropouts). With `--accessory headset-stereo` serial output still reaches `serial.log`; only
    input is lost.
- **T4.2** (`doc/ui/README.md`, D31):
  - Apps are in the static table of `ui/appmgr`; each has its own screen stack and gets keys by
    role. Only the front screen exists as objects; build screens from definitions.
  - Debug commands: `fw89 ui-state` (current app and screen), `ui-status` (fake battery, card,
    playback until the services publish them), `test-cfg KEY=VALUE`, `ui-alert`, `ui-bench`.
    `/data/fw89-test.cfg` or `/card/fw89-test.cfg` give a fixed clock and no animations.
  - Screenshot walks: `test/ui/*.walk`, compared on the host (ctest `ui.walk.<board>`) and in the
    emulator (`test/emu/uidemo.py`); new screens add shots to a walk.
  - Strings go in `assets/strings/` (English and Russian); `tools/fonts/check_glyphs.py` fails the
    build when a string needs a glyph the fonts lack.
  - Tests wait for `input: END released` and `fw89_main: ui 0` instead of sleeping.
- **T3.4** (`doc/hw/mmci.md`; D25, D32):
  - `/card` is FAT (long UTF-8 names) on `/dev/mmcsd0`, mounted by `services/storaged`, which
    publishes `BUS_TOPIC_STORAGE` events (mounted, removed, error). Subscribe to those instead of
    polling `/card`.
  - Card fixtures: `test/fixtures/card/gen.py` builds the directory card and a 128 MiB FAT32 image
    (long, Cyrillic, CJK names). A directory card keeps nothing the phone writes: write tests use
    an image card. Hot plug: `emu.py mon NAME qom-set /machine/peripheral/SD_SLOT inserted
    false|true`.
  - Debug commands `fw89 card info|sum|raw`, `fw89 fs df [PATH]`.
  - Worktrees need `third_party/lvgl` initialised and `scripts/setup-toolchain.sh` run (fontTools,
    lv_font_conv) since T4.2.
- **S8.3** (D33, D66): telephony is in every image (one app with GSM service and GPRS, D64);
  there are no build variants. Don't touch `third_party/osmocom/`, `services/telephony` or
  `configs/telephony.defconfig` in v1 tasks unless a merge requires it.
- **Flaky idle window:** `hal_log` lines go through syslog and can arrive after the `fw89_main:`
  lines that `printf` wrote later. Tests wait for every boot line they expect before a quiet window.
- **T3.5** (D34; `doc/hw/pmic.md`, `battery.md`, `rtc.md`, `watchdog.md`):
  - All PMIC access goes through `hal/pmic`; never talk to I2C 0x31 directly.
  - Long-running threads that must not hang register with the watchdog (`platform/power`
    watchdog registry) and check in within their timeout; a missed check-in switches the phone off.
  - Debug commands `fw89 power-info`, `poweroff`, `time [set]`, `wdt-hang`.
  - The emulator presses END at every start, including after a reset: tests send one short END
    press first. Trace timestamps are guest virtual time; don't compare them with wall-clock sleeps.
- **T5.2** (D39, `doc/audiod.md`):
  - Play through audiod's bus API (SDK `audio.h` wraps it); never write PCM directly. Any thread
    that writes PCM runs above the UI's priority.
  - Console: `fw89 audio play PATH|pause|seek MS|eq PRESET|vol N|state`; host renderer
    `audiod_render` gives the exact PCM audiod would send.
  - Emulator WAV captures leave out the time the DSP is stopped; compare through
    `test/emu/audiod_test.py`'s helpers, not raw sample offsets.
- **T4.2b** (D35, `doc/ui/README.md` "S75 fonts and icons"): the S75 uses pixel fonts and pixel-art
  icons at native size, 1 bpp. A new icon needs both a Phosphor icon (EL71) and pixel art in
  `assets/icons/pixel/{10,12,14,18,32}.txt` (S75), drawn per size, never scaled. New UI text must fit
  the S75's pixel fonts (`check_glyphs.py`, the mockup's fit check); `ui.noblend.s75` must pass.
- **T7.5** (D38, D42, `doc/ramboot.md`): hardware runs use RAM-boot builds only. Nothing may add
  flash writes outside the phone's FFS volumes (`check_flash_writes.py`, D38 amended 2026-12-11)
  or PMIC writes outside the allow-list; a new PMIC value needs a stock trace in
  `doc/hw/pmic-stock-writes.md` first. `ramboot_test.py` must pass.
- **Process lookups:** never use `pkill -f` or `pgrep -f` with a pattern that also appears in
  your own shell's command line: it matches that shell (and kills it, or a waiter never ends).
  Use saved PIDs or `pgrep -x <name>`.
- **Merges:** after a conflicted merge, commit with `-m` (not `--no-edit`, which keeps git's
  conflict list after the trailer). `git merge` writes its default message without the trailer; use `-m` with the
  trailer lines, or amend the merge commit. The lint refuses unresolved conflict markers.
