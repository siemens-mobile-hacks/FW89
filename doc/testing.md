# Testing

How FW89 is checked: the check script and its tiers, lint, the host tests and their fixtures, the
emulator driver, the bare-metal and HAL tests, the UI walks, and debugging in the emulator. Building
images is in [development.md](development.md), the console the tests talk to in
[debug-console.md](debug-console.md).

## Checks

**Work in a quick loop; run the whole suite rarely.** While working, build the board you
changed and run the one or two tests that cover the change, nothing longer than a few minutes:

```sh
python3 tools/fw89.py build --board el71                      # the image (about a minute)
python3 test/emu/settings_test.py --board el71 --no-build             # one test, directly
CHECK_TESTS="settings idle" CHECK_BOARDS=el71 scripts/check.sh build emu   # or through check.sh
```

The coordinator runs `CHECK_FULL=1 scripts/check.sh` once per finished branch merged with current main.
Before a release, run `CHECK_FULL=all scripts/check.sh` to include SGOLD phones
([ground rules](../AGENTS.md)). Rerun only the failed tests
(`CHECK_TESTS="…" CHECK_BOARDS="…" scripts/check.sh build emu`) until they pass. Screenshot goldens
of an intended change are regenerated once, at the end of the work (`--update-goldens` of the tests
involved). After the merge
`scripts/save-layout.sh` records where the images have everything ([image-layout.md](image-layout.md#recording-the-places)).
Repeated runs to measure a rate (a boot loop, ten passes of a flaky test) belong at the
end too, or to a diagnosis that needs them.

```sh
scripts/check.sh               # all tiers
scripts/check.sh lint          # one or more tiers by name: lint build host emu
CHECK_JOBS=1 scripts/check.sh  # one job at a time, in table order (for debugging)
```

**The emulator tier has three levels.** The other tiers are the same in each.

| Level | What runs | On |
|---|---|---|
| `scripts/check.sh` | one start of every phone (`test/emu/phone_smoke.py`, a minute for all twenty once the images are built): the right board and panel, the idle screen, every key and side key, the light's levels, the battery's level, the vibrator, a sound, the menu, an application opened and closed, `/data`, no watchdog gap and the switch-off | every phone |
| `CHECK_FULL=1 scripts/check.sh` | that and every test of the five main phones: **the full check before a merge** | el71, e71, s75, s68, c81 |
| `CHECK_FULL=all scripts/check.sh` | **the release check** including the `sgold-*` tests, the other tests that otherwise only run when named, and every phone. A test written for other phones doesn't run on a phone; the summary counts these per phone | every phone |

The tests of the virtual Bluetooth radio need BlueZ's `btvirt`; the full levels find or build it
([bluetooth.md](bluetooth.md)), and list the tests as SKIP with the reason where that fails.
`CHECK_TESTS` runs the tests it names at any level.

**The Osmocom network tests** (`gsmnet_test` in the script: calls and messages between two phones,
cell broadcast, the cell monitor) run only on a machine that has what the network needs
([gsm-test-network.md](gsm-test-network.md#what-it-needs)). Elsewhere, as in a container without
`CAP_NET_ADMIN`, the emulator tier lists them as SKIP with the reason. `CHECK_GSMNET=1` runs them
anyway.

| Variable | Meaning | Default |
|---|---|---|
| `CHECK_FULL` | the emulator tier's level: unset, `1` or `all` (above) | unset |
| `CHECK_BOARDS` | the phones of the build and emulator tiers: el71 e71 s75 s68 c81 and the SGOLD image's s66 s65 sp65 cx65 cx70 m65 c65 c6v c72 sl65 c75 me75 cf75 cx75 m75 sk65 | the level's; with `CHECK_TESTS` the five main phones |
| `CHECK_TESTS` | only these emulator tests (space or comma separated); the build tier and `emu_prepare` then make only what they need (`NEEDED_BY` in check.sh: most need only the image) | all |
| `CHECK_JOBS` | builds, host tests and emulator tests at once | half the cores |
| `CHECK_EMU_JOBS` | emulator tests at once | `CHECK_JOBS` if set, else three quarters of the cores |
| `CHECK_ALONE_JOBS` | `--alone` tests at once | an eighth of the cores |
| `CHECK_EMU_NICE` | niceness of the emulator jobs off the critical path | 10 |

A test name that is no emulator test on any of the boards ends the script with an error before
anything is built, and a build or emulator tier with nothing to do is SKIP, not PASS.

Each tier prints its output, then the summary lists every tier as PASS, FAIL or SKIP with its
wall-clock time. The script exits non-zero if any tier fails.

| Tier | What |
|---|---|
| `lint` | `scripts/lint.py` over the repository, then its self-tests |
| `build` | for each board the bare-metal image, the NSH image, FW89's image and the RAM-boot payloads (bare and FW89), all at the same time (with `CHECK_TESTS`, those the tests need); logs in `build/check-build-<board>-<what>.log`. Skipped without `arm-none-eabi-gcc` or fw89img's dependencies |
| `host` | ctest over `test/host/` (`cmake -S test/host -B build/host`, `cmake --build build/host`, then `ctest -j`); in a run of every tier it runs alongside the build tier (its output, `build/check-host.log`, follows the build's). After ctest, `scripts/coverage.py` reports the line coverage of `lib/` (gcov; target 80 %) |
| `emu` | on each board whose `FW89_FULLFLASH_<BOARD>` is set, the level's tests of the table `emu_tests` in `scripts/check.sh`, in parallel after a preparation step; logs in `build/check-emu-<board>-<name>.log` |

### The fullflashes

The tests read each phone's stock firmware from a fullflash of your own, named by
`FW89_FULLFLASH_<PHONE>`. A phone without one is listed as SKIP. The dump is a whole, unmodified
flash (32 or 64 MiB) of that model with its stock firmware; other versions work where the tests don't
compare the stock's own values. The tests were last run with:

| Variable | Version | SHA-256 starts with |
|---|---|---|
| `FW89_FULLFLASH_EL71` | v45 | 467c166b298472b6 |
| `FW89_FULLFLASH_E71` | v45 | 39a9e1edf510b1f8 |
| `FW89_FULLFLASH_S75` | v40 lg1 | ac28e7b1744c4413 |
| `FW89_FULLFLASH_S68` | v52 | e4294886869d6e9e |
| `FW89_FULLFLASH_C81` | v51 | 569a5ed81a084cad |
| `FW89_FULLFLASH_S66` | any | |
| `FW89_FULLFLASH_S65` | v58 | 1b472c2922276824 |
| `FW89_FULLFLASH_SP65` | any | afbbdd0c2c444787 |
| `FW89_FULLFLASH_CX65` | v50 | 95392af803588dd4 |
| `FW89_FULLFLASH_CX70` | v56 | b5febbb693423475 |
| `FW89_FULLFLASH_M65` | v58 | bdd9420d57ab6026 (this dump has no `CJKT` at A008003C, so its stock doesn't start; FW89 does) |
| `FW89_FULLFLASH_C65` | v56 | eadf85a1ad774a70 |
| `FW89_FULLFLASH_C6V` | any | cda551c02adea723 |
| `FW89_FULLFLASH_C72` | v22 | 147d984a4ec7e21a |
| `FW89_FULLFLASH_SL65` | v53 | fc58228cdcb9c9ef |
| `FW89_FULLFLASH_C75` | v24 | dff97aed2fc5de7c |
| `FW89_FULLFLASH_ME75` | v22 | c6fd9aaba833e241 |
| `FW89_FULLFLASH_CF75` | v23 | 445b2fa47a6c2a78 |
| `FW89_FULLFLASH_CX75` | v25 | 5b8c2400e73d14f9 |
| `FW89_FULLFLASH_M75` | the other of the two known stocks | 81f0bdcb4d5c9bf3 |
| `FW89_FULLFLASH_SK65` | v50, 64 MiB | 565caf75113fdf7a |
| `FW89_FULLFLASH_SK65RU` | as `SK65`, for the Russian keyboard's test | the same file |
| `FW89_SGOLD_DUMPS` | folders, separated by `:`, with one dump per SGOLD model (`sgold-boards`), and for `sgold-noffs` one whose stock keeps a volume where FW89's image goes, such as a CX65 sw50. The build takes the call routing scripts of phones without a variable of their own from here | 252a933eee6a66be (that CX65) |

The emulator has devices for all of them; `siemens-sp65` and `siemens-c6v` are derived from the S65's
and C65's.

## Emulator tests in check.sh

1. **Prepare** (`emu_prepare`): everything the tests share is built first: the images of the
   build tier (unless that tier ran in the same run and wasn't skipped), the app store and EEPROM
   host tools, test/host's `audiod_render`, `amrtool` and `pcmdec`, `build/tools/mksieffs` with
   each board's empty `/data` (`build/data-empty/`, which a test's flash carries unless it asks for
   an erased region), the bsp's node_modules (`boot.sh --help`) and the card image
   `build/check-card.img`. Logs: `build/check-emu-prepare-<what>.log`.
   The tier fails, and says why, when an image could not be built in this run, by either tier, or
   when a source file changed after the images' build started; the tests still run, on the images
   there are.
2. **Tests** (`emu_tests`): one line per test,
   ```sh
   emu_test [--alone] [--lock L] [--parts 'P1 P2 ...'] NAME BOARDS PATTERN SCRIPT [ARGS...]
   ```
   run on each board of `BOARDS` whose fullflash is set as
   `python3 SCRIPT ARGS... --board <b> --name <tree>-NAME-<b>`, output in
   `build/check-emu-<b>-NAME.log`. When all have finished, each test's result and time and its
   log's lines matching `PATTERN` (`grep -E`) are printed in the table's order; the tier fails if
   any test failed or did not run (a test's own skip, exit 77, is printed as SKIP). Jobs start
   longest first, by the times of the last run in `build/check-times.txt`, which every run
   updates (`CHECK_JOBS=1` keeps the table's order); jobs without a time yet start first. The run
   ends with each tier's time and the longest jobs.
   - `--parts`: each part is a job of its own, `SCRIPT ARGS... --part P --name <tree>-NAME-P-<b>`,
     log `build/check-emu-<b>-NAME-P.log`, on a phone of its own (`CHECK_TESTS=NAME` runs every
     part).
   - `--lock L`: the tests of the lock `L` run one at a time (`flock build/check-lock-L`), such as
     the Osmocom network tests (`gsmnet_test`), whose ports are fixed.
   - `--alone`: the test compares the phone with the host's clock and needs a core of its own
     (Priority, below).

The Osmocom network tests use the radio relay that belongs to the emulator in use
(`PMB887X_BTS`, default `/workspace/pmb887x-emu-latest/bts`); with another version's the phones hear
no cell.

**Priority.** A loaded host slows every emulator alike, and the run waits for its longest
jobs. So the jobs off the critical path run at `nice` `CHECK_EMU_NICE` (0 keeps every job at normal
priority); on it are the jobs without a time yet and those whose last time is at least half the
tier's expected length (the longest job's time, or the times summed over `CHECK_EMU_JOBS` lanes if
that is longer). The niced jobs take what the others leave, so their phones run slower than the
host's clock, and their limits are in the phone's time (below). To try a test under a harsher
slowdown than `nice` gives, `tools/emu/starve.py PREFIX` stops the emulators two thirds of the time.
The `--alone` jobs keep normal priority: each starts while fewer than `CHECK_ALONE_JOBS` of them
run and fewer than half the cores' worth of jobs run at normal priority; one that can't start yet is
passed over, not waited for. `CHECK_ALONE_JOBS=1` runs them one at a time after every other test.

**Adding a test** is one `emu_test` line. Because tests run at the same time, a test
- builds nothing shared: it takes `--no-build` and uses what `emu_prepare` built (add anything
  new it needs there, and to `NEEDED_BY`). While the tests run, check.sh sets
  `FW89_CHECK_PARALLEL=1`, and `tools/fw89.py build`, `fw89.py flash` without `--out` and
  `os/bare/build.sh` (except a HAL test program with `--name`) refuse to run;
- writes only files of its own: its instances (`--name`, and suffixes of it) and files named
  after its test, never `build/<board>/flash.bin` and the like (`fw89.py flash --out FILE` names
  the flash, its data image and staging directory);
- judges time by the phone (its clock, its trace times, its console output), not by the host's
  clock: other jobs load the host. `tools/emu/emu.py` has the helpers, the STM's 1 MHz counter read
  through the monitor: `PhoneDeadline(name, s)` (a limit of s seconds of the phone's time: `while
  not d.expired()`), `phone_sleep(name, s)` (pauses between keys, a wait for the UI) and
  `PhoneClock(name)` (`elapsed()`, a span measured on the phone). The emulator's clock follows the
  instructions the phone runs (its `vcpu-timers`), so a starved phone's clock is slow too, and never
  ahead of the host's: a phone-time limit is never shorter than the same host limit. `emu.py serial
  --expect`, `emu.py wait`, `emu.py key`'s pause and a key script's `sleep` are in the phone's time.
  While the STM can't be read (no instance yet, the monitor held by a bench) or doesn't move (the
  emulator paused: gdb, `stop`) the host's time counts. A running phone's STM moves in WFI but
  stands still in the SCCU's sleep, with the oscillator: 5 s of the phone's time have taken 18 s
  while it dozed between a vibration's pulses. So a wait is at least as long as asked, but a test
  can't rely on it being no longer. A wait gives up anyway after 10 times its length of the host's. Polling intervals stay host
  sleeps. A test that has to compare the phone with the host's clock is written `emu_test --alone
  ...`, for example `nuttx-nsh` (its uptime check), the OBEX tests (the "+++" guards and sieobex's
  timeouts), `power` (the start's `CLOCK_REALTIME`) and `cut-format` (host-time pauses between its
  keys);
- ends every console pattern it reads a value from with the line's end, so that it can't match a
  line still being written;
- runs its long, independent stages as parts (`--parts`, an argument `--part P`), so that the
  longest job, which bounds the run, stays short.

Ctrl-C (or SIGTERM) stops every running test: SIGINT to each job's process group, SIGTERM after
10 s, SIGKILL after 5 s more, then `emu.py stop` on every instance of the job that still runs.

## Lint rules

`scripts/lint.py` needs only Python 3, not the venv. It scans every file Git would commit
(tracked, plus untracked files that are not ignored) except `third_party/` and `test/lint/`.
Each violation is printed as `rule: path[:line]: message`.

| Rule | What it refuses |
|---|---|
| `layering-nuttx` | `#include <nuttx/…>` or `<arch/…>` outside `os/`, `test/host/fat` and `test/host/sieffs` (the tests of the FAT driver and of sieffs in NuttX) |
| `layering-regs` | outside `hal/`, `os/nuttx/arch/` and the test programs that check registers (`test/hal/`, `test/host/hal/fake/`, `test/emu/el71/dsp-hello/`): a register header (anything under a `regs/` directory, the bsp's generated `gen/cpu.h`, `gen/dsp.h`, `gen/board*.h`, `gen/peripheral/…`, `pmb887x.h` and the like), or a volatile pointer cast of an address in the peripheral space (0xF0000000 up) |
| `layering-hal` | an include of a platform header from `hal/` |
| `layering-lib` | in `lib/`, an include other than a C17/POSIX header, a public header of a library in `lib/` (`lib/<name>/include/…`) or a `"…"` file inside `lib/` |
| `layering-apps` | in `apps/`, a `<…>` include other than `<fw89/…>` or a C17/POSIX header, or a `"…"` include that leaves the app's own directory `apps/<app>/` |
| `fw89var-path` | `"/data/fw89var…"` or `"/card/fw89var…"` spelled out in the firmware's code outside the headers that define them ([debug-console.md](debug-console.md#fw89s-own-files-on-the-phone)) |
| `spdx` | a source file (`.c .h .S .py .ts .mjs .sh .cmake .asm .inc .ld .patch`) or `CMakeLists.txt` without `SPDX-License-Identifier:` in its first 20 lines |
| `blob-size` | a file over 512 KiB outside `test/fixtures/` |
| `blob-name` | a file named `user-rom*`, `*.bin`, `*.fbk` or `*.esn` (any case) |
| `blob-hash` | a file whose SHA-256 is listed in `scripts/blob-hashes.txt` |
| `merge-marker` | a text file with a line starting `<<<<<<< ` or `>>>>>>> ` (an unresolved merge) |

- **Exceptions** to `blob-size` and `blob-name` go in `scripts/blob-allowlist.txt`, one glob per
  line with the reason in a comment. There are no exceptions to `blob-hash`.
- **`scripts/blob-hashes.txt`** holds the hashes of the stock data the tools extract: the DSP
  startup streams of the known firmware versions (as containers, as records and as the bsp's
  `user-rom-siemens-*.inc` copies), the ring-tone table and the audio-routing scripts. Add the hash
  of every vendor blob a new tool extracts.
- **Self-tests:** each directory in `test/lint/` is a small repository tree with an `EXPECT` file
  naming the rules it must trip (or `pass` for the clean tree). `lint.py --self-test` scans each
  tree on its own and fails unless exactly the expected rules fire. A new rule gets a new case.

## Host tests

`test/host/CMakeLists.txt` is a standalone CMake project (it doesn't touch the firmware build). C
code under test is built with the host compiler, `-Werror`, and AddressSanitizer plus
UndefinedBehaviorSanitizer. Each subdirectory adds its tests with `add_test`; Python tests run as
`unittest` modules under `.venv/bin/python` and keep temporary files in `build/host-tests/`. Some of
what the folders cover:

| Folder | Tests |
|---|---|
| `tools/` | the emulator driver's PNG comparison, the WAV analysis and the HAL test runner's verdict (`tools/emu/haltest.py`) with synthetic inputs; the licence tools |
| `platform/` | platform/input's state machine (`input_core.c`) and names, once per board against boardgen's `board.h`; platform/sd's CID, CSD and TRAN_SPEED decoding |
| `boardgen/`, `fw89img/` | the board generator; fw89img's TypeScript tests with Node (one ctest per test file) and its typecheck. The tests on real fullflashes run when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75` are set |
| `flashmap/` | `platform/flashmap` on each board's tables with a RAM model of `hal/cfi` (`fake_cfi.c`, the chips of [hw/nor-flash.md](hw/nor-flash.md)): only the data region is handed out, any other address panics, the S75's parameter blocks erase as four. `test_cfi_amd` runs the real NOR driver and the flash map against a bus-level model of a phone's Spansion S29WS256N dies (`amd/amd_chip.c`), with the S75's and the C81's RAM-boot and installed rules: the ID, program and erase cycles, a protected sector, DQ5, write-buffer abort and time-out, reads of other banks while one is busy, and `hal_cfi_put` stopping every cycle outside the AMD sequences or the stock FFS volumes |
| `flashmap/intel/`, `flashmap/amd/` | The real driver on Intel and Spansion models with program suspension. Check reads in the target block and other partitions, completion racing a suspend, delayed acknowledgement, timeout recovery and writing EXIT after a panic. |
| `hal/`, `arch/`, `sieffs/`, `sgold_storage/` | register drivers on a fake register file, the chip's NuttX code, the file system, the SGOLD disk |
| `fat/` | NuttX's FAT driver with FW89's patches, on images that `fsck.vfat` checks |
| `lib/`, `media/`, `audio/`, `video/`, `encode/`, `java/`, `bluetooth/`, `usb/`, `sms/`, `powerd/`, `sdk/`, `apps/` | the libraries, services and apps of those names |
| `ui/` | the UI rendered off-screen ([UI walks](#ui-walks)) |

**Power cuts on the host** (`test/host/lib/cut.h`): tests of code that replaces files on
`/data` link `cut.c` with `FW89_CUT_WRAP` (`-Wl,--wrap=` for `write`, `pwrite`, `fsync`,
`rename`, `unlink`; GNU ld). Each wrapped call is a step, and `rename()` refuses a taken name
with `EEXIST`, as FW89's NuttX does (patch 0007). `cut_run(n, mode, fn, ctx, &ret)` runs `fn` in
a forked child that dies before step n (`CUT_STOP`), after writing half of that write
(`CUT_HALF`), or has that call fail with EIO and goes on (`CUT_FAIL`); calling it with n = 1, 2, …
until it returns `CUT_NOT_REACHED` covers every step, and the parent then checks what a reader
finds. `cut_arm()` makes calls fail in the test's own process. `test_safefile`, `test_settings`
and `test_mediad` use it.

### Media fixtures

`test/fixtures/media/gen.py` writes the tag and library fixtures at test time; nothing it makes
is committed. It needs only Python 3 and Pillow: every container (ID3v1/v2, MP4, FLAC, Ogg, RIFF,
ADTS, AMR) is written byte by byte, and Pillow draws the cover images. The expected values come from
Python's own codecs.

```sh
.venv/bin/python test/fixtures/media/gen.py tags tmp/fixtures      # + tmp/fixtures/expected.json
.venv/bin/python test/fixtures/media/gen.py covers tmp/covers      # + tmp/covers/covers.json
.venv/bin/python test/fixtures/media/gen.py library tmp/lib -n 1000 --card "$PWD/tmp/lib/card"
```

`library` writes a card under `OUTDIR/card` and `OUTDIR/library.json`. `--card` is the absolute
path mediad will see the card at, for the absolute entries in the generated playlist (`/card` for
a card image in the emulator).

The host build also makes `build/host/media/mediatool`, which drives mediad's core on a
directory (see the top of `test/host/media/mediatool.c` and [mediad.md](mediad.md)):

```sh
T=build/host/media/mediatool
$T scan tmp/cache tmp/lib/card          # JSON stats: files, parsed, reused, covers, heap peak
$T dump tmp/cache                       # the index as JSON: tracks, views, playlists
$T thumb tmp/cache KEY                  # quadrant colours of a cover in the pack
$T cover tmp/covers/quad.png            # decode one image as the scanner would
```

`FW89_MEDIA_TRACKS=5000 ctest --test-dir build/host -R media.mediad.library` runs the library
test on a bigger card.

### Memory card fixtures

`test/fixtures/card/gen.py` makes the cards of the card tests; nothing it makes is committed. It
needs `mkfs.vfat`, `fsck.vfat` (dosfstools) and mtools, which `scripts/setup-toolchain.sh` installs.
Every tree holds the same files: long names, Cyrillic and CJK names, a deep directory, 120 files in
one directory, an empty file and a 4 MiB `bench.dat` for read throughput. File contents are the
stream of `fw89 fs write PATH SIZE SEED`, so the phone can check a file by seed or by CRC-32; the
manifest lists path, size, seed and CRC-32.

```sh
.venv/bin/python test/fixtures/card/gen.py dir tmp/card       # tmp/card/card/ + manifest.json
.venv/bin/python test/fixtures/card/gen.py image tmp/card.img # 128 MiB, MBR, FAT32 at 1 MiB, + .json
.venv/bin/python test/fixtures/card/gen.py fsck tmp/card.img  # fsck.vfat -n on the partition
.venv/bin/python test/fixtures/card/gen.py get tmp/card.img big5.dat tmp/big5.dat  # mtools copy
```

`--mib N` sets the image size (64 to 1024: the emulator makes a card over 2 GiB SDHC, which the
stock firmware doesn't support, and FAT32 needs 65525 clusters).

### Audio decoder fixtures and the ARM bench

`test/host/audio/` (ctest `audio.decoders`) tests audiod's decoders against FFmpeg; the details
and thresholds are in [audiod-decoders.md](audiod-decoders.md). Its fixtures come from
`test/fixtures/audio/gen.sh OUTDIR`, which encodes synthetic signals with host tools that
`scripts/setup-toolchain.sh` installs: FFmpeg, LAME, flac, vorbis-tools, and the opencore-amr and
vo-amrwbenc libraries (for `build/host/audio/amrtool`). HE-AAC fixtures need `AACENC_HE` (fdk-aac's
`aac-enc`, built by hand: see audiod-decoders.md); without it those tests skip.

When `arm-none-eabi-gcc` and `qemu-arm` are installed, the host project also builds
`test/arm/audio` for the ARM926 (`build/host/audio-arm/`) and runs the same accuracy checks under
qemu-arm. `.venv/bin/python test/arm/audio/bench.py` measures code size, heap, stack and
instruction counts at -O2 and -Os.
For handwritten assembly, check [ARM926 multiply register restrictions](emu-gaps/2026-12-29-armv5-multiply.md)
separately. A decoded sample comparison can pass with invalid operands.

```sh
build/host/audio/pcmdec -o out.raw -s 1500 -p 44100 FILE   # JSON info; s16 PCM to out.raw
qemu-arm build/host/audio-arm/pcmdec.elf FILE              # the same on the ARM build
build/host/audio/decfuzz FILE 300 SEED                    # damaged copies, under ASan/UBSan
```

## Emulator driver

`tools/emu/emu.py` runs pmb887x-emu headless in the background, one named instance at a time per
name. Prefix instance names with your worktree's name and stop every instance you start. Run it with
the venv's Python, or any Python 3.11+ that has numpy and Pillow (`shot --compare` and `audio.py`
need them; `start`, `key`, `shot` and `serial` don't).

```sh
E="python3 tools/emu/emu.py"
$E start emu-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial --wav --sdcard tmp/card
$E wait emu-el71 --seconds 20                     # or: wait emu-el71 --serial 'FW89 ' --timeout 30
$E key emu-el71 kp_enter down down kp_enter f4:2000
$E shot emu-el71 tmp/idle.png --compare test/emu/el71/goldens/idle.png --mask …/idle-mask.png
$E serial emu-el71 --send 'AT\r' --expect OK --timeout 5
$E script emu-el71 tools/emu/scripts/stock-menu.txt tmp/shots
$E mon emu-el71 info status
$E stop emu-el71
```

- **Disk use:** the copies of the flash and the card share the original's room until one changes
  (btrfs, XFS). After a test passed, `check.sh` deletes its run folder and the flash and card
  images it made for it; after a failure they stay.
- **Run state:** `build/run/<name>/`, kept after `stop`: `flash.bin` (the copy the emulator runs),
  `cmdline`, `emu.log` (emulator and QEMU output), `serial.log`, `audio.wav`, `trace.log`,
  `sdcard.img` (a copy, when `--sdcard` names an image). `start` on an existing name stops that
  instance and clears its directory.
- **Start options:** `--device` and `--flash` are required. A device `D+spansion` is the
  emulator's board D with the Spansion S29WS256N on every flash chip select (as in some S75s:
  `siemens-s75+spansion`; `+spansion-dyb` with every sector protected at power-up), as a board
  file of its own in the run directory. `--serial`, `--wav`, `--mic WAV`, `--sdcard`, `--camera`,
  `--bt-socket`, `--battery MV`, `--accessory`, `--startup`, `--gdb` (port 1234, so one instance at a
  time), `--trace`, `--trace-io`, `--trace-log`, `--trace-time` are passed to the emulator; any trace
  goes to `trace.log`. `PMB887X_MEMORY_TIMING=1` in the environment turns on
  the memory cost model. Arguments after `--` go to QEMU, for example
  `-- -rtc base=2025-01-01T12:00:00` for a fixed clock (the phone adds its own time-zone setting).
- **Flash writes:** the emulator opens the flash read-only by default, so whatever the phone
  programs is gone after `stop`. `--rw` keeps it in the copy, `build/run/<name>/flash.bin`
  (written back about 1 s after a change and completely when the VM stops); to boot it again,
  copy it elsewhere first, since `start` clears the run directory.
- **Serial console:** USART0 is connected to a bridge that appends everything to `serial.log`.
  `serial --expect` and `wait --serial` search the whole log; `serial --send T --expect R` only
  searches what arrives after the send. `--send` understands `\r`, `\n` and `\xNN`. Headset
  accessories take the console lines, so the console is silent in headset tests.
- **Serial boot:** `start … --serial --wait-serial` starts the emulator in its boot ROM's UART mode
  instead of the bootcore, and the bridge also offers the console as a pty,
  `build/run/<name>/serial.pty`, that behaves like a USB-serial adapter. The bsp's loader then runs
  as on hardware: `third_party/bsp/boot.sh -d build/run/<name>/serial.pty --speed 921600 PAYLOAD`.
  Everything still lands in `serial.log`, and `serial --send` works after `boot.sh` is stopped
  ([ramboot.md](ramboot.md)).
- **Scripts:** one command per line: `sleep S`, `key K[:ms] …`, `shot NAME` (to
  `OUTDIR/NAME.png`), `send TEXT` (to the serial console, with the same escapes as `--send`),
  `expect REGEX [TIMEOUT]` (each expect searches after the previous match or send), `# comment`.
  `capture NAME <start options> --script FILE --out DIR` starts, runs the script and stops.
- **GSM network and SIM:** `--gsm cell` (the built-in cell, default), `--gsm off`,
  `--gsm trxmux[:HOST:PORT]` (the Osmocom network of `tools/gsmnet/gsmnet.py`, default
  127.0.0.1:5750) or `--gsm osmotrx:HOST:PORT`. The built-in cell takes `--gsm-arfcn N`,
  `--gsm-pcs1900` and `--gsm-gsmtap HOST` (GSMTAP to UDP 4729; `tools/gsmnet/gsmtap.py capture`
  records it). The virtual SIM takes `--sim virtual|none`, `--sim-imsi`, `--sim-operator`,
  `--sim-ki`, `--sim-pin1` and `--sim-storage FILE` (used in place, created when missing).
- **Screenshots:** `shot --compare` exits 1 on a mismatch and writes `OUT.diff.png` (red: differing
  pixels, blue: masked). A mask is a PNG of the screen's size; every pixel that isn't black is
  ignored. `--tolerance N` allows a per-channel difference of N. `compare ACTUAL GOLDEN` does the
  same without an instance.
- **Audio:** `--wav` records 48 kHz stereo to `audio.wav`; the header is completed when the
  instance stops. QEMU writes samples only while the phone has an audio stream open, so the file's
  time line skips silent stretches and can't be used to measure gaps between sounds.
  `tools/emu/audio.py` analyses captures: `info`, `silent`, `tone --freq F`, `correlate FILE REF`,
  and `sine` writes a test tone.
- **Hot plug:** the memory card and the accessory can change while the phone runs:
  `mon NAME qom-set /machine/peripheral/SD_SLOT inserted false|true` and
  `mon NAME qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo`.
- **ESN and IMEI:** an FW89 flash needs none given: the emulator's OTP then holds its default test
  identity (IMEI 490154203237518, ESN 12345678), which FW89 reads as its IMEI. A stock fullflash must
  match its own ESN, which the emulator searches for at the first start; the driver keeps the result
  in `build/cache/esn/<sha256>.esn` and puts it next to the run's copy, so that later starts don't
  search. Tests of the IMEI pass values with `--siemens-imei I --siemens-esn E`.

**Interactive serial console** (for example NSH), in a real terminal:

```sh
python3 tools/fw89.py build --board el71 --config nsh && python3 tools/fw89.py flash --board el71 --config nsh
python3 tools/emu/emu.py start nsh --device siemens-el71 --flash build/el71/flash-nsh.bin --serial
tail -f build/run/nsh/serial.log & socat -u - UNIX-CONNECT:build/run/nsh/serial-in.sock; kill %1
python3 tools/emu/emu.py stop nsh
```

Each line goes to the phone when you press Enter; Ctrl+D ends the console. The bridge forwards
input as it arrives, from any number of clients at once, so `emu.py serial --send` works while a
console is attached.

## Bare-metal image

`os/bare/build.sh BOARD` builds a bare-metal image outside `fw89.py`: boardgen into
`build/<board>/gen-bare/` (not `gen/`, which is the phone's view of its shared image), then `hal/`
and `os/bare/` compiled with `arm-none-eabi-gcc`, linked with `os/bare/fw89-bare.ld` into
`build/<board>/fw89-bare.elf`, and `fw89img mkimage` writes `build/<board>/fw89-bare.img`. It prints
a banner, tests SDRAM and then `HB <n>` once a second on the serial console.
`test/emu/bare_hello.py --board B` builds it, makes a flash, runs it and checks the serial lines, the
PMIC watchdog toggles in the GPIO trace and the kept regions:

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/bare_hello.py --board el71 --heartbeats 120
```

The same script builds the HAL test program: `os/bare/build.sh B haltest SUITE.c...` links
`test/hal/main.c`, `test/hal/tap.c` and the given suites into `build/<board>/haltest.elf` and `.img`.

**Include paths:** `hal/` sources get `-Ihal/include -Ibuild/<board>/gen-bare -Ihal/regs
-Ithird_party/bsp/lib/gen`, in this order. `hal/regs/pmb887x.h` explains why: the bsp's
generated register header includes `<pmb887x.h>`, which must find the shim, and the bsp's `gen/`
has a `board.h` of its own. Other layers get neither `hal/regs` nor the bsp, except the HAL tests in
`test/hal/`, which check register state: they get `hal/`'s paths plus `-Ios/bare`.

**Early boot contract:** `hal/src/boot/head.S` (entry `__start` at 0xA0080100) calls
`hal_boot_early()` and then `fw89_os_start(boot_flags)`, which the OS layer provides
(`hal/include/hal/boot.h`). Until `fw89_os_start` has copied `.data` and cleared `.bss`, code
may only use the stack (top of SRAM) and variables marked `HAL_SRAM_NOINIT`.

## HAL tests

HAL drivers are tested without NuttX: a test program built on `os/bare` runs in the emulator and
reports TAP on the serial console, and `tools/emu/haltest.py` judges it.

```sh
export FW89_FULLFLASH_EL71=… FW89_FULLFLASH_S75=…
python3 tools/emu/haltest.py --board el71                          # every suite
python3 tools/emu/haltest.py --board s75 --suite vic --suite usart  # some suites, in this order
python3 tools/emu/haltest.py --board el71 --suite fail \
  --expect-fail 'fail: deliberately failing assertion'             # passes only if that test fails
python3 tools/emu/haltest.py --board s75 --suite mmci --sdcard tmp/card.img  # with a card in the slot
```

Without `--sdcard` the `mmci` suite skips its card tests (identification, single and multiple
block DMA transfers, which write in the middle of the card: give it a copy, as emu.py does for
an image).

**How a run works:**
- `haltest.py` builds the image with `os/bare/build.sh --name <name> <board> haltest <suite
  files>` (`build/<board>/<name>.img`, named after the instance so that runs with different
  suites can go on at the same time), writes it into FW89's slot of a copy of the fullflash
  (`fw89img build-flash` → `build/<board>/<name>-flash.bin`),
  boots it with `--serial --trace-io GPIO --trace-time`, waits (`--timeout`, 120 s) for the
  result line or a `PANIC` line, stops the instance and judges the log
  (`build/run/<name>/serial.log`). The instance is `haltest-<board>` unless `--name` says otherwise.
- The test program boots like FW89 itself: stock bootcore, `head.S`, `hal_boot_early()`. Every
  test therefore runs on the real board init (clocks, flash timings, SDRAM, watchdogs), and the
  `boot` suite checks that init.
- **A run fails**, naming the test, on: a `not ok` line; a `PANIC` line (an exception or
  `hal_panic`, reported with the suite and the last test before it); a reset (a second `TAP
  version 13`); no result line before the timeout; a plan or result line that doesn't match the
  tests seen; the bsp's `third_party/bsp/unit/tap-result.awk` disagreeing with the verdict; an
  interval between `PM_WADOG` toggles in the GPIO trace outside `hal/wdt.h`'s window.

**The test program** (`test/hal/main.c`): USART0 at 115200, `.data` and `.bss`
(`bare_init_ram()`), then `bare_os_init()` (below), then every suite linked in, in link order,
then the plan and the result line; afterwards it only serves the PMIC watchdog. A suite after
which an interrupt arrived from a source without a handler gets an extra `not ok`.

**`hal/os.h` on bare metal** (`os/bare/os.c`, `os/bare/vectors.S`):
- One thread; MMU and D-cache stay off.
- **Interrupts:** `bare_os_init()` sets the IRQ, FIQ, abort and undefined-instruction stacks (in
  `.bss`), moves ITCM from 0x01000000 to address 0 and copies the vector table there (low
  vectors without an MMU; the stock firmware also has ITCM at 0, [hw/interrupts.md](hw/interrupts.md)
  fact 11), masks every VIC source through `hal/vic.h` and unmasks IRQ. FIQ stays masked. The IRQ
  vector claims the source (`VIC_IRQ_CURRENT`), calls its handler in IRQ mode with IRQ masked (no
  nesting) and acknowledges it. `hal_irq_set_prio` takes 1–15 (higher first). A source without
  a handler is masked when it fires and counted (`bare_irq_unhandled()`).
- **Time:** `hal_time_us` and the delays poll the STM.
- **Waits:** `hal_msleep`, `hal_sem_wait` and `hal_sem_timedwait` spin, serving the PMIC
  watchdog. They don't use WFI: with a polled time base nothing guarantees a wake-up, and a
  sleeping CPU would starve the watchdog. `hal_sem_post` is interrupt-safe; mutexes do nothing.
- **Exceptions** (undefined instruction, aborts, SWI, FIQ, a jump to address 0) end in
  `hal_panic`: `PANIC <what> at pc=… spsr=… fsr=… far=…` on the console, then no more watchdog
  service, so the PMIC resets the phone.

**Adding a test:**
1. Put a suite in `test/hal/suites/<name>.c`; the file name is the suite's name.
   ```c
   // SPDX-License-Identifier: MIT
   #include <hal/foo.h>
   #include "../tap.h"

   HALTEST_SUITE(foo) {
   	tap_ok(hal_foo_init() == 0, "hal_foo_init succeeds");
   	tap_eq_u32("FOO_CON after init", 0x11, FOO_CON);
   }
   ```
   Every suite in `test/hal/suites/` runs by default (`boot` first, the others alphabetically),
   so check.sh's emulator tier picks it up. The driver's own sources must be in `hal_src` in
   `os/bare/build.sh`.
2. Report with `tap_ok(cond, fmt, ...)`, `tap_eq_u32`, `tap_in_range` (both print the values
   on failure), `tap_skip` and `tap_diag` (`test/hal/tap.h`). Names appear as `<suite>: <name>`;
   keep them unique, since failures are reported by name.
3. Test the driver through its `hal/` API, and read registers to check what it did:
   `test/hal/` may include `<pmb887x.h>` (lint exception).
4. Leave the hardware as the suite found it: mask the sources it enabled, detach its handlers,
   stop its timers. The `boot` suite runs first because it checks the clocks before any suite
   changes them.
5. Loops wait against `hal_stm_us()` with a deadline. Serve the watchdog (`hal_pmic_wdt_poll()`,
   or use `hal_msleep`/`hal_sem_timedwait`) in any wait that can last a second; every `tap_*`
   call serves it too. Keep IRQ masked for less than a second.
6. Timing bounds must survive the emulator's host stalling a few milliseconds now and then; check
   lower bounds tightly and upper bounds loosely.
7. Nothing reaches the console while USART0 runs at another rate: report afterwards (see
   `suites/usart.c`). Before reprogramming USART0, wait about two character times after
   `hal_usart0_flush` ([hw/usart.md](hw/usart.md) fact 6).
8. Run it on every board that has the hardware.

**Selftests** (`test/hal/selftest/`, never run by default): `fail` has a deliberately failing
assertion between two passing ones (check.sh runs it on the EL71 with `--expect-fail`); `crash`
executes an undefined instruction and shows the PANIC report.

The DSP harness (`test/emu/el71/dsp-hello/`) is not built on `os/bare`: it links the bsp's
runtime and the bsp's DSP and EL71 audio drivers. Its `run.py` judges its TAP output with
`haltest.py`'s checks.

## UI walks

A walk file (`test/ui/<name>.walk`, or `test/emu/<name>.walk` for the emulator only) drives the UI
on the host and in the emulator: `cfg`, `status` and `alert` lines are the [debug
commands](debug-console.md#ui-and-apps) `test-cfg`, `ui-status` and `ui-alert`, `key ROLE[:long]`
presses a key by role (or `0`–`9`, `star`, `hash`), `expect PATH` checks `ui-state`'s path and `shot
NAME` compares the screen exactly. A line `emu-only OP ARGS` runs only in the emulator, `host-only
OP ARGS` only on the host (where most apps are stand-ins whose screen is `probe`).

`shot-frame NAME [untitled]` is for a screen whose text changes with FW89 itself: a list of apps,
commands or licences. It compares the title without the count at its right, the soft keys, the
body's background colour and how full the body is (half to twice the golden's). `untitled`: the
screen has no title bar, as the terminal. Use `shot` for everything else.

`status-bar aside` (`emu-only status-bar aside` in `test/ui`) compares the walk's `shot`s from there
on below the status bar in the emulator. It is for every walk whose subject isn't the bar, which
`idle.walk`'s home screens and the host compare.

A `NAME.mask.png` beside an emulator golden hides the pixels it doesn't leave black from `shot`: one
value that changes with FW89, as the size of the installed packages in Files' drives.

- **Host** (`ui.<walk>.<board>` in ctest): `test/host/ui/runner.c` renders off-screen
  with a simulated clock and compares with `test/host/ui/goldens/<board>/<prefix>NAME.png`.
  Rewrite the goldens with ctest's own command line (`ctest -V -R ui.shell` shows it) plus
  `--update`, e.g. `build/host/ui/ui_host_<board> --walk test/ui/shell.walk --out DIR --prefix
  shell- --goldens test/host/ui/goldens/<board> --update`.
- **Emulator:** `test/emu/uidemo.py --board B [--no-build] [--update-goldens]` boots the debug
  image, waits for `input: END released`, sends the walk with `trace=1` and waits for each key's
  `ui: shown … keys <n>`; screenshots go to `build/run/<name>/` and are compared with
  `test/emu/<board>/goldens/<walk>-NAME.png`. It ends with `ui-bench`. A walk of `test/ui` also
  passes with the host's golden, status bar aside (the S68 and C81 with the S75's): where the screens are
  equal, `--update-goldens` keeps no copy for the emulator and a changed screen is accepted once, on
  the host.
- **Live pictures:** the emulator's camera sees a picture or a clip (`--camera
  image:PNG|video:FILE`; never `webcam` in tests). `test/emu/camera_input.py` generates the inputs:
  `image:bars`, `image:shapes` and `video:clip` given to `uidemo.py --camera` or `emu.py --camera`
  name them, and its references model the sensor's fill and YCbCr. The EL71 and
  the E71 have the sensor. `log REGEX` waits for a serial line after
  the last key (`camera: viewfinder ready`, `camera: saved PATH`), `shot-settled NAME` retries the
  comparison until the picture matches (with `--update-goldens`: three equal screenshots in a row).
- **Latency:** `max-latency KEY MS` fails when the last key's queued + total time exceeds MS on the
  phone's clock (and prints `latency KEY …`; [debug-console.md](debug-console.md#key-to-screen-latency)).
  `uidemo.py --memory-timing` turns the memory cost model on, the closest to the handset's speed:
  `test/emu/camera-latency.walk` (check.sh `camera-latency`).

The host tests `ui.texts_<lang>_<walk>.<board>` run walks of the shell, Settings and the alarm in each
language (`runner.c --texts LANG`) and fail when one of the interface's own strings is cut with "…".
A walk's lines `texts off` and `texts on` leave out what is cut on purpose between them.
For any other walk, run its command with `--texts ru`: names and composed rows that are cut are only
printed.

The host test `ui.noblend.s75` (`test/host/ui/noblend.c`) fails when any 132 × 176 text or icon pixel
is blended.

## Tests that take options

Most tests are run as `python3 test/emu/<name>_test.py --board B [--no-build] [--update-goldens]`.
These have more to know about:

| Test | What it checks |
|---|---|
| `market_update_test.py` | Run `CHECK_BOARDS="el71 s75 s66 sl65" CHECK_TESTS=market-update scripts/check.sh emu` to update Alarm 1.0 to 1.1 from a temporary local HTTPS catalog. The EL71 and S66 update directly. The S75 and SL65 download first. Each run checks query editing, matching and empty tabs, clearing with #, the update arrow with and without focus, both moving progress bars, the success message, the cleared arrow, and the version and options after reopening the app details. |
| `display_test.py` | runs `fw89 display-test`: both screenshots must equal `goldens/display-test.png`, and the PMIC and GPIO trace must show the backlight on, off and on (and, on the S75, the W2182 pins). Then the SIM PIN dialog over the idle screen and the dialler, active, incoming and ended call screens, set by hand with `ui-alert` and `ui-status`. Prints the panel id, the full-screen update time and the backlight sequence |
| `nor_program.py` | On every phone, boot a disposable copy with FW89's disk and check the address guard, live program suspend and resume with a concurrent reader, file readback and the OS tick. Record the longest load with interrupts masked and the number of load restarts since boot from `cpu-info`. Compare the flash outside writable regions byte for byte. `--intel-pair` tests the S68 with 880D + 881C. `--spansion` tests all five SGOLD2 phones and SK65 with two S29WS256N dies, and S66 and SL65 with one. SGOLD Spansion profiles (including the default CF75) start with DYBs set. On SK65 preloaded files push writes across the die boundary. Check parallel reads across dies and suspension on the second die. See [NOR validation](nor-validation.md) for coverage and measurement limits. |
| `nor_program.py --call` | On the local Osmocom test network, measure speech frames during a disk program with concurrent verified reads. Require program suspension, at least two speech frames during the workload, more than 40 frames/s over the whole call, normal release and continuous registration. Run alone. CX70 and C72 can camp but cannot register on this network due to the [PMB6270 uplink timing](emu-gaps/2026-12-27-gsm-pmb627x-uplink-delay.md). On C6V, [clock skew](emu-gaps/2026-12-16-gsm-trx-clock-skew.md) can exhaust the base station’s restarts before registration. The offline NOR checks still run on all three phones. |
| `sgold_storage.py --board PHONE [--ram]` | Transfer a file over OBEX to each stock volume on an SGOLD phone. Verify its bytes and delete it on the second boot, then verify removal on the third. Use the phone's partition table to compare every byte outside the three volumes. An installed image can also write EXIT and the apps area. The cable test requires a working boot service in the base image. |
| `nor_data.py [--runs N] [--seed S] [--only STEPS]` | `/data` ([hw/nor-flash.md](hw/nor-flash.md)): a directory pre-loaded with `mkdata` mounts and checks; files survive restarts and removals stick; the file-system overhead (`overhead:` lines); the read-while-write proof; `--runs` power cuts (default 20; check.sh uses 5): the VM is stopped at a random moment during `fs stress` and the next boot runs `fs verify`; then `fw89img verify` on the last flash. It prints the seed of the cut times; `--seed` repeats a run. `--only rate [--rate-seconds S]` measures the update rate instead |
| `card_test.py [--only nocard,dir,image,mmc,mmchc,stack]` | without a card `/card` is absent and nothing waits; a directory card lists with the host's names and sizes, files match the manifest's CRC-32, read throughput through FAT and raw, and hot plug unmounts and remounts `/card`; on an image card a 5 MiB and a Cyrillic-named file survive a reboot, then `fsck.vfat -n` and an mtools copy check the image on the host; the same on an MMC card, byte and sector addressed; the [stack checks](debug-console.md#stacks). Work files go to `build/card-test-<board>/` |
| `dsp_test.py [--only tone\|headset\|corrupted]` | `tone 440 3` in the WAV capture (440 Hz ±1 %, 3 s ±50 ms, no dropout over 5 ms), on the EL71 also two tones at steps 8 and 10 (6 dB apart ±1 dB), the loudspeaker and headset routes in the PMIC trace, and a flash whose DSP stream has one changed byte: refused, console still answering |
| `keys_test.py` | Settings → Keyboard → Keys and the switcher's keys by real key presses, on the SGOLD phones too: the locked keypad, END twice, the switcher's key held, a Java program's soft keys with and without a hold (`test/java/tick.jar`), END held on the idle screen switches off |
| `key_log.py [--update]` | the key log in the ONLINE startup scenario (END held for 5 s), then every key of the board's table, END for 1.5 s and NAV_DOWN for 0.9 s; the log, times masked, must equal `goldens/key-log.txt`, and the long-press and repeat times are checked |
| `contacts_test.py` | a contact typed in and one from a `.vcf` opened in Files are there after a restart and named on an incoming call; then an 8 MB file with photos, with the longest gap of the UI's watchdog, 1000 contacts, with the time of the first and the next name, and an export (`test/emu/contacts.walk`) |
| `slider_test.py` | EL71: the slider moved over QOM through the three settings, with the PMIC trace: what closing does on the idle screen and in an app, the keypad's light out at once and the screen's 3 s later; the closed phone unlocked with END and OK, by opening the slider, and with a held `#` once open |
| `themes_test.py` | a colour scheme file opened from the card in Files, installed, kept on trial, still in use after a restart, and gone after `fw89 sys reset` (`test/emu/themes.walk`); with `--icons`, two icon packs likewise (`test/emu/icons.walk`) |
| `settings_test.py` | the settings walk, then every setting changed by keys and read back with `fw89 sys` across a restart, the brightness as `LIGHT_PWM1` in the PMIC trace, the language in a screenshot, the volume as the level of confirm beeps in the WAV, then `fw89 sys reset` |
| `idle_test.py` | the idle walk with the emulator-only `test/emu/idle-apps.walk` (every app from the menu, a song on the widget, a user wallpaper), the lock on the trace lines (every key and media key, lit, dark, held and with a song playing), the widget's play/pause on the WAV capture and the wallpaper over a reset |
| `camera_photo_test.py`, `camera_record_cam_test.py`, `camera_bench_test.py --sections cif` (the first two el71 and e71, the last el71) | photos at every size, quality and format against the input; a recording of the clip, with the frame rate and the per-picture split; the camera path alone and the sensor's frame period ([hw/camera-sensors.md](hw/camera-sensors.md)) |
| `ramboot_test.py` | RAM boot ([ramboot.md](ramboot.md)) |
| `gsm_relay_test.py` | USSD and a voice call through an external relay (below) |

### Calls and the network in the emulator

The emulator's built-in cell registers a phone and gives it GPRS, but rejects voice calls. Real
calls, messages and two-phone tests run on a local Osmocom network
(`CHECK_BOARDS="el71 s75" CHECK_TESTS=gsmnet-pair scripts/check.sh emu`); how those are run and what
they cover is in [gsm.md](gsm.md) and SieGSM's own documentation.

The `gsm-relay` test (EL71 and S75) uses a USSD and echo service relay instead, and skips without
`FW89_GSM_RELAY`, the path of its `relay.py`. `PMB887X_EMU` names the emulator to run when it isn't
the default one:

```sh
export FW89_GSM_RELAY=/workspace/gsmrelay/smsrelay/relay.py
python3 test/emu/gsm_relay_test.py --no-build
```

It starts a private relay allowing only localhost, keys in `*100#` and `*101#` from Home, compares
each Cyrillic reply in the UI trace with the relay's full text, checks that neither request started
a voice call, then dials 300, verifies the greeting and the microphone echo at distinct frequencies,
hangs up and checks registration and a second call. Logs and screenshots go under
`build/run/<name>-<board>-relay/`.

## Debugging FW89 with gdb

The emulator has a gdb server. `emu.py start … --gdb` listens on port 1234 with the CPU halted;
only one such instance can run on the machine. To pick a port, pass QEMU's own option instead:

```sh
E="python3 tools/emu/emu.py"
$E start mytask-el71 --device siemens-el71 --flash build/el71/flash.bin --serial \
  -- -gdb tcp:127.0.0.1:23481 -S
gdb-multiarch -q build/el71/fw89-el71.elf \
  -ex 'set architecture armv5te' -ex 'target remote 127.0.0.1:23481'
(gdb) break fw89_os_start
(gdb) continue
$E stop mytask-el71
```

- Load the ELF of the image for symbols; the image in the flash is the same code, so no `load` is
  needed. The ELF is built with `-g`.
- `-S` halts the CPU at reset, in the boot ROM. The bootcore reaches FW89's `__start` at
  0xA0080100 about 120 ms (emulated) later; break there or on any later symbol.
- `.ramfunc` code is linked at its SRAM address, so breakpoints in `hal_boot_clocks` and
  `hal_boot_ebu` work once `hal_boot_early()` has copied it, not before (use `hbreak` to stop
  in it the first time).
- `tools/emu/gdb/handover.gdb` prints the CPU, SCU, CGU, EBU, VIC, PM_WADOG, STM and USART0
  state at any stop: `gdb-multiarch -q -batch -x tools/emu/gdb/handover.gdb -ex 'target remote
  127.0.0.1:23481' -ex 'handover-stop 0xA00808FC' -ex handover-dump` (an address, for example
  `fw89_os_start` from `arm-none-eabi-nm`).
- With `--trace-io GPIO --trace-time` (or `EBU`, `CGU`, `SCU`, …) every register access of that
  block goes to `build/run/<name>/trace.log` with the emulated time and the PC.

### The heap, block by block

`fw89 heap` gives the free heap and its largest block; `fw89 heap leave KIB` holds memory until
about KIB are free and `fw89 heap release` frees it, for checking how a program copes with
running out (the telephony stack's reserve: [gsm.md](gsm.md#when-memory-runs-out); Java:
[java.md](java.md#midlet-heap-on-the-s66)). Which blocks split it is
`tools/emu/heapmap.py`'s: `save NAME --elf ELF --out FILE` stops the running instance, saves the
heap through the monitor and goes on; `show FILE --elf ELF [--min BYTES]` lists the blocks of at
least BYTES in address order, used or free; `diff A B --elf ELF` the used blocks in B that A
doesn't have. Blocks that are talloc chunks (the Osmocom stack's) are named by their talloc name
and their parents' (`struct gprs_rlcmac_entity [123848] < struct gprs_rlcmac_ctx`); the others
have no name (find their owner from their size or with gdb). It walks NuttX's heap nodes, so it
works on any debug or release ELF built from the same tree.
