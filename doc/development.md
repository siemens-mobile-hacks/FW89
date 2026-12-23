# Development

How to set up a machine, which third-party revisions FW89 builds against, how to run the checks
and how worktrees are made. The rules themselves are in [../AGENTS.md](../AGENTS.md).

## Setup

```sh
git clone <FW89 repository> FW89
cd FW89
# For a local SieGSM checkout next to FW89, set its absolute path before setup.
git config --local submodule.third_party/siegsm.url "$PWD/../siegsm"
scripts/worktree-setup.sh      # in a clone: git submodule update --init, and tmp/
scripts/setup-toolchain.sh
```

Don't clone with `--recurse-submodules`: it also fetches the submodules' own submodules, which
FW89 doesn't need.

`scripts/setup-toolchain.sh` is idempotent. Rerun it whenever the container has lost packages;
when everything is present it finishes in about two seconds. It:

- installs with apt (through sudo when not root) whatever is missing or no longer works:
  `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi`, `openjdk-8-jdk-headless`, `gcc-multilib`,
  `g++-multilib` (the Java VM is in every image), `cmake`, `ninja-build`, `genromfs`,
  `python3-venv`, `perl`, `nodejs`, `node-corepack`, `qemu-user` (below);
- runs a 32-bit x86 program. The Java VM's generators and the preverifier are 32-bit host
  programs; a kernel without IA32 emulation (a VM such as the development container's: the binary
  then dies with `Exec format error`, whatever 32-bit libraries are installed) runs them through
  binfmt_misc with `qemu-i386`, which the script mounts and registers when they do not start.
  The registration lives in the kernel and is gone after every restart of the machine or VM, so
  rerun the script then (Java, [java.md](java.md));
- creates the Python venv in `.venv/` and installs `tools/requirements.txt` into it (tasks that
  need a Python package add it there, pinned);
- checks Node (20 or newer) and that `pnpm` starts. Ubuntu's corepack 0.24 cannot run pnpm 12, the
  current "latest"; if `pnpm` does not start, the script installs pnpm 10.34.9 through corepack as
  the global default;
- links a small program against newlib-nano for the ARM926EJ-S, to prove the cross compiler works.

It stops with an error when a package's probe still fails after apt installed it.

Use the venv's tools with `. .venv/bin/activate` or by prefixing `PATH` with `.venv/bin`. NuttX's
build finds kconfiglib's `olddefconfig`, `menuconfig` and friends there (`tools/fw89.py` puts it
first itself). `tools/fw89.py` and the CMake build use the venv's Python for the tools that need
its packages themselves: started with a Python that has no fontTools, `tools/fw89.py` starts
itself again with `.venv/bin/python`, and CMake stops with a message when the tree has no venv
and its Python lacks fontTools. Without `.venv`, run `scripts/setup-toolchain.sh` in the tree.

Fetching uses https only; the container has no ssh.

## Third-party pins

All submodules live in `third_party/`. They are initialised without `--recursive`: FW89 needs none
of their own submodules (the bsp's `third_party/printf` is for its test programs).

| Path | Upstream | Pin | Commit |
|---|---|---|---|
| `third_party/nuttx` | https://github.com/apache/nuttx.git | `nuttx-13.1.1` (latest stable) | `4268617f28ad0ed7e900a081ea1b33c9347458b3` |
| `third_party/nuttx-apps` | https://github.com/apache/nuttx-apps.git | `nuttx-13.1.1` | `3c772ea35b9245972e18999828f7b533e6fc57cc` |
| `third_party/lvgl` | https://github.com/lvgl/lvgl.git | `v9.6.0` (latest v9) | `80ca777e37a2b176770726a02e07a6fb79ef0b39` |
| `third_party/siegsm` | `../siegsm` (local sibling) | `main` | `f09fc58b19af5beb770813114b9cdb449a70bef7` |
| `third_party/sieffs` | `../sieffs` ([upstream](https://github.com/siemens-mobile-hacks/sieffs)) | `main` | `249de53f4f02e3434b57a0e195c32f3b34a99cb2` |
| `third_party/bsp` | https://github.com/Azq2/pmb887x-dev.git | the commit pmb887x-emu uses | `8c288420b1555385f2304e24c87f3cbb733ef68c` |
| `third_party/hwdb` | https://github.com/siemens-mobile-hacks/hwdb | the commit pmb887x-emu uses | `30775c5c725dfbeb9f106fbd85d76440e0d3f115` |
| `third_party/mbedtls` | https://github.com/Mbed-TLS/mbedtls.git | `v3.6.8` (latest 3.6 LTS) | `82e69999f91126589a28b70dd75b69fbcabe2711` |

The initial pins were taken on 2026-12-06. Mbed TLS was updated on 2026-12-08, sieffs on 2026-12-13
and the bsp on 2026-12-21 (to the emulator's 8c28842, which moved the board TOMLs, register
descriptions and CFI dumps to hwdb, added then).

**Moving a pin:** check out the new revision inside the submodule, `git add third_party/<name>`,
and update this table and [../THIRD_PARTY.md](../THIRD_PARTY.md) in the same commit. The bsp and
hwdb pins follow the emulator: take `git -C /workspace/pmb887x-emu-latest/bsp rev-parse HEAD` and
the same for `hwdb`, so the board and register data match the emulator binary. Both are read-only
to FW89 (architecture §3).

## Checks

**Work in a quick loop; run the whole suite rarely.** While working, build the board you
changed and run the one or two tests that cover the change, nothing longer than a few minutes:

```sh
python3 tools/fw89.py build --board el71 --debug                      # the image (about a minute)
python3 test/emu/settings_test.py --board el71 --no-build             # one test, directly
CHECK_TESTS="settings idle" CHECK_BOARDS=el71 scripts/check.sh build emu   # or through check.sh
```

The full `scripts/check.sh` (about ten minutes with `CHECK_JOBS=16`) is the coordinator's: it
runs once per handed-off branch, after the task agent has finished, on the branch merged with
current main, and before a release. Task agents never run it, and never rerun main's failures
to show they aren't theirs. Failures of the full check go to a new task agent that reruns only
the failed tests (`CHECK_TESTS="…" CHECK_BOARDS="…" scripts/check.sh build emu`) until they
pass. Screenshot goldens: an intended change of the screen is noted and its goldens are
regenerated once, at the end of the work (`--update-goldens` of the tests involved), not after
every step. Repeated
runs to measure a rate (a boot loop, ten passes of a flaky test) belong at the end too, or to
a diagnosis that needs them, kept as short as the question allows.

```sh
scripts/check.sh               # all tiers
scripts/check.sh lint          # one or more tiers by name: lint build host emu
CHECK_JOBS=1 scripts/check.sh  # one job at a time, in table order (for debugging)
```

`CHECK_TESTS` takes the names of `emu_tests` (space or comma separated); the build tier and
`emu_prepare` then make only what those tests need (`NEEDED_BY` in check.sh: most tests need
only the debug image). `CHECK_BOARDS` limits the build and emulator tiers to the boards named.
A name that is no emulator test on any of those boards ends the script with an error before
anything is built, and an emulator tier in which no test ran is SKIP, not PASS.

Each tier prints its output, then the summary lists every tier as PASS, FAIL or SKIP with its
wall-clock time. The script exits non-zero if any tier fails.

| Tier | What | State |
|---|---|---|
| `lint` | `scripts/lint.py` over the repository, then its self-tests; then `scripts/library-pins.py`, whose warnings don't fail it ([Library pins](#library-pins)) | implemented |
| `build` | both board images, release and debug | for each board: the bare-metal image (`os/bare/build.sh`, T1.3), the NSH image (`fw89.py build --config nsh`), FW89's image in release and debug (`fw89.py build [--debug]`, every feature in both: D66) and the RAM-boot payloads (`--ram`, bare and debug), all at the same time (with `CHECK_TESTS`, those the tests need); logs in `build/check-build-<board>-<what>.log`. Skipped without `arm-none-eabi-gcc` or fw89img's dependencies |
| `host` | host tests, ctest over `test/host/` (`cmake -S test/host -B build/host`, `cmake --build build/host`, then `ctest -j`); in a run of every tier it runs alongside the build tier (its output, `build/check-host.log`, follows the build's) | implemented: `test/host/tools/` (T0.2), `test/host/fw89img/` (T1.1), `test/host/boardgen/` (T1.2), `test/host/lib/` (T4.1), `test/host/media/` (T5.3), `test/host/flashmap/` (T3.1); more from T4.x, T5.x. After ctest, `scripts/coverage.py` reports the line coverage of `lib/` (gcov; target 80 %) |
| `emu` | emulator tests, when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75` are set | on each board whose fullflash is set, every test of the table `emu_tests` in `scripts/check.sh`, in parallel after a preparation step ([Emulator tests in check.sh](#emulator-tests-in-checksh)); logs in `build/check-emu-<board>-<name>.log` |

### Library pins

FW89's own libraries (sieffs, siegsm, siesexit, sieeeprom, siecamera) are submodules with a `../`
URL. A clone from GitHub can check them out only if the pinned commits are on GitHub.
`scripts/library-pins.py` warns about each pin that isn't on its library's published `main`: it
follows the submodule's origin through the local repositories to the one cloned from GitHub and
reads the `origin/main` last fetched there, without using the network. Local work may pin
unpublished commits. **Before a release or a push of FW89,** push the libraries and run
`scripts/library-pins.py --strict`, which fails for such a pin.

### Emulator tests in check.sh

The emulator tier runs in two steps, each with up to `CHECK_JOBS` jobs at once (default: half the cores):

1. **Prepare** (`emu_prepare`): everything the tests share is built first: the images of the
   build tier, the RAM-boot payloads among them (skipped when that tier passed in the same run), the ESN
   sidecar cache of each fullflash (`emu.py esn`), test/host's `audiod_render`, `amrtool` and
   `pcmdec`, `build/tools/mksieffs` with each board's empty `/data`
   (`build/data-empty/`, which a test's flash carries unless it asks for an erased region), the
   bsp's node_modules (`boot.sh --help`) and the card image `build/check-card.img`. Logs: `build/check-emu-prepare-<what>.log`. With `CHECK_TESTS` only
   what those tests need is made (`NEEDED_BY` in check.sh), in the build tier too.
2. **Tests** (`emu_tests`): one line per test,
   ```sh
   emu_test [--alone] [--lock L] [--parts 'P1 P2 ...'] NAME BOARDS PATTERN SCRIPT [ARGS...]
   ```
   run on each board of `BOARDS` (`'el71 s75'` or one) whose fullflash is set as
   `python3 SCRIPT ARGS... --board <b> --name <tree>-NAME-<b>`, output in
   `build/check-emu-<b>-NAME.log`. A test with `--parts` runs each part as a job of its own,
   `SCRIPT ARGS... --part P --name <tree>-NAME-P-<b>`, log `build/check-emu-<b>-NAME-P.log`
   (`CHECK_TESTS=NAME` runs every part): the parts are independent, each on a phone of its own,
   such as `ramboot`'s bare payload, its fw89 payload without the steps on a full `/data`, and
   each of those steps. When all have finished, each test's (each part's) result and time and its
   log's lines matching `PATTERN` (`grep -E`) are printed in the table's order; the tier fails if
   any test failed or did not run (a test's own skip, exit 77, is printed as SKIP). Jobs start
   longest first, by the times of the last run in `build/check-times.txt`, which every run
   updates, so the order follows the tests' own times (`CHECK_JOBS=1` keeps the table's order);
   jobs without a time yet start first. The `--alone` jobs come last: each starts only once every
   other job has started and fewer than `CHECK_ALONE_JOBS` jobs (default: an eighth of the
   cores) still run, so that they share a quiet host with the last long tests instead of waiting
   for them; `CHECK_ALONE_JOBS=1` runs them one at a time after every other test. `--lock L` runs
   the tests of the lock `L` one at a time (`flock build/check-lock-L`): the Osmocom network
   tests (`gsmnet_test`), whose ports are fixed. The run ends with a summary of each tier's
   time, the emulator tier's prepare and test time, and the longest jobs.

   **Priority.** A loaded host slows every emulator alike, and the run waits for its longest
   jobs: the RAM-boot parts took 3 times as long in the full check (S75 `ramboot:push` 2023 s)
   as alone (662 s). So the jobs off the critical path run at `nice` `CHECK_EMU_NICE` (default
   10; 0 keeps every job at normal priority): on it are the jobs without a time yet and those
   whose last time is at least half the tier's expected length (the longest job's time, or the
   times summed over `CHECK_EMU_JOBS` lanes if that is longer); the tier prints how many. The
   niced jobs take what the others leave, so their phones run slower than the host's clock, and
   their limits are in the phone's time (below): before 2026-12-20 66 scripts had limits in the
   host's, and with `nice` 10 S75 `haltest` took 123 s of its 120 s and a 10 s wait of S75
   `programs` ran out. With their emulators stopped two thirds of the time
   (`tools/emu/starve.py PREFIX`, a harsher slowdown than `nice` gave), both fail with the old
   limits and pass with the new ones.
   The `--alone`
   jobs keep normal priority, and with the others niced they need no near-empty host: they take
   their place in the longest-first order, and each starts while fewer than `CHECK_ALONE_JOBS`
   of them run and fewer than half the cores' worth of jobs run at normal priority (one that
   can't start yet is passed over, not waited for; `CHECK_ALONE_JOBS=1` keeps them one at a time
   after every other test). Before, `reemit` (20 min) began only when fewer than 4 jobs were left
   and ran on after all of them (2026-12-19: minutes 80 to 101 of the tier).

**Adding a test** is one `emu_test` line. Because tests run at the same time, a test
- builds nothing shared: it takes `--no-build` and uses what `emu_prepare` built (add anything
  new it needs there). While the tests run, check.sh sets `FW89_CHECK_PARALLEL=1`, and
  `tools/fw89.py build`, `fw89.py flash` without `--out` and `os/bare/build.sh` (except a HAL test
  program with `--name`) refuse to run;
- writes only files of its own: its instances (`--name`, and suffixes of it) and files named
  after its test, never `build/<board>/flash.bin` and the like (`fw89.py flash --out FILE` names
  the flash, its data image and staging directory);
- judges time by the phone (its clock, its trace times, its console output), not by the host's
  clock: other jobs load the host. `tools/emu/emu.py` has the helpers, the STM's 1 MHz counter
  read through the monitor: `PhoneDeadline(name, s)` (a limit of s seconds of the phone's time:
  `while not d.expired()`), `phone_sleep(name, s)` (pauses between keys, a wait for the UI) and
  `PhoneClock(name)` (`elapsed()`, a span measured on the phone). The emulator's clock follows
  the instructions the phone runs (its `vcpu-timers`), so a starved phone's clock is slow too,
  and never ahead of the host's: a phone-time limit is never shorter than the same host limit.
  `emu.py serial --expect`, `emu.py wait`, `emu.py key`'s pause and a key script's `sleep` are
  in the phone's time. While the STM can't be read (no instance yet, the monitor held by a
  bench) or doesn't move (the emulator paused: gdb, `stop`) the host's time counts; a running
  phone's STM always moves, even in WFI. A wait gives up anyway after 10 times its length of the
  host's. Polling intervals stay host sleeps. A test that has to
  compare the phone with the host's clock is written `emu_test --alone ...`: it runs at the end,
  on a quiet host (above): `nuttx-nsh` (its uptime check, below), the OBEX tests (`obex`,
  `obex-speed`, `reemit`: the "+++" guards and sieobex's timeouts), `power` (the start's
  `CLOCK_REALTIME` against the host's) and `cut-format` (host-time pauses between its keys);
- runs its long, independent stages as parts (`--parts`, an argument `--part P`), so that the
  longest job, which bounds the run, stays short.

Ctrl-C (or SIGTERM) stops every running test: SIGINT to each job's process group, SIGTERM after
10 s, SIGKILL after 5 s more, then `emu.py stop` on every instance of the job that still runs.

**Timings** (wall clock per tier, 32-core host, both fullflashes). "Before" is the old check.sh, one
test after the other, with 37 emulator tests. "37 tests" is this check.sh with the same tests, all
in parallel. "48 tests" is the current table, with T4.3, S8.2, T6.1–T6.3 and T5.1d and `nuttx-nsh`
alone (about 66 s at the end); those runs shared the machine with other agents' check.sh runs (load
average 11–15):

| Tier | Before | 37 tests, `CHECK_JOBS=` 1 / 4 / 8 / 16 | 48 tests, `CHECK_JOBS=` 1 / 8 |
|---|---|---|---|
| build, cold | 2 min 47 s | – / – / 1 min 37 s / – | |
| build, nothing to do | 30 s | 22 s / – / 4–6 s / – | 33 s / 6–9 s |
| host | 2 min 49 s | 2 min 30 s / – / 52–71 s / – | 2 min 47 s / 79–104 s |
| emu | 31 min 49 s | 30 min 48 s / 7 min 48 s / 4 min 46 s – 5 min 42 s / 4 min 59 s | 59 min 14 s / 8 min 43 s – 8 min 49 s |
| whole run | 37 min 25 s (cold build) | 33 min 40 s / – / 5 min 54 s – 6 min 42 s / – | 62 min 34 s / 10 min 9 s – 10 min 42 s |

With 37 tests the emulator tier at 8 jobs took about as long as its longest test (EL71 `audiod`, 4
min 40 s) plus the preparation (5–15 s): 16 jobs were no faster, 4 were 3 minutes slower. The
parallel tests now add up to about 3100 s, so 8 jobs need about 390 s for them, more than the
longest test; 12 reach that floor again (47 tests: 5 min 59 s at 12 jobs against 7 min 31 s – 8 min
50 s at 8). **Why 8** all the same: an emulator test keeps at most about one core busy (QEMU's TCG
thread plus the test script; the 5-minute load average stayed under 11 with 16 jobs), and other
agents run their checks on the same machine, so 8 leaves them most of its 32 cores; `CHECK_JOBS=12`
is there for a quiet machine. Since 2026-12-10 the default is half the cores (16 here, the owner's
choice for faster runs; the 60 tests then took about 6 min of build and prepare and 5–6 min of
parallel tests, with the load under 8). At 16 jobs the host's latency showed in the one check that compares
the phone with the host's clock: the NSH uptime ratio moved from 1.0000 ± 0.0004 to 1.006, against a
1 % limit. That is why `nuttx-nsh` runs alone; alone it stayed within 0.9988–1.0014, while other
checks ran on the machine.

**2026-12-19** (4 boards, 283 emulator jobs, the machine shared with other agents, load 40–57).
The run before took 2 h 21 min: build 8 min, host 6 min 35 s, emu 2 h 7 min, 13 jobs at once,
the emulator tests one RAM-boot test each and erase-drives alone. With the RAM-boot and imgcheck
tests in parts, 24 emulator jobs, the host tier during the build and the RAM payloads built with
the other images: build 11 min (cold: every image's build folder new), host 5 min 20 s (alongside,
so not in the total), emu 82 min (prepare 3 min 15 s, then 79 min for the tests). The S75
`ramboot-mmc` took 90 min whole and 46–48 min in parts: without the fill before them, the big file
and the push each write the volume's free space to reach its end, so the parts write about 3
times what the whole test did, and the emulator's flash programs set the time
(doc/emu-gaps/2026-12-18-flash-programs-slow.md; the EL71's `ramboot` `big` took 13 min alone and
19 min among 24 jobs). Since 2026-12-20 the steps on a full `/data` start from the ballast
(doc/ramboot.md "Ballast", the owner's "Yes" to its coverage); the fill to the volume's end stays.

The measured values agree across the runs: 37 tests at 8 jobs three times and at 1, 4 and 16 once,
47 tests at 8 jobs four times, at 12 once and at 1 once, 48 tests at 8 jobs three times and at 1
once, and the old serial run. The values that differ between two runs vary in serial runs too, or
for reasons the job count doesn't change: the host's clock (power's `CLOCK_REALTIME`; the trace
times of what the tests send, in power and powerd, and so the watchdog-hang test's missed heartbeat,
1062–1459 ms; the player's "played to" of a track skipped by a key; the idle widget's positions; the
key-log's first event; the key presses in audiod's underrun test; the CPU load flac-dsp samples),
random input (nor-data's power cuts and RWW address range), the 10 ms tick (svc 30 or 40 µs a round
trip; dr_flac 620 or 630 ms), the phase of the PCM blocks (the silence between the DSP test's tones,
15–45 ms: its WAV holds only what the PCM stream played, so dsp_test.py splits tones at 10 ms), the
GSM test's frame number (633, once 643: the SCH one multiframe later; printed, not judged) and small
jitter (audiod's correlations 0.9994 or 1.0000, positions ±0.05 s, tone lengths ±16 ms, beep levels
±0.1 dB, display ±1 µs, card throughput 1119–1125 KiB/s). One depends on the load: the longest
PM_WADOG interval of the release image (`fw89-release`) was 1010 ms, one tick late, in every
parallel run on at least one board and 1003 ms in every serial run since the tick follows the STM
(D47); power's reaches 1010 ms serially too. The window is 0.45–2.2 s, so both stay parallel.

Races the parallel runs exposed, all of them in the tests and possible serially too, fixed:
boardgen's temporary file (now per process), `test_mediad`'s work directory (made by CMake), console
patterns without a line end (a value read from a line still being written; audiod_test's and
player_test's helpers), card_test's stack warning (printed after the answer) and its END held at
start (released at boot, so its "input: END released" line can't split an answer), and
test_audiod_render's volume levels (audiod_render sometimes ends with one more silent block).

### Lint rules

`scripts/lint.py` needs only Python 3, not the venv. It scans every file Git would commit
(tracked, plus untracked files that are not ignored) except `third_party/` and `test/lint/`.
Each violation is printed as `rule: path[:line]: message`.

| Rule | What it refuses |
|---|---|
| `layering-nuttx` | `#include <nuttx/…>` or `<arch/…>` outside `os/` |
| `layering-regs` | a register header outside `hal/`, `os/nuttx/arch/` and the bare-metal test programs (`test/hal/`, `test/emu/el71/dsp-hello/`; the GSM tests go through `hal/tpu` and `hal/rf`): anything under a `regs/` directory (FW89's shim `hal/regs/pmb887x.h`), the bsp's generated `gen/cpu.h`, `gen/dsp.h`, `gen/board*.h`, `gen/peripheral/…`, and `pmb887x.h` / `pmb887*_regs.h` / `pmb887*_dsp.h` |
| `layering-lib` | in `lib/`, an include other than a C17/POSIX header, a public header of a library in `lib/` (`lib/<name>/include/…`) or a `"…"` file inside `lib/` |
| `layering-apps` | in `apps/`, a `<…>` include other than `<fw89/…>` or a C17/POSIX header, or a `"…"` include that leaves the app's own directory `apps/<app>/` |
| `spdx` | a `.c .h .S .py .ts .mjs .sh .cmake` file or `CMakeLists.txt` without `SPDX-License-Identifier:` in its first 20 lines |
| `blob-size` | a file over 512 KiB outside `test/fixtures/` |
| `blob-name` | a file named `user-rom*`, `*.bin`, `*.fbk` or `*.esn` (any case) |
| `blob-hash` | a file whose SHA-256 is listed in `scripts/blob-hashes.txt` |
| `merge-marker` | a text file with a line starting `<<<<<<< ` or `>>>>>>> ` (an unresolved merge) |

- **Exceptions** to `blob-size` and `blob-name` go in `scripts/blob-allowlist.txt`, one glob per
  line with the reason in a comment. There are no exceptions to `blob-hash`.
- **`scripts/blob-hashes.txt`** holds the hashes of the EL71v45 DSP startup streams (the
  containers and sparse images the bsp's `extract_dsp_firmware.pl` writes, and the bsp's own
  `user-rom-siemens-080*.inc` copies). Add the hash of every vendor blob a new tool extracts. The
  hash rule checks every scanned file, not only `dsp/` and `test/`, because hashing the whole
  repository is cheap.
- **Self-tests:** each directory in `test/lint/` is a small repository tree with an `EXPECT` file
  naming the rules it must trip (or `pass` for the clean tree). `lint.py --self-test` scans each
  tree on its own and fails unless exactly the expected rules fire. A new rule gets a new case.

### Host tests

`test/host/CMakeLists.txt` is a standalone CMake project (it doesn't touch the firmware build).
Each subdirectory adds its tests with `add_test`; Python tests run as `unittest` modules under
`.venv/bin/python` and keep temporary files in `build/host-tests/`. `test/host/tools/` tests the
emulator driver's PNG comparison, the WAV analysis and the HAL test runner's verdict
(`tools/emu/haltest.py`) with synthetic inputs.
`test/host/platform/` runs platform/input's state machine (`input_core.c`) and names with ASan and
UBSan, once per board against boardgen's `board.h`, which it generates at configure time, and
platform/sd's CID, CSD and TRAN_SPEED decoding (`test_sd.c`).
`test/host/fw89img/` runs fw89img's TypeScript tests with Node (one ctest per test file) and its
typecheck; the tests on real fullflashes run when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75`
are set.
`test/host/flashmap/` runs `platform/flashmap` on each board's boardgen tables with a RAM model of
`hal/cfi` (`fake_cfi.c`, the chips of [hw/nor-flash.md](hw/nor-flash.md)) under ASan and UBSan:
only the data region is handed out, any other address panics, the S75's parameter blocks erase as
four. `test_cfi_amd` runs the real NOR driver (`hal/src/cfi`, `hal_cfi_put` included) and the
flash map against a bus-level model of the owner's S75 flash, two Spansion S29WS256N dies
(`amd/amd_chip.c`), with the S75's RAM-boot rules: the ID, program and erase cycles, a protected
sector, DQ5, write-buffer abort and time-out, reads of other banks while one is busy, and
`hal_cfi_put` stopping every cycle outside the AMD sequences or the stock FFS volumes.

**Power cuts on the host** (`test/host/lib/cut.h`, D28): tests of code that replaces files on
`/data` link `cut.c` with `FW89_CUT_WRAP` (`-Wl,--wrap=` for `write`, `pwrite`, `fsync`,
`rename`, `unlink`; GNU ld). Each wrapped call is a step, and `rename()` refuses a taken name
with `EEXIST`, as FW89's NuttX does (patch 0007). `cut_run(n, mode, fn, ctx, &ret)` runs `fn` in
a forked child that dies before step n (`CUT_STOP`), after writing half of that write
(`CUT_HALF`), or has that call fail with EIO and goes on (`CUT_FAIL`); calling it with n = 1, 2, …
until it returns `CUT_NOT_REACHED` covers every step, and the parent then checks what a reader
finds. `cut_arm()` makes calls fail in the test's own process. `test_safefile`, `test_settings`
and `test_mediad` use it.

## Image tool

`tools/fw89img/fw89img` (TypeScript, T1.1) makes images (`mkimage`), builds emulator flashes
from a fullflash (`build-flash`), checks the kept regions (`verify`) and describes a fullflash
(`inspect`). Usage, the board-file format and the byte layouts of the image header and the stock
region are in [../tools/fw89img/README.md](../tools/fw89img/README.md).

```sh
tools/fw89img/fw89img build-flash --board el71 --base "$FW89_FULLFLASH_EL71" \
  --image build/el71/fw89-el71.img --out build/el71/flash.bin
```

- **Dependencies** are pinned in `tools/fw89img/package.json` and `pnpm-lock.yaml` (npm
  registry) and installed by `scripts/setup-toolchain.sh`: `smol-toml` (board files), `tsx`
  (runs the TypeScript), and `@sie-js/fw` 1.3.0 for `inspect`'s list of stock partitions.
- **Why `@sie-js/fw` and not `@sie-js/ffs`:** `@sie-js/ffs` exports only its file-system API;
  `findPartitions()` isn't exported and returns only the FFS partitions. `@sie-js/fw`'s
  `analyzeFlashLayout()` reads the stock firmware's whole region table (BCORE, EELITE, TEGIC,
  FFS_*, EEFULL, EXIT), the table that research/flash-and-boot.md was written from. It is
  loaded only by `inspect`; `build-flash`, `mkimage` and `verify` never import it.
- **ESN:** `build-flash` copies the base's sidecar (`BASE.esn`, else `build/cache/esn/`) to
  `OUT.esn`. Run `python3 tools/emu/emu.py esn BASE --device siemens-<board>` once per base to
  fill the cache.

C code under test is built by the same project (`check.sh` runs `cmake --build` before `ctest`)
with the host compiler, `-Werror`, and AddressSanitizer plus UndefinedBehaviorSanitizer.
`test/host/media/` builds `lib/tags` and `services/mediad`; its tests write to
`build/host/media-work/`.

### Media fixtures

`test/fixtures/media/gen.py` writes the tag and library fixtures at test time; nothing it makes
is committed. It needs only Python 3 and Pillow (from `tools/requirements.txt`): every container
(ID3v1/v2, MP4, FLAC, Ogg, RIFF, ADTS, AMR) is written byte by byte, and Pillow draws the cover
images. The expected values come from Python's own codecs. `ffprobe` (FFmpeg) was used once, by
hand, to cross-check the generated files; the tests don't need it.

```sh
.venv/bin/python test/fixtures/media/gen.py tags tmp/fixtures      # + tmp/fixtures/expected.json
.venv/bin/python test/fixtures/media/gen.py covers tmp/covers      # + tmp/covers/covers.json
.venv/bin/python test/fixtures/media/gen.py library tmp/lib -n 1000 --card "$PWD/tmp/lib/card"
```

`library` writes a card under `OUTDIR/card` and `OUTDIR/library.json`. `--card` is the absolute
path mediad will see the card at, for the absolute entries in the generated playlist (`/card` for
a card image in the emulator).

The host build also makes `build/host/media/mediatool`, which drives mediad's core on a
directory (see the top of `test/host/media/mediatool.c` and `doc/mediad.md`):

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

`test/fixtures/card/gen.py` makes the cards of the card tests (T3.4); nothing it makes is
committed. It needs `mkfs.vfat`, `fsck.vfat` (dosfstools) and mtools, which
`scripts/setup-toolchain.sh` installs. Every tree holds the same files: long names, Cyrillic and
CJK names, a deep directory, 120 files in one directory, an empty file and a 4 MiB `bench.dat`
for read throughput. File contents are the stream of `fw89 fs write PATH SIZE SEED`, so the phone
can check a file by seed or by CRC-32; the manifest lists path, size, seed and CRC-32.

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

```sh
build/host/audio/pcmdec -o out.raw -s 1500 -p 44100 FILE   # JSON info; s16 PCM to out.raw
qemu-arm build/host/audio-arm/pcmdec.elf FILE              # the same on the ARM build
build/host/audio/decfuzz FILE 300 SEED                    # damaged copies, under ASan/UBSan
```

## Emulator driver

`tools/emu/emu.py` runs pmb887x-emu headless in the background, one named instance at a time per
name. Prefix instance names with your worktree name (`emu-…`, `handover-…`) and stop every
instance you start. Run it with the venv's Python, or any Python 3.11+ that has numpy and Pillow
(`shot --compare` and `audio.py` need them; `start`, `key`, `shot` and `serial` don't).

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
  emulator's board D with the Spansion S29WS256N on every flash chip select (the owner's S75:
  `siemens-s75+spansion`; `+spansion-dyb` with every sector protected at power-up), as a board
  file of its own in the run directory. `--serial`, `--wav`, `--sdcard`,
  `--accessory`, `--startup`, `--gdb` (port 1234, so one instance at a time), `--trace`,
  `--trace-io`, `--trace-log`, `--trace-time` are passed to the emulator; any trace goes to
  `trace.log`. `--icount shift=3,sleep=off` clocks the CPU by instructions (8 ns each, the
  emulator's `--qemu-icount`), for speeds that don't depend on the host. `PMB887X_MEMORY_TIMING=1`
  in the environment turns on the memory cost model (`--memory-timing`). Arguments after `--` go to QEMU, for example `-- -rtc base=2025-01-01T12:00:00`
  for a fixed clock (the phone adds its own time-zone setting) or `-icount shift=3,sleep=off`.
- **Flash writes:** the emulator opens the flash read-only by default, so whatever the phone
  programs is gone after `stop`. `--rw` keeps it in the copy, `build/run/<name>/flash.bin`
  (written back about 1 s after a change and completely when the VM stops); to boot it again,
  copy it elsewhere first, since `start` clears the run directory.
- **Serial console:** USART0 is connected to a bridge that appends everything to `serial.log`.
  `serial --expect` and `wait --serial` search the whole log; `serial --send T --expect R` only
  searches what arrives after the send. `--send` understands `\r`, `\n` and `\xNN`. Headset
  accessories take the console lines, so the console is silent in headset tests.
- **Serial boot:** `start … --serial --wait-serial` starts the emulator in its boot ROM's UART mode
  (the emulator's `--wait-for-serial`) instead of the bootcore, and the bridge also offers the
  console as a pty, `build/run/<name>/serial.pty`, that behaves like a USB-serial adapter. The
  bsp's loader then runs as on hardware: `third_party/bsp/boot.sh -d build/run/<name>/serial.pty
  --speed 921600 PAYLOAD`. Everything still lands in `serial.log`, and `serial --send` works after
  `boot.sh` is stopped (RAM boot, [ramboot.md](ramboot.md)).
- **Scripts:** one command per line: `sleep S`, `key K[:ms] …`, `shot NAME` (to
  `OUTDIR/NAME.png`), `send TEXT` (to the serial console, with the same escapes as `--send`),
  `expect REGEX [TIMEOUT]` (each expect searches after the previous match or send), `# comment`.
  `capture NAME <start options> --script FILE --out DIR` starts, runs the script and stops.
- **GSM network and SIM:** `--gsm cell` (the built-in cell, default), `--gsm off`,
  `--gsm trxmux[:HOST:PORT]` (the Osmocom network of `tools/gsmnet/gsmnet.py`, default
  127.0.0.1:5750) or `--gsm osmotrx:HOST:PORT`. The built-in cell takes `--gsm-arfcn N`,
  `--gsm-pcs1900` and `--gsm-gsmtap HOST` (GSMTAP to UDP 4729; `tools/gsmnet/gsmtap.py capture`
  records it). The virtual SIM takes `--sim virtual|none`, `--sim-imsi`, `--sim-operator`,
  `--sim-ki`, `--sim-pin1` and `--sim-storage FILE` (used in place, created when missing). Results
  and recipes: [research/emulator-gsm.md](research/emulator-gsm.md).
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
- **ESN:** for a stock fullflash without `<flash>.esn`, the first start lets the emulator search for
  the ESN; the driver keeps the sidecar in `build/cache/esn/<sha256>.esn`. When a sidecar exists
  (`<flash>.esn`, else the cache entry for the flash), the driver passes its ESN and IMEI with
  `--siemens-esn`/`--siemens-imei`. Tools that build a flash from a base run
  `emu.py esn BASE --device D --out <flash>.esn` (or call `emu.ensure_esn`), because the emulator
  can't identify a flash whose firmware slot was replaced and ignores a sidecar next to it
  ([research/emulator-audit.md](research/emulator-audit.md#esn)). FW89 doesn't need a sidecar:
  without one the emulator's OTP holds its default test identity (IMEI 490154203237518, ESN
  12345678), which FW89 reads as its IMEI. `emu.py start --siemens-imei I --siemens-esn E` gives
  the OTP those instead and ignores any sidecar; the tests that show the IMEI (settings,
  imei) pass test values that way, so no phone's own IMEI reaches a screenshot or golden.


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

`os/bare/build.sh el71|s75` builds the bare-metal first light (T1.3), outside `fw89.py`:
boardgen into `build/<board>/gen-bare/` (not `gen/`, which on the S75 and the S68 is the phone's
view of its shared image, D84), then `hal/` and `os/bare/` compiled with
`arm-none-eabi-gcc`, linked with `os/bare/fw89-bare.ld` into `build/<board>/fw89-bare.elf`, and
`fw89img mkimage` writes `build/<board>/fw89-bare.img`. It prints a banner, tests SDRAM and then
`HB <n>` once a second on the serial console. `test/emu/bare_hello.py --board B` builds it, makes
a flash, runs it and checks the serial lines, the PMIC watchdog toggles in the GPIO trace and
the kept regions:

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/bare_hello.py --board el71 --heartbeats 120
```

The same script builds the HAL test program (T2.3): `os/bare/build.sh B haltest SUITE.c...`
links `test/hal/main.c`, `test/hal/tap.c` and the given suites into `build/<board>/haltest.elf`
and `.img` ([HAL tests](#hal-tests)).

**Include paths:** `hal/` sources get `-Ihal/include -Ibuild/<board>/gen-bare -Ihal/regs
-Ithird_party/bsp/lib/gen`, in this order. `hal/regs/pmb887x.h` explains why: the bsp's
generated register header includes `<pmb887x.h>`, which must find the shim, and the bsp's `gen/`
has a `board.h` of its own. Other layers get neither `hal/regs` nor the bsp, except the HAL tests in `test/hal/`, which
check register state: they get `hal/`'s paths plus `-Ios/bare`.

**Early boot contract:** `hal/src/boot/head.S` (entry `__start` at 0xA0080100) calls
`hal_boot_early()` and then `fw89_os_start(boot_flags)`, which the OS layer provides
(`hal/include/hal/boot.h`). Until `fw89_os_start` has copied `.data` and cleared `.bss`, code
may only use the stack (top of SRAM) and variables marked `HAL_SRAM_NOINIT`.

## HAL tests

HAL drivers are tested without NuttX (T2.3): a test program built on `os/bare` runs in the
emulator and reports TAP on the serial console, and `tools/emu/haltest.py` judges it.

```sh
export FW89_FULLFLASH_EL71=… FW89_FULLFLASH_S75=…
python3 tools/emu/haltest.py --board el71                          # every suite, about 8 s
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
  `boot` suite checks that init. Loading through the boot ROM's serial boot, as the bsp's tests
  do, was not chosen: it skips the bootcore and `hal_boot_early()`'s starting state, needs a
  host-side loader, and limits the program to 96 KiB of SRAM. Building a flash costs about a
  second.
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
   so check.sh's emulator tier picks it up. Until T2.2, add the driver's own sources to
   `hal_src` in `os/bare/build.sh`.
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
8. Run it on both phones.

**Selftests** (`test/hal/selftest/`, never run by default): `fail` has a deliberately failing
assertion between two passing ones (check.sh runs it on the EL71 with `--expect-fail`); `crash`
executes an undefined instruction and shows the PANIC report.

S0.3's DSP harness (`test/emu/el71/dsp-hello/`) is not built on `os/bare`: it links the bsp's
runtime and the bsp's DSP and EL71 audio drivers, which FW89 has no HAL for yet (T3.6). Its
`run.py` judges its TAP output with `haltest.py`'s checks.

## Building FW89

```sh
python3 tools/fw89.py build --board el71             # release: build/el71/fw89-el71.img, .elf, .map
python3 tools/fw89.py build --board sgold2-132x176 --debug  # the S75 and S68 image (D84):
                                                     # build/sgold2-132x176-debug/fw89-sgold2-132x176.img
python3 tools/fw89.py build --board s75 --debug      # the same image, by one of its phones
python3 tools/fw89.py build                          # every image (--board is repeatable)
python3 tools/fw89.py build --board el71 --config nsh   # NuttX's NSH image: build/el71/nuttx-nsh.img
python3 tools/fw89.py flash --board el71             # build/el71/flash.bin from $FW89_FULLFLASH_EL71
python3 tools/fw89.py run --board el71 --seconds 20  # build, flash, boot, print the serial console
python3 tools/fw89.py run --board s75 --sdcard tmp/card/card  # with a memory card: a directory or FAT image (D25)
python3 tools/fw89.py run --board el71 --data-dir tmp/data  # /data pre-loaded with the files in tmp/data
python3 tools/fw89.py flash --board s75 --no-samples  # without the sample music in /data/music/samples
python3 tools/fw89.py mkdata --board s75 --dir tmp/data --out tmp/data.img  # just the sieffs image of /data
python3 tools/fw89.py flash --board el71 --blank-data  # /data erased: the first boot formats it
python3 tools/fw89.py clean [--board el71] [--debug|--release]
```

`build` prints only its steps, the `size` line and a summary (image bytes and share of the fw
region, static SDRAM and SRAM); NuttX's output goes to `build/<board>/nuttx-<config>.log`
(`-v` shows everything). `--fresh` makes the NuttX tree and the CMake directory afresh; `-j N`
sets the parallelism (default: all CPUs). With `ccache` installed (`scripts/setup-toolchain.sh`)
the compilers of NuttX, phoneME and the userland run through it (`FW89_CCACHE=0` turns it off):
a fresh NuttX tree, which any change to a defconfig, Kconfig or NuttX patch makes, rebuilds every
object of every image, and then most come out of the cache (EL71 RAM payload with `--fresh` at
`-j 8` on a busy host: 155 s without, 118 s with the cache warm; 4129 of 4131 compiles hit). `run` names its emulator instance `<tree>-run-<board>`
(`--name` to change it), passes arguments after `--` to QEMU, stops the instance at Ctrl-C or
after `--seconds` (`--keep` leaves it running), and takes `--no-build`. `flash` and `run` take
`--base FILE` instead of the environment variable, and `--debug` and `--config` like `build`.
`flash` and `run` (and `mkdata`) build `build/tools/mksieffs` (the sieffs driver's own
`tools/sieffsimg`, from `third_party/sieffs`; only what is committed there is built) and make a
sieffs volume of the board's data region (D67, D68: `FFS_0` in the phone's layout, ELKA on the
EL71, SGOLD2 on the S75), which `fw89img build-flash --data-image` writes. By default it
holds the sample music of `assets/samples/` in `/data/music/samples/` (D37; one file per format,
made by `tools/samples/gen.py`, see `assets/samples/PROVENANCE`) plus, with `--data-dir`, the
files of that directory: both are copied into `<out>/data-staging/`, the directory itself is not
changed, and its files win over a sample at the same path. `flash --out FILE` writes the flash to
FILE, the data image to FILE's stem + `-data.img` and stages in FILE's stem + `-data-staging/`
(tests that run in parallel use it). `--no-samples` leaves the samples out.
Without `--data-dir`, `/data` is an empty volume, the one FW89's own format writes on an erased
region (`build/data-empty/<layout>-<blocks>x<KiB>k.img`, made by mksieffs once and reused), so
that the first boot mounts it instead of formatting for minutes (D134); `--blank-data` leaves
the region erased and the firmware formats it at its first boot (the tests of the format, a first
boot and Erase drives do).
The image itself carries the stock data it uses (DSP stream, audio script, MIDI bank, NTC table,
SRT tones), bundled at `build` from `FW89_FULLFLASH_<BOARD>` (D124); flash map 5 has no stock
region (D136). `mkdata` images
only `--dir`. The emulator keeps
nothing the phone writes unless the instance is started with `emu.py start --rw`.

A RAM-boot payload (`--ram`) builds no data image: it mounts the phone's own FFS partitions
from the flash with its changes in RAM ([ramboot.md](ramboot.md), D68).

**Images and phones (D84).** A flash image is built per image of `boards/images.toml`: the EL71
has its own (`el71`), the S75 and the S68 share `sgold2-132x176`, which finds the phone at start
([architecture.md](architecture.md#3-boards) section 3). `--board s75` or `s68` builds that shared
image, once, and then gives each of its phones its view of it in `build/<phone>[-debug]/`:
`fw89-<phone>.img` and `.elf` (hard links to the image's), `gen/flashmap.json` (the phone's own
map, naming the image), the image's `gen/board.h` and `board.c`, and a file `image` with the
image's name. `flash`, `run` and the emulator tests work on those as before. Two builds of one
image wait for each other (`build/<image>[-debug].lock`). The image carries each of its phones'
stock data (DSP stream, NTC table, audio script, MIDI bank, SRT tones), bundled at build time
from `FW89_FULLFLASH_<PHONE>`, and reads nothing of it from the phone (D124); `flash` (fw89img
`build-flash`) checks the phone's kept regions, per phone. NuttX's
NSH image, the bare-metal image and the RAM-boot payloads are built per phone, as before, each
with board data of its own (`build/<phone>-nsh/gen/`, `build/<phone>/gen-bare/`,
`build/<phone>-ram[-debug]/gen/`), so building them never changes a phone's view.

### What `build` does

Following [spikes/S0.1-nuttx.md](spikes/S0.1-nuttx.md), "Recommended build flow":

1. **boardgen** writes `OUT/gen/` (`board.h`, `board.c`, `defconfig.fragment`, `flashmap.json`;
   for a shared image `flashmap-<phone>.json` per phone).
2. **NuttX tree** `OUT/nuttx-<config>/`, made afresh when a pin (nuttx, nuttx-apps,
   sieffs), the configuration (the config's `defconfig`, `configs/common/*.defconfig`, the
   boardgen fragment), a `Kconfig` under `os/nuttx/` or a patch in `os/nuttx/patches/` changed,
   otherwise reused:
   - `nuttx/`, `apps/`: `git archive` of `third_party/nuttx` and `third_party/nuttx-apps`, plus
     the `.version` file `git describe` would give;
   - `nuttx/fs/sieffs/sieffs/`: a copy of `third_party/sieffs`, which FW89's patch 0005
     compiles;
   - FW89's NuttX patches applied to that copy ([NuttX patches](#nuttx-patches));
   - `fw89/`: `hal/`, `os/nuttx/`, boardgen's `gen/` and the bsp's `lib/gen`, plus the fragment
     as `configs/common/boardgen.defconfig`. These are synced on every build: a file is copied
     only when its content changed, so Make rebuilds only what changed, and a file deleted in
     the source is deleted in the copy (`sync/` lists what was copied);
   - configured with `tools/configure.sh -l -a ../apps ../fw89/os/nuttx/boards/pmb887x/configs/<config>`,
     with the venv first on `PATH` (kconfiglib).
3. **NuttX with Make:** `make context`, then `make -C arch/arm/src head.o board/libboard.a`,
   then `make export`. The export leaves out the chip's head object and, unless the final link
   ran, `libboard.a`, so both are built first; the head is copied to `OUT/nuttx-<config>/head.o`.
   The export package is unpacked into `OUT/nuttx-<config>/export/`, again keeping files whose
   content didn't change, so CMake recompiles only what a header change touches. Its
   `scripts/ld.script` (the board's, still with `#include <nuttx/config.h>`) is preprocessed into
   `OUT/nuttx-<config>/ld.script`.
4. **CMake** (`CMakeLists.txt`, toolchain `cmake/arm-none-eabi.cmake`, Ninja, in `OUT/cmake/`)
   builds the userland against the export and links `OUT/fw89-<board>.elf`: the head object
   first, then FW89's objects, then one `--start-group` with FW89's libraries and every library
   in the export's `libs/`; `-T ld.script --entry=__start --gc-sections`, map in
   `OUT/fw89-<board>.map`.
5. **Image:** `fw89img mkimage --flashmap OUT/gen/flashmap.json` flattens the ELF (what
   `objcopy -O binary` would do) and fills in 0x00–0xFF, with the debug flag for `--debug`. The
   build fails if the image is larger than the fw region of `flashmap.json`. A shared image is
   made with its first phone's map; its header names the image (`132x176`), has hardware ID 0
   and lists only the regions it places (fw and apps; header version 2), the same on each phone, so
   `build-flash` takes it with either phone's map.

`--config nsh` runs steps 1 and 2, a plain `make`, and step 5 on NuttX's own `nuttx` ELF:
`OUT/nuttx-nsh.elf` and `.img` (NSH on the console, ostest, assertions, the FIQ selftest).

NuttX's CMake build doesn't support ARM926, and Make writes into its own tree, the apps tree and
the board's `src/`; hence Make, in a copy (`third_party/` is never written).

### NuttX patches

The NuttX submodule is never modified (D4, D28). FW89's few changes to NuttX are patches in
`os/nuttx/patches/`, which `tools/fw89.py` applies in name order to the `git archive` copy in
`OUT/nuttx-<config>/nuttx/` with `git apply` (no fuzz, paths relative to NuttX's top
directory). A patch that doesn't apply stops the build with `git apply`'s message
(`fw89: error: os/nuttx/patches/NNNN-….patch does not apply to third_party/nuttx (<tag>); rebase
it …`); changing, adding or removing a patch makes the tree afresh. Each patch starts with a
header saying what it changes and why, and must be rebased when the NuttX pin moves.

| Patch | Changes | Why |
|---|---|---|
| `0002-fat-lfn-utf8-short-names.patch` | `fs/fat`: `fat_path2dirname()` narrows the long name (UCS-2 with `CONFIG_FAT_LFN_UTF8`) character by character before trying it as a short name, and terminates it | with `CONFIG_FAT_LFN_UTF8` it read the UCS-2 buffer as a C string: `big5.dat` was created as `B`, and files that have only a short name (as mtools and Windows write `README.TXT`) couldn't be opened on `/card` (T3.4, `test/emu/card_test.py`'s image card) |
| `0003-fat-read-only-media.patch` | `fs/fat`: a block driver whose geometry says it isn't write-able is mounted read-only (it was refused with `EACCES`); open for writing, `O_CREAT`, `O_TRUNC`, unlink, mkdir, rmdir and rename fail with `EROFS`, and `fat_hwwrite()` refuses as a backstop | written for RAM-boot images that kept the card read-only (until D38's amendment of 2026-12-10); NuttX's `mount()` ignores `MS_RDONLY`, and a driver that refuses writes leaves FAT with a cached directory entry it can't write back, after which every read of the card fails until it is remounted (T7.5, `test/emu/ramboot_test.py`). Now it makes physically write-protected cards mount read-only |
| `0004-fat-full-length-short-names.patch` | `fs/fat`: `fat_path2dirname()` tries names of up to 12 characters (8 + dot + 3) as short names, not 11 | a file stored with a short name only (as mtools and Windows store names that fit 8.3) whose name uses all 12 characters, such as `hellodec.elf`, gave `ENOENT` (S9.1; `test/emu/card_test.py`'s image card has `fullname.dat` and `UPPERNAM.TXT`) |
| `0005-sieffs.patch` | `fs/sieffs/`: NuttX's binding of the sieffs driver (`CONFIG_FS_SIEFFS`, with the block layout, the volume's name, the piece size and the record index's size; `stat()` on a read-only volume reports no write permission, which the Files app reads), compiled from `fs/sieffs/sieffs`, where `tools/fw89.py` copies `third_party/sieffs`; `fs/Kconfig`, `fs/Makefile`, `fs/mount/fs_mount.c` (the MTD file systems' table, `sieffs`) | the phones' own file system on `/data` (doc/decisions.md D67, D68); the driver itself has no NuttX dependency and stays in its own repository |
| `0007-rename-no-replace.patch` | `fs/vfs/fs_rename.c`: a mount point's `rename()` no longer removes a taken target before the file system's rename, which refuses it (`EEXIST`, `EISDIR`, `ENOTDIR`); a directory is still never moved into its own subdirectory. `fs/fat`: a new name that finds the old entry itself (another case of the same name) renames it | the phones' firmware refuses a taken name and Files asks for another one (doc/decisions.md D28, amended 2026-12-11); the removal also lost a file renamed to another case of its own name, on sieffs and FAT |
| `0008-stack-overflow-report.patch` | `sched/sched/nxsched_checkstackoverflow.c`: a stack whose bottom `CONFIG_STACKCHECK_MARGIN` bytes were touched calls `up_stack_overflow()` (declared in `include/nuttx/arch.h`) instead of `DEBUGASSERT`; `STACKCHECK_MARGIN` may be set with `STACK_COLORATION` alone | release builds check too, and the panic names the thread (doc/decisions.md D83); `DEBUGASSERT` is compiled out of release builds, and an overflow of the UI thread silently corrupted powerd's stack |
| `0009-fat-extents-pin.patch` | FAT `FIOC_FATEXTENTS` returns an open file’s physical sector runs and pins its clusters against writes and truncation | RAM-boot paging reads `fw89.img` directly from sectors so the pager can run even while another thread owns the FAT lock ([D89](decisions.md)) |
| `0012-cond-timeout-waiters.patch` | `libs/libc/pthread`: a timed-out `pthread_cond_clockwait()` takes itself off the condition's waiter count, or consumes the post a signaller already sent it | the count only grew, so each broadcast posted once for every waiter that had ever timed out, and later waits on that condition returned at once: the video engine's 20 ms wait ran about 2,000 times a second, 10–27 % of the ARM's time while a video plays ([video.md](video.md#benchmark-set-2026-12-17)) |

In the debug console, `fw89 paging` reports the mode, page and frame counts, heap bytes returned,
soft faults, card fills, evictions, retries, total and maximum fill time in microseconds and
faults from locked code or with interrupts disabled. `fw89 paging drop` clears the cache for
a cold run. Use it only with the backing card inserted. See [RAM boot](ramboot.md#demand-paging).

To make or rebase a patch, change a scratch copy of the NuttX files and write a `diff -u` with
`a/` and `b/` prefixes relative to NuttX's top directory below the header.

### codec-helix patches

`third_party/codec-helix` stays at an upstream commit. FW89's changes not yet upstream are
`git format-patch` files in `services/audiod/decoder/patches/`, ready to send upstream (`git am`
takes them). The SPDX line and a note sit after the `---` line, where `git am` ignores them.
`services/audiod/decoder/CMakeLists.txt` copies `src/` into the build tree and applies them in
name order with `git apply`; a patch that doesn't apply stops the configure step. The copy's
target is marked `FW89_THIRD_PARTY`, so it builds without FW89's warnings and include check, as
under `third_party/`. Once upstream has a patch, move the pin to include it, delete the patch,
and update the commit in [THIRD_PARTY.md](../THIRD_PARTY.md).

### Build directories

| Path | What |
|---|---|
| `build/<board>/` | release build: `fw89-<board>.elf`, `.img`, `.map`, `flash.bin`, `gen/`, `boardgen.log`; the bare-metal images (`fw89-bare`, `haltest`, …) with their own `gen-bare/` |
| `build/sgold2-132x176/`, `-debug/` | the S75 and S68 image's build, as above; `build/s75[-debug]/` and `build/s68[-debug]/` then hold each phone's view of it (`fw89-<phone>.img`, `.elf`, `gen/`, `image`) and its flashes |
| `build/<board>/nuttx-fw89/` | NuttX tree of the release build: `nuttx/`, `apps/`, `fw89/`, `export/`, `head.o`, `ld.script`, `tree.json` (what the tree was made from) |
| `build/<board>/nuttx-fw89.log` | NuttX's configure and Make output |
| `build/<board>/cmake/` | CMake build directory of the userland |
| `build/<board>/nuttx-nsh/`, `nuttx-nsh.{elf,img,log}` | the NSH image (`--config nsh`) |
| `build/<board>-debug/` | the same for `--debug`, with the tree `nuttx-fw89-debug/` |
| `build/<board>-ram/`, `build/<board>-ram-debug/` | RAM-boot builds (`--ram`, [ramboot.md](ramboot.md)): `fw89-<board>.bin` (the `boot.sh` payload), `.elf`, `.map`; trees `nuttx-fw89-ram[-debug]/`; `build/<board>-ram/fw89-bare.bin` from `--config bare --ram` |

### Release and debug

| | release | debug (`--debug`) |
|---|---|---|
| NuttX config | `configs/fw89` (`CONFIG_NDEBUG`; the stack margin check, 64 bytes) | `configs/fw89-debug`: assertions, error and warning output, the stack checks with a 256-byte margin ([Debug commands](#debug-commands)) |
| userland | `-Os -g -DNDEBUG` | `-Og -g -DFW89_DEBUG=1` |
| image header | | debug flag (bit 1) |

Both include `configs/common/base.defconfig` (every FW89 NuttX config), the boardgen fragment and
`configs/common/fw89.defconfig`: init task `fw89_main`, message queues for lib/bus
(`CONFIG_MQ_MAXMSGSIZE=64`, 64 preallocated messages; more come from the heap), procfs,
`CONFIG_DEBUG_OPT_UNUSED_SECTIONS` so `--gc-sections` drops unused NuttX code. NuttX is `-Os`
in both. Every config uses NuttX's own libm (`CONFIG_LIBM`), so `<math.h>` is in the export:
the default would link newlib's libm, whose header the userland can't see.

### Compiler flags and layers

- **Every userland target:** `-mcpu=arm926ej-s -mfloat-abi=soft -mthumb -std=c17
  -ffunction-sections -fdata-sections -fno-common -D__NuttX__`. Headers come only from the
  export's `include/` and GCC's own `include/` (`-nostdinc`): newlib's headers are never on the
  path (S0.1 export caveat 4). The export has no `<setjmp.h>` (`CONFIG_ARCH_SETJMP_H` is off).
- **Thumb by default; ARM** for every target defined under `third_party/codecs/` and for those
  listed in `FW89_ARM_CODE` in `CMakeLists.txt` (`-marm`). NuttX itself and `hal/` are ARM; they
  are built by NuttX's Make.
- **Layers:** `CMakeLists.txt` adds every `lib/<name>/`, `services/<name>/`, `ui/` and
  `apps/<name>/` that has a `CMakeLists.txt`. Each target sees the export, GCC's headers and the
  include directories of what it links; apps link `fw89_sdk` (`sdk/include`) and nothing else.
  FW89's own targets compile with `-Wall -Wextra -Werror`, and `tools/check_includes.py` runs in
  front of the compiler: it resolves every `#include` of the source and of the FW89 headers it
  reaches with the compiler's search path and fails the compile when one leaves the layer
  (`file:line: error: layering (apps): #include <nuttx/config.h> is a NuttX header; …`). Include
  paths alone can't keep NuttX out, because NuttX's POSIX headers include `<nuttx/…>`
  themselves. Targets whose sources are under `third_party/` are neither checked nor held to
  `-Werror`.
- `hal/`, `platform/` and `os/nuttx/` are compiled by NuttX's Make (the chip's `Make.defs`),
  not by CMake; their objects reach the userland link through the export's `libarch.a`. Services
  include `platform/include/` for the platform API.

### Adding a library, service or app

- **Library:** `lib/<name>/CMakeLists.txt` with `add_library(fw89_<name> STATIC …)`,
  `target_include_directories(fw89_<name> PUBLIC include)` and `target_link_libraries` for the
  other libraries it uses. The same file serves the host tests (`test/host/lib/`), so it must not
  use anything firmware-only. It is found by the glob; nothing else to edit.
- **Service:** `services/<name>/CMakeLists.txt`, the same way. A service's start function is
  called from `services/init/src/fw89_main.c`. Only code that the image references is linked:
  `fw89_main` is the root.
- **App:** `apps/<name>/CMakeLists.txt` calling `fw89_app(<name> <sources>)`: a library that
  links `fw89_sdk` only, defining `const struct fw89_app_def fw89_app_<name>`
  (`sdk/include/fw89/app.h`). The top-level `CMakeLists.txt` writes the app table from every
  `fw89_app()` call and links the apps into the UI; the host UI tests do the same.
- **Third-party code:** `third_party/<name>/` with its own target (see `services/mediad` for
  lodepng, and `third_party/libjpeg-turbo/fw89_jpeg.cmake`, which two services include); for ARM
  code, add the target to `FW89_ARM_CODE`.
- **T5.1's decoders:** when `third_party/codecs/CMakeLists.txt` exists it is added before the
  layers and all its targets are compiled as ARM, at `-O2 -fwrapv` in release and debug
  (`FW89_CODEC_FLAGS`). pvmp3 and PV aacdec are C++, so CMake enables C++ for them
  (`arm-none-eabi-g++`, `-std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics`, the
  same `-nostdinc` headers); they use no C++ runtime and the image still links as C.
  `services/audiod/` is picked up by the services glob and links the codec targets by name
  (`services/audiod/decoder/CMakeLists.txt` adds `third_party/codecs/` itself when nothing has,
  as in the host tests). audiod's player registers the decoders, so every image that runs audiod
  links them; they add about 470 KB to the image ([audiod-decoders.md](audiod-decoders.md#in-the-firmware-build)).

### Offline

The build downloads nothing. Every input is a submodule (NuttX's one downloading component on
FW89's configurations was littlefs, gone since D68). Checked
by building both boards from a fresh clone with `http_proxy`, `https_proxy` and `ALL_PROXY` set
to a closed port and `curl` and `wget` on `PATH` replaced by stubs that log and fail (network
namespaces are not available in the container): no stub was called and nothing tried to connect.

### Telephony (in every image)

D30's stack, from spike S8.3 ([spikes/S8.3-osmocom.md](spikes/S8.3-osmocom.md)), is in every
image of FW89's userland since D66, flash images and RAM payloads, release and debug:
OsmocomBB's layer23 with libosmo-gprs and libosmocore, as one app that does GSM service and
GPRS (D64, **Both** below). Such an image is AGPL-3.0 as a whole. The build needs the Osmocom
sources and stops with a hint without them.

[SieGSM](../third_party/siegsm/README.md) is a sibling repository pinned as
`third_party/siegsm`. For a local-only checkout with the sibling next to the
firmware repository, initialize it from that local path. In a linked worktree,
use the absolute path to the sibling repository.

```sh
git config --local submodule.third_party/siegsm.url "$PWD/../siegsm"
scripts/worktree-setup.sh
```

The local URL is shared by linked worktrees. For a local SieFFS checkout use
`git config --local submodule.third_party/sieffs.url "$PWD/../sieffs"` as well.
The setup script allows file transport for those explicit local paths only.

The existing `tools/telephony` and `tools/gsmnet` commands point into SieGSM.
Their generated inputs and logs stay in FW89's build directory. The module's
README also describes the independent Linux build and its host tests.

```sh
python3 tools/telephony/fetch_osmocom.py                      # sources into build/osmocom-src/
python3 tools/fw89.py run --board el71 --debug --seconds 45   # registers on the emulator's cell
```

- **Sources:** the fetch script takes libosmocore, libosmo-gprs and osmocom-bb shallowly at the
  pinned commits, and talloc 2.5.0 from its tarball (SHA-256 checked). It needs the network
  once; the build itself downloads nothing, and it stops with a hint when the sources are
  missing. Pins:
  - libosmocore `09d23d61c350`;
  - libosmo-gprs `47b03fe1aef8`;
  - osmocom-bb `168b8c5fe49e`.

  The full hashes are in the script and in `third_party/siegsm/third_party/osmocom/PROVENANCE`.
- **Build:**
  - `third_party/siegsm/third_party/osmocom/CMakeLists.txt` builds the stack, with its in-process glue in
    `third_party/siegsm/third_party/osmocom/port/inproc/` and FW89's NuttX port in `os/nuttx/siegsm/`
    (doc/siegsm-port.md).
  - `services/telephony` starts the app on `/data/fw89var/telephony/both.cfg`; when the file is
    missing it writes a default one on the first start (`DEFAULT_CONFIG` in
    `services/telephony/src/telephony.c`: the SIM through layer 1, any network, GSM 900/1800/1900,
    a location update, the internet APN). `--data-dir DIR` with `fw89var/telephony/both.cfg`
    replaces it.
    In the emulator every image registers on the built-in cell about 9 s after the stack starts:
    the idle screen shows the network and the signal once registered (screenshot tests wait for
    it, `test/emu/uidemo.py` `wait_registered`).
  - The NuttX configuration gets `configs/telephony.defconfig` (eventfd, timerfd, constructors).
- **Layer 1:** `third_party/siegsm/platform/gsm-l1` ([doc/hw/gsm-l1.md](hw/gsm-l1.md)) is part of the telephony
  image (`CONFIG_FW89_GSM_L1`) and passes its emulator test (`third_party/siegsm/test/emu/gsm-l1/run.py`: cell
  search, camping, RACH, the SDCCH/4 with SABM and UA). L1CTL reaches it through
  `third_party/siegsm/src/l1.c`, so in the emulator the app finds the cell, camps and
  performs a location update on the emulator's network (`python3 tools/fw89.py run --board el71
  --debug --seconds 60`): the console shows
  `LOCATION UPDATING ACCEPT`, `MM IDLE, normal service` and the channel release. The serial
  console also shows `telephony: start` and a one-line `telephony: summary <s> heap … pm=<n>
  fbsb=<n> ccch_mode=<n> dm_est=<n> data_ind=<n>` at 1, 5 and 30 s. After that the report comes by
  itself only after an event that matters: a location update or GPRS attach that fails, a lost
  camp, a search that ends with no cell, a refused dial, SMS, USSD or transmitter. Each logs
  `telephony: event <kind> <detail>`, a one-line `telephony: state transmit … radio … <registration>
  mm "…" lu <attempts>/<cause> gmm … attach-failed <n>/<cause> cell <arfcn> rxlev <dBm> plmn …
  afc … subrange …` and the report; the first of each kind in full, then at most one every ten
  minutes, with `(<n> more held back)` (`services/telephony/src/diag.c`, `telephony.diag`).
  `fw89 telephony report` prints the whole report (the heap, the L1 traffic by message,
  the layer's counters, the in-process transport) once, `fw89 telephony report 10` every ten
  seconds and `fw89 telephony report off` stops it ([Debug commands](#debug-commands)). While no
  cell is found, the debug image's search lines (`telephony: pm scan`, `fbsb sweep` and the
  tries of a search) come at most once a minute and sum up what came since, and the Osmocom MM's
  "no cell found" is at debug level (`third_party/siegsm/third_party/osmocom/patches/mobile-mm-no-cell-quiet.patch`),
  so a phone that searches for hours keeps its console. Layer23's thread and layer 1's worker run at SCHED_FIFO priority
  120, above the UI's 100: the stack must answer a block request within ten frames (46 ms),
  and a TLS handshake in an app used to starve it (`telephony: stack thread priority 120
  (fifo)`). The emulator's virtual SIM card is read too (`sim reader`: hal/sim and
  third_party/siegsm/platform/sim, [doc/hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) "SIM"; the `sim` HAL
  suite and the telephony test cover it), down to the LOCI written after the location update.
  A configuration the app cannot parse makes it call `exit()`; the port wraps that to the
  service (`telephony: the app exited 1`), which ends the app's thread and stops layer 1, and
  the phone goes on.
  The service publishes the registration on the bus (`BUS_TOPIC_TELEPHONY`: registration,
  operator, signal), the SDK hands it to apps as `FW89_EV_TELEPHONY`, and the status bar shows
  the signal bars and, on the idle screen, the network's name; `fw89 ui-status registration=registered
  signal=4 operator=Beeline` fakes it (debug images).
  **PIN:** a SIM with PIN1 on (the emulator's `--sim-pin1 1234`) makes the registration
  `TELEPHONY_PIN_REQUIRED` (the console: `telephony: pin required`, from layer23's
  "PIN is required"). An app gives the PIN with `fw89_telephony_pin()`: the service hands it to
  layer23's own thread through the Osmocom port (a pipe into its select loop, `api/osmo_l23_sim.h`),
  the L1CTL bridge reads the card's VERIFY CHV status word, and `FW89_EV_PIN` reports
  `FW89_PIN_OK`, `WRONG` (with the tries left from the card's STATUS, 0 when unknown), `BLOCKED`
  or `ERROR` (the card did not answer). When the card asks, `ASKED` gives the tries left; a
  good PIN reads the SIM on and the registration follows. The UI's **Enter PIN** dialog does it
  ([ui/README.md](ui/README.md), "SIM PIN"): it comes up whenever the registration is
  `PIN_REQUIRED`, and Cancel leaves an *Enter PIN* row at the top of the main menu. Debug images
  also have `fw89 sim-pin 1234`, which sends the same request.
  **Calls:** the UI's dialler and call screen ([ui/README.md](ui/README.md), "Calls") use
  `fw89_telephony_dial()`, `answer()`, `reject()`, `hangup()`, `call_clear()` and `dtmf()`;
  the Osmocom port runs them on layer23's own thread and tracks every call in front of the
  app's MNCC handler (`api/osmo_l23_call.h`), the service polls that and publishes
  `TELEPHONY_EVT_CALL`, and the SDK hands it to apps as `FW89_EV_CALL` (`fw89_call_get()`).
  The console shows `telephony: call outgoing dialing N`, `... incoming incoming N` and
  `telephony: call ended (cause N) N`. The emulator's built-in cell answers a CM SERVICE
  REQUEST with a reject, so a dialled call ends at once: `third_party/siegsm/test/emu/telephony.py` dials one from
  the idle screen (the keys 1 0 0 0, Call) and `test/emu/display_test.py` checks the dialler
  and the active, incoming and ended call screens against `goldens/call-*.png`, set by hand with
  `fw89 ui-status call=... callms=N` (debug images; `fw89 call dial N` dials from there too).
  A real call needs the host network's BTS (below).
  **Real phones:** this default performs a location update on whatever network the SIM allows,
  as soon as the layer 1 finds a cell; radio tests on real phones follow
  [telephony-plan.md](telephony-plan.md) (the owner, a shielded or licensed setup), and
  `no location-updating` in the configuration keeps the stack to receiving. The IMEI in the
  configuration is the phone's own, read from its flash's OTP at boot ([hw/imei.md](hw/imei.md));
  when that is unknown (the console says `telephony: imei unknown (<why>), ...`) it is the test
  IMEI 358900000000890. A configuration an older FW89 wrote with that test IMEI gets the phone's.
  **GPRS:** after the location update the app attaches and activates its PDP context
  (`Attach success`, `Rx SM Activate PDP Context Accept`), all on the serving cell's packet
  timeslot: the PDCH layer 1 (`third_party/siegsm/platform/gsm-l1/l1_pdch.c`,
  [hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) sequence 8) receives CS-1 blocks with CCH_RX at two
  blocks of three and sends them with CCH_TX in the TPU frame after the air frame's. The layer's report
  (`telephony: pdch tn 7 ul=1 rach_fn=830 armed=65 read=63 lost=2 tx=12 rts=142 ul_req=13
  blocks=63 … tx_late=0 tx_full=0 preempted=0 control=3 dummy=0 tx_busy=0@0 tx_fail=0`) shows
  dropped blocks and TBF timeouts (`control`: the control blocks placed before the idle frame;
  `telephony: pdch end …` repeats the counters at the channel's release). Debug images also
  print each frequency search's outcome
  (`telephony: fbsb 512 fn=1093 result=0 try=0 start=2506 tick=0 counter=10 late=1 count=0
  reads=1 pos=-1 sch=0000,0000 outcome=0`: the FCCH start bit and tick, the frames cut, the SCH
  reads, the equalizer position; `result` 0 found, 1 not found, 2 bad SCH, 3 timeout), which
  tells a dead search (`result=3 try=1 start=0 counter=0 reads=0`, every try) from a lost cell;
  the tries of at most one search a minute that found a cell and one that began a sweep.
  The data path is the browser's (doc/browser.md: the TUN device, the routes, the DNS servers
  of the context's PCO; `fw89 net status` shows `net: dns 10.0.2.3` in the emulator), and the
  browser loads a page by address over GPRS.
  The registration the bus carries is the mobility management's (`osmo_l23_status.h`), the
  signal the cell selection's level, and the SIM's own number (EF-MSISDN; the emulator's card
  has +999000000089) is published with it: the About app shows it as its *Phone number* row,
  and `third_party/siegsm/test/emu/telephony.py` opens About at the end of its last pass and compares `goldens/telephony-about.png` under
  `goldens/telephony-about.mask.png`, which leaves out the status bar's clock, the *Built*
  value and the *Phone memory* value (the time of the run, the image's commit and the free space
  its /data contents leave; the release image has no test settings to fix them). `--update-goldens` rewrites the golden.
  Traffic channels are wired (`third_party/siegsm/platform/gsm-l1/l1_tch.c`, [telephony-plan.md](telephony-plan.md),
  "G4's traffic channel"): on the Osmocom network the image takes an assigned TCH/F, answers the
  assignment on its FACCH, carries the SACCH and the release. Serial: `telephony: tch tn <n> tsc
  <n> tch_mode <n>` when the assignment reaches the layer, in debug images `telephony: tch ul|dl
  facch|sacch: …` for each block, and at the release `telephony: tch end facch=<sent>/<received>
  sacch=<sent>/<received> bad=<n> ta=<n> fn=<n>`. `third_party/siegsm/test/emu/gsmnet_call.py` (the `gsmnet-call` row,
  alone) starts Osmocom with MNCC v8 and answers 1001 locally. It requires libgsm.so.1,
  MSC assignment completion, CONNECT ACK and a fresh registration indication after TCH teardown. `--debug` images answer `fw89 call dial
  N` on the serial console; the keys of a locked keypad do not.
  Run `CHECK_BOARDS="el71 s75" CHECK_TESTS=gsmnet-pair scripts/check.sh emu` for both keypad
  directions with two provisioned subscribers on the local network. With both debug builds ready,
  `python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --seconds 32 --trace-audio`
  records DSP, PMIC and WAV during longer calls. Run alone. Serial lines
  `audiod: handset call on 0` and `audiod: handset call off 0` report successful script requests.
  The `gsmnet-release` row rejects and cancels during ringing, then answers and hangs up
  with Centre. It uses the same two-cell setup as `gsmnet-pair`.

  The web fork's **USSD and 300 echo services** need a local relay. The bare cell rejects voice calls.
  To use an unmodified native web QEMU with the usual launcher, set these paths for your
  checkout. Run from the FW89 root with the EL71 debug image built and FFmpeg installed.

  ```sh
  mkdir -p tmp/relay-emu/qemu/bin
  cp /workspace/pmb887x-emu/build-fresh/pmb887x-emu tmp/relay-emu/
  ln -sfn /workspace/pmb887x-emu/bsp/lib/data/board tmp/relay-emu/boards
  ln -sfn /workspace/pmb887x-emu-web/build/update-ref/qemu-system-arm tmp/relay-emu/qemu/bin/
  export PMB887X_EMU="$PWD/tmp/relay-emu/pmb887x-emu"
  export FW89_GSM_RELAY=/workspace/gsmrelay/smsrelay/relay.py
  python3 test/emu/gsm_relay_test.py --no-build
  ```

  This is the `gsm-relay` row for EL71 and S75 (use `--board s75` for the latter).
  It starts a private relay allowing only localhost and uses a disposable flash copy.
  From Home the test keys in `*100#` for the balance and `*101#` for the subscriber number,
  pressing Call each time. The test compares each Cyrillic reply in the UI trace with
  the relay's full text, checks that neither request started a voice call, and closes
  each result with Centre. It then dials 300, verifies the greeting and microphone echo
  at distinct frequencies, hangs up and checks registration and a second call. The trace
  must contain one SETUP per attempt. The relay sends RELEASE without a cause, so the test
  checks the handset's DISCONNECT cause at the relay. Logs and screenshots of the USSD
  replies and calls go under `build/run/<name>-<board>-relay/`. Without `FW89_GSM_RELAY`
  the row skips.

  **Both (D64):** the app is the mobile app with the modem app's GPRS stack running in it:
  one boot, one layer 1, one cell selection, GSM service and GPRS data at the same time. The
  mobile app owns the cell (search, camping, the system information, the reselections) and the
  circuit-switched side; the packet side is the modem app's code as it is (RLC/MAC, LLC, SNDCP,
  GMM, SM and the GPRS radio resource FSM) with `third_party/siegsm/third_party/osmocom/port/inproc/l23_gprs.c`
  between them, and one patch the build applies to its copies of `src/modem`
  (`third_party/siegsm/third_party/osmocom/patches/modem-gprs-in-mobile.patch`: the packet access keeps its own
  request reference and state instead of the mobile RR's, SI13 reaches RLC/MAC although the
  mobile RR decoded it first, and the APN commands and their node are installed by their own
  function, after the mobile app's number); three more patch RLC/MAC's uplink TBF, two its
  memory (`patches/rlcmac-*.patch`, listed in `third_party/siegsm/third_party/osmocom/PROVENANCE`: the entity made at
  the GPRS attach is 144 bytes instead of 123,848, a TBF's block store 14,336 instead of
  114,688; they split a video's heap, [video.md](video.md) "Memory") and one the packet access
  (`rlcmac-dl-ass-aborts-access.patch`, below). What the glue does: the
  stack starts with the transport (`layer2_open()`); the serving cell's BCCH and CCCH blocks
  are copied from in front of the mobile RR to the packet FSM; each RACH confirmation goes to
  the side that asked for it (the layer does not say: the requests are counted; a packet
  access's request that layer 1 dropped is told by the transport, below); when the packet
  FSM has no transfer left, the packet channel is released and the camp goes on (the app's own
  re-sync of the layer 1 is not done). The service writes `both.cfg` (the mobile app's default
  plus the modem app's APN) and starts the mobile app's `main`. In the emulator, in one boot
  (`third_party/siegsm/test/emu/telephony.py`'s last pass, `--both` alone): the location update with the
  SIM's number on the console and in About, the GPRS attach and the PDP context, a page by
  address over GPRS (`http://10.0.2.2:18099/`, a server of the test on the host), a call
  dialled (the network assigns it a dedicated channel: `RR_EST_CNF` and CM SERVICE REQUEST;
  the built-in cell then rejects it), the page again after the call. A traffic channel needs
  the Osmocom network: `gsmnet-call` (above).
  **Not done in the both app:** a cell reselection is not told to GMM (no routing area update:
  the attach stays, a routing area change needs a re-attach by the timers); a transfer that is
  running when a dedicated channel is assigned is cut, since the dedicated channel takes the
  receiver, and ends by its timers (a T3190 during the call in the test's log); a GPRS transfer
  never delays a call: the RR's channel request goes out at once (layer 1 sends access bursts
  beside the packet channel, and reads the cell's blocks between the packet channel's blocks).
  **A downlink TBF during the packet access** (TS 44.018 3.5.2.1.2: the MS aborts the access,
  takes the downlink TBF and asks for the uplink TBF as in packet transfer mode, in its PACKET
  DOWNLINK ACK/NACK). The cell assigns a downlink TBF on the CCCH whenever it has data for the
  phone, and at the re-camp after a call that often came just after the phone's own CHANNEL
  REQUEST for the data it had queued. RLC/MAC took the downlink TBF but kept the uplink TBF
  waiting for its IMMEDIATE ASSIGNMENT, which has no timer and never came (the phone reads the
  PDCH, not the CCCH): its ACK/NACK asked for nothing, and after the downlink TBF the entity
  stayed in packet transfer mode on the PDCH, receiving dummy blocks for ever ("GPRS after the
  call" failed whenever the timing put the assignment there, 3 of 3 with the SIM's TXSPC 2).
  `patches/rlcmac-dl-ass-aborts-access.patch` frees that uplink TBF when the downlink TBF is
  assigned; `test/host/osmocom/rlcmac_dl_ass_access.c` (ctest `osmocom.rlcmac_dl_ass_access`)
  plays the sequence on RLC/MAC without timing. Layer 1 drops a packet access's CHANNEL REQUEST
  (`0111xxxx`) still waiting for its slot when a packet channel is established (it waited for the
  channel to end and then asked the network for an uplink TBF nobody used) and confirms it with
  `GSM_L1_F_DROPPED`; the bridge passes that to the transport
  (`osmo_l1ctl_inproc_rach_dropped()`), which takes the request off the glue's count in order
  with the confirmations (`telephony: rach fn N dropped: ...` on debug images).
  **The held reset** (`third_party/siegsm/src/l1.c`): a second full reset while one is held
  joins it. Before, it was given to the layer, the layer was reset, and the search that followed
  was answered without one: the image received nothing more after its first location
  updating (it asks for two resets, then the search).
  Frequency hopping remains unsupported. The card's supply (PMIC), presence input and the
  physical handset speech path need hardware verification. The emulator's microphone supplies silence.
- **Host network:** `tools/telephony/hostnet/hostnet.py build|start|ms mobile|ms modem|vty|stop`
  runs Osmocom's network elements (osmocom-latest apt packages) on 127.0.89.1, with FW89's host
  build of layer23 on `virtphy` (`build/osmocom-host/`, `build/osmocom-net/`).

### Java (in every image)

Every image of the `fw89` configuration has phoneME's CLDC 1.1 VM, FW89's MIDP 2.0 classes and
javad (doc/java.md, D61, D66: every image has every feature). (`--config nsh` is NuttX's own
image and has none of FW89, so it has no VM; the RAM boot image has it too.)

**So every build needs JDK 8** (`/usr/lib/jvm/java-8-openjdk-amd64`, or `JDK_DIR`),
**`gcc-multilib` and `g++-multilib`** (the generators are 32-bit host programs), a host that runs
32-bit x86 programs ([Setup](#setup): `scripts/setup-toolchain.sh` installs all of them), besides
`arm-none-eabi-gcc` and GNU make.
`tools/java/build_phoneme.py` builds the VM and PCSL into `OUT/phoneme` (with the `-j` of the
build); the build runs under `setarch linux32`; the patches of `third_party/j2me/patches` go
to the build copy, never to the submodule. It also puts phoneME's preverifier into
`build/tools/preverify` (renamed over the old one, since several images are built at once).
An existing `OUT/phoneme` stays in place while the VM is rebuilt and is restored when that build
fails (the failed one is then `OUT/phoneme.failed`); `OUT/phoneme/BUILD.json` says what the VM
was built from. `FW89_PHONEME_PREBUILT=DIR` makes `tools/fw89.py build` use such a finished
output of another tree (another worktree's `build/<image>/phoneme`) in place of building the VM,
and the build stops when `DIR/BUILD.json` is not what it would build: another phoneME commit,
other patches, board, NuttX export headers or Java port sources ([java.md](java.md)).
`tools/java/build_midp.py` then compiles `services/java/midp/src` (JDK 8's javac, `-source 1.4`,
class files of format 45.3, phoneME's preverifier) into `build/midp20/midp20.jar`, which every
image shares, so `fw89.py` builds it one image at a time (`build/midp20.lock`);
the image carries the jar on `/rom` (`tools/romfs.py`, linked in by `services/init`, D68;
`build_midp.py --check` fails when the jar is not what the sources build), and CMake links everything through `third_party/j2me`. Every image is
GPL-2.0 as a whole, and About > Licenses says so.

The VM takes class files of version 45.3 to 48 only (so JDK 8; a newer javac's output is
rewritten before preverifying), its host generators run `-O0`, and phoneME's `preverify` must
be a 32-bit program. The VM is built with its dynamic compiler, without its common
subexpression elimination (`ENABLE_CSE=false`, [java.md](java.md) "Speed"): the code it writes
into the Java heap is made executable by `javacall_os_flush_icache()`, which calls
`cache_code_sync()` (platform/cache.h, hal_code_sync: D-cache clean and I-cache invalidate by
line). Its C++ is compiled with `-fno-delete-null-pointer-checks`: the VM tests `this` for NULL.
A file `/data/fw89var/java/nojit` turns the compiler off for the next runs (`UseCompiler`). The
interpreter enters native methods with a plain `mov pc`, so `services/java/src/midp.c` (the
MIDP natives) is compiled as ARM code while the rest of the image is Thumb-2. In debug builds,
what the VM prints goes to the console too, and a file `/data/fw89var/java/trace` (put it into the
data directory before `flash`) switches on its trace of loaded classes and jars, and a file
`/data/fw89var/java/fatal` makes the next run end in the VM's own report of an internal error (the
emulator test's case for the guard below; the file is used up).

**The VM on a thread of its own.** `vm_run()` (`services/java/src/vm.c`) starts the VM on a
thread it joins: the phoneME build turns every `BREAKPOINT` of the VM into a call of
`jvm_fw89_fatal()` when that function exists (`0007-BREAKPOINT-goes-to-the-host.patch`; the
host generators have none and keep the supervisor call). The hook ends the thread, the run is
reported "failed -5" with `VM fatal error: ...` in its output, and `JVM_CleanUp()` runs on
another thread under the same guard. Without it the supervisor call stopped the phone. A data
abort still does: NuttX panics on every one, whatever task it is in.

**Blocked threads are taken afresh after a wait.** `JVMSPI_CheckEvents()` walks the VM's list
of blocked threads before and after its wait; the list is a snapshot, and a thread it
unblocked before the wait is in it still after: taking it a second time unblocked such a
thread twice (a wake-up came in between), which corrupted the VM's list. The list is read
again with `SNI_GetBlockedThreads()` after the wait.

The emulator test (`test/emu/java_test.py`) has FW89's own cases for both: `wake.jar`
(a second thread queues runnables while the event loop waits) and `missing.jar` (a method
that is in no class of the jar), and on the image before the fix each stopped the phone with
the data aborts the stock jars showed.

`flash --data-dir DIR` takes the jars from `DIR/java/`: a `.jar` with a `.jad` naming
`Main-Class` is a CLDC program, any other jar a MIDlet suite (`MIDlet-1` in the manifest).
`tools/java/build_midlets.py` builds FW89's test jars (`test/java/*.jar`; `--check` compares)
with the host's javac. Console: `fw89 java run JAR MAIN`, `stop` (`java: stop <ms> ms`, how
long javad took to answer), `status`, `output`, `jazelle probe` and `jazelle run [HEX...]`
(the Jazelle registers, and bytecodes through BXJ), `jazelle tests`, `scan [all]`,
`preempt [je|cv|code]` and `selftest` (the back end's experiments and handlers), `jazelle
on|off|status` (the back end for the next runs: [java.md](java.md) "Jazelle"), and
`fw89 j2me list`, `fw89 j2me run JAR` (the Java app comes to the front with the MIDlet). The
host tests are `python3 test/host/java/test_midp.py` and ctest `java.test_javad`.

### NuttX side

- The chip is `os/nuttx/arch/pmb887x/` and the board `os/nuttx/boards/pmb887x/`, both "custom"
  to NuttX, whose submodule is never edited (small build-time patches in `os/nuttx/patches/`,
  D28, are applied to the build copy only). One board serves every phone: the configs `#include`
  boardgen's defconfig fragment, and the board's `Kconfig` declares its `CONFIG_FW89_*` options,
  since NuttX drops undeclared ones.
- The chip compiles `hal/src/boot`, `stm`, `usart`, `gpio`, `keypad`,
  `os/nuttx/adapters/hal_os.c` (hal/os.h on NuttX), `platform/input` and boardgen's `gen/board.c`
  with the include order above; NuttX's `mkdeps` needs their `VPATH` entries relative.
  `tools/fw89.py` copies `hal/`, `os/nuttx/`, `platform/` and `gen/` next to the NuttX tree.
- `board_late_initialize()` mounts procfs and starts `/dev/keys` (`pmb887x_input.c`): a kernel
  thread runs platform/input and gives each open file its own queue of `struct input_event`. It
  mounts `/data` (`fw89_data.c`) and registers the card's block driver `/dev/mmcsd0`
  (`fw89_card.c`, over platform/sd); storaged mounts `/card` ([Memory card](#memory-card)).
- Boot: head.S → `hal_boot_early()` → `fw89_os_start()` (`pmb887x_start.c`): console, MMU and
  caches, `.data`/`.bss`, banner, FIQ stack, then `nx_start` on the idle stack after `.bss`, and
  NuttX starts `fw89_main` (`services/init`).

### Serial lines and the boot test

| Line | From |
|---|---|
| `FW89 <git id>[-dirty] board=<b> hwid=<n> cpu=<MHz> os=nuttx` | the chip, before NuttX starts |
| `fw89_main: start board=<b> build=<release\|debug>` | `fw89_main`, first thing |
| `fw89_main: bus OK` | a lib/bus call between two threads over NuttX's message queues worked |
| `fw89_main: bus FAIL <step> <errno>` | it didn't (`open`, `thread`, `call` or `reply`) |
| `storaged: no card answered (cd <high\|low>)`, `storaged: card <blocks> blocks <MiB> MiB <sdsc\|sdhc> clock <Hz> cid <mid> <oid> <pnm> (cd …)`, `storaged: mounted /card` | storaged's probe at start, before `bus OK`, and after each card-detect edge (`storaged: cd edge, level …`); also `card unusable <errno>`, `mount failed <errno>`, `card still there`, `card stopped answering (cd …)` (platform/sd's `sd: card stopped answering after …` before it), `probe again after the loss (<n>)`, `removed /card (<reason>)` (`services/storaged/include/storaged/storaged.h`); platform/sd's error lines (`sd: … failed …`, `sd: clock … after an error`) are limited to 8 per 10 s, then `sd: <n> more error lines in 10 s not shown` |
| `fw89_main: ui <0\|-errno>` | the UI started (`ui_start()`, after the DSP line); `display: <panel> <w>x<h>` comes just before it |
| `input: END released` | END, held since power-on, was let go; keys on its input line (NAV_UP, SEND) count from here |

`test/emu/nuttx_nsh.py --board B [--config nsh|fw89] [--debug]` builds with `fw89.py`, makes a
flash, boots it and checks the banner, then the NSH prompt (`nsh`) or the two `fw89_main`
lines and `fw89_main: ui 0` within `--main-timeout` seconds (`fw89`, default 30), a single boot, the PMIC watchdog
toggles and `fw89img verify`. `--uptime S`, `--ostest` and `--idle S` add the T2.1 acceptance
checks:

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/nuttx_nsh.py --board el71 --uptime 60 --ostest --idle 600
FW89_FULLFLASH_S75=… python3 test/emu/nuttx_nsh.py --board s75 --config fw89 --debug --idle 5
```

### FW89's own files on the phone

Everything FW89 writes for itself is under `/data/fw89var` (D113; `FW89_VAR` in
`platform/include/platform/paths.h`, `FW89_DIR_VAR` in the SDK's `fw89/fs.h`): `logs/`,
`settings/` (lib/settings' namespaces, the wallpaper, the PAN bond, the SSH files), `apps/` (the
SDK's per-app files, `files.pause`), `java/` (record stores `rms/`, suite `options/`, the switches
`nojit`, `jazelle`, `nojazelle`, `trace`, `fatal`, `hang`), `cache/mediad/` (the library index,
thumbnails, the play queue), `telephony/`, `sms/`, `test/` (the `fw89 fs` stress files), the debug
switches `fw89-test.cfg` and `powerd-test.cfg`, `.offline-charge` and `.restart`. Nothing of FW89's is
written elsewhere on `/data` nor on `/cache` or `/config`. Files shows the folder like any other.
To set a debug switch before `flash`, put it under `fw89var/` in the data directory
(`data/fw89var/fw89-test.cfg`). `scripts/lint.py` (rule `fw89var-path`) refuses the root spelled
out anywhere else in the firmware's code.

### Logs on the phone

Every image with `/data` (D101), the SGOLD ones (S66, S65) included (D113), keeps in
`/data/fw89var/logs` (the data drive's `fw89var/logs` folder in Files and over OBEX):

| File | What |
|---|---|
| `dmesg.log`, `dmesg.old.log` | the system log: every line the serial console shows except the debug console's replies, stamped `YYYY-MM-DD HH:MM:SS up=S.mmm ` (wall clock UTC, uptime). At 128 KiB `dmesg.log` becomes `dmesg.old.log`. |
| `crash-<n>.log` | a panic's report (copied from the EXIT region at the start after it; flash images, D101) or an assertion's: time, task, `file:line`, registers, up to 128 stack words from sp, the 2 KiB of log before it and NuttX's dump. The last 4 are kept. |
| `powerd-charge.log`, `powerd-charge.old.log` | the charging log ([powerd.md](powerd.md#charging-log)) |

What `dmesg.log` holds: syslog (hal_log, NuttX, `syslog()` from interrupts and before the console
exists), the early lines written straight to the UART (`FW89 …` banner, `board:`, `imei:`,
`boot: …`, `PANIC stack overflow`), and what services print on stdout/stderr (`powerd: …`,
`fw89_main: …`, telephony's `DMM …`). Not in it: what the debug console's command thread prints
(replies to `fw89 …` and NSH commands, so `cat dmesg.log` doesn't feed itself) and the OBEX/AT
link's bytes. Lines of different threads can be cut into each other as on the serial port.
Nor the lines only the emulator's tests read (`platform_log_console()`, D143): a quick key's
`ui-stats: key`, most of charging's. Developer → Logging turns both logs off (the file
`/data/fw89var/logs/off`); crash reports are written all the same. `test/emu/logging_test.py`.

The lines go to a 16 KiB RAM ring first (`os/nuttx/boards/pmb887x/src/fw89_logs.c`); a thread at
priority 60 appends them every 30 s when there are any, at once at 4 KiB, and at switch-off or
restart (powerd). While a PC holds `/data` over USB nothing can be appended: the lines wait in the ring.
The USB worker appends them just before it hands `/data` over, so the PC sees the log up to then,
and again on eject and unplug (`platform_log_flush()`). While a video plays (`platform_log_quiet()`, held by the video engine with its
CPU level) it appends only once 12 KiB wait: programming the NOR took 3–4% of the ARM during
playback in the emulator (doc/video.md, Benchmark set). Lines from before `/data` mounts wait in the ring. If the ring overflows (16 KiB
faster than the thread can write, or `/data` not writable) the file gets `[logs: N bytes lost]`.
`fw89 logs flush` writes the ring now (`logs: flush 0`).

While `/data` is not a mounted sieffs (an unknown layout, a damaged volume, a format) but the
card is, the lines go to `/card/fw89var/logs/dmesg.log` instead, and back to `/data` once it
mounts; the log says so at each switch (`logs: /data is not mounted: dmesg.log goes to
/card/fw89var/logs until it is`, `logs: /data mounted: …`). D113's amendment. With neither, the
ring is still there: `fw89 dmesg` prints it (the last 16 KiB, oldest first), and Developer's
System log page shows its newest lines (`fw89_system_log()`, SDK 0.45).

Reading them: `cat /data/fw89var/logs/dmesg.log` (or `ls /data/fw89var/logs`,
`cat /data/fw89var/logs/crash-1.log`) on the debug console; on a release image, which has no
console, copy them from the data drive with Files or wired OBEX. In a Bluetooth
Files session the top-level `Logs` folder opens the data drive's `fw89var/logs`
directory, including `dmesg.log` and `dmesg.old.log`. Choose read/write mode to
change or delete files. An older `Data/logs` folder may hold stale logs.
NSH's own `dmesg` command is not this file (NuttX's RAM log isn't built).

Crashes: a panic (data abort, an assertion in an interrupt or kernel thread) stops the phone as
before (D83). A flash image first writes the report to the stock's EXIT log (D101) and prints
`crash: report written to EXIT, seq <n>, …, stopped` (or `crash: report not written to EXIT:
<why>`); the PMIC watchdog then switches the phone off. At the next start the `logs` thread copies
it to `crash-<n>.log`, logs `logs: crash report /data/fw89var/logs/crash-<n>.log from EXIT seq
<n>: …` in dmesg.log and marks the record checked; it also adds a turn-off record to EXIT at every start.
`third_party/siesexit/build/siesexit-dump <flash.bin> <EXIT address> a|c --kind 0x89` (`make -C
third_party/siesexit build/siesexit-dump`) lists EXIT the way the stock's Exit Info does. A RAM
boot has no crash writer: its panic report is lost (`crash: report kept in SRAM (no crash writer
in a RAM boot), stopped`); read the dump on the serial console. Nor have the SGOLD images (`… (no
crash writer on SGOLD), stopped`): FW89 doesn't write their stock's EXIT log; an assertion's
report still reaches `crash-<n>.log`. On the S66 and S65 (no debug console on the release image)
read the logs with Files or OBEX, or from an emulator run's flash copy (`test/emu/sgold_full.py`
does, with `third_party/sieffs/build/sieffsimg`). An assertion in an ordinary thread
(`DEBUGASSERT`, `assert`, `hal_panic`) ends its task (`fw89_main`, with every service thread); the
`logs` thread still writes `crash-<n>.log` within a second (`logs: crash report …` in dmesg.log),
then the watchdog switches the phone off. `fw89 logs crash` (debug images) makes a data abort;
`test/emu/logs_test.py` checks that the phone stops, and after two power cycles that
`crash-1.log` and `crash-2.log` exist and the region is blank again.

### Debug commands

Debug builds read commands from the serial console after `fw89_main: bus OK`, one per line:
`fw89 <command> [args]` (the `fw89 ` is optional). They print `<command>: …` lines; the list is
in `services/init/src/debug_cmd.c`.

**Shell.** Every other line goes to NuttX's shell, NSH (D100): `ls /data`, `cat
/data/fw89var/logs/dmesg.log`, `cp`, `mv`, `rm`, `mkdir`, `rmdir`, `echo text > /tmp/f`, `hexdump FILE`
(`xd` for a short dump), `cmp`, `du`, `df`, `mount`, `ps`, `kill`, `uptime`, `date`, `dmesg`,
`ifconfig`, `env`, `set`, `cd` and `pwd`, pipes and redirections, `source FILE`; `nsh help` lists
them. A bare name that is also an FW89 command (`help`, `free`, `time`, ...) stays FW89's; `nsh
LINE` sends a line to NSH anyway (`nsh free` for NuttX's heap table, `nsh time CMD`). NSH has no
`tail` or `head`: `cat` prints a whole file, `hexdump FILE skip=N count=M` a part of it, `ls -l`
gives the size. NSH prints no banner and no prompt, so the boot output and the readiness lines
(`fw89_main: ui 0`) are as before. The console's line editing is the port's (lib/obex's link):
Backspace, Ctrl-C drops the line, the up arrow brings back the last line, the down arrow clears
it. A running command can't be interrupted, so NSH's endless commands (`top`, `watch`) are not
built; `exit`, `reboot`, `poweroff`, memory pokes and formatting aren't either
(`os/nuttx/boards/pmb887x/configs/common/shell.defconfig`). `cd` changes the working directory
of all of FW89, whose own paths are absolute. Release images have no console (obexd only serves
AT and OBEX there) and no NSH. The phone's terminal app (`fw89_term_command`) still takes only
FW89's commands.

**Stack.** The commands run on their own thread with 32 KiB of stack (the init task's 4 KiB
overflowed in a FLAC decode, S9.1). Every build colours every stack (`CONFIG_STACK_COLORATION`,
D83): `/proc/<pid>/stack` gives a thread's high-water mark, and at every switch away from a
thread NuttX checks that the bottom bytes of its stack (`CONFIG_STACKCHECK_MARGIN`: 256 in debug
builds, 64 in release) were never touched. If they were, `up_stack_overflow()`
(`os/nuttx/arch/pmb887x/pmb887x_stack.c`, NuttX patch 0008) prints
`PANIC stack overflow: <thread> pid <n> stack <bottom>-<top> sp <sp>` to the UART and stops the
phone, so an overflow doesn't corrupt the stack or heap below it (the UI's overflow into powerd's
stack, video round 3). Debug builds also assert on every IRQ that the IRQ stack's margin is
untouched. `fw89 stack overflow` overflows a thread on purpose (`test/emu/stack_guard_test.py`). A command that takes the command
thread's high-water mark above 3/4 prints `fw89: stack high <command> <used> of <size>`;
`test/emu/card_test.py`'s image steps fail on that line, and its `stack` step checks both mechanisms.

| Command | Does |
|---|---|
| `fw89 key-log` | `key-log: on t=<ms> slider=<levels>`, then a line per `/dev/keys` event until `fw89 key-log off` (`key-log: off`): `key-log: <ms> <press\|release\|long> <key> <role>`, `key-log: <ms> repeat <key> <role> <n>`, `key-log: <ms> slider <levels>` |
| `fw89 fs write\|check PATH SIZE SEED` | writes a file of SIZE pseudo-random bytes from SEED, or compares a file with it (`fs: write … ok`, `fs: check PATH ok\|bad\|missing`) |
| `fw89 fs fill DIR N SIZE`, `fs rm PATH`, `fs ls DIR`, `fs df [PATH]` | N files `DIR/sNNN`; remove a file or a directory tree; list (`fs: ls NAME SIZE`, then `fs: ls done`); blocks used of `/data` or of PATH's file system (`fs: df blocks <n> used <n> bsize <bytes>`, then `fs: df avail <n>`: blocks a new file may take) |
| `fw89 fs stress F`, `fs verify F` | rewrites F files round-robin through lib/safefile and, after each, saves its version in the lib/settings namespace `/data/fw89var/test/stress/settings`, until reset, printing `fs: stress <version>` after each; after a restart, reads each file and the settings with recovery (`fs: verify <k> <version> [tmp]\|missing\|BAD`, `fs: verify settings <version> [tmp]\|default\|BAD`, `fs: verify done …`) |
| `fw89 fs rate SECONDS F` | the stress pattern in a fresh `/data/fw89var/test/rate` for SECONDS of phone time, printing the updates in each 5 s window (`fs: rate <s> <n>`, then `fs: rate done <n> in <ms>`) |
| `fw89 logs flush`, `logs crash`, `logs assert` | writes the system log's RAM ring to `/data/fw89var/logs/dmesg.log` now (`logs: flush <ret>`, 0 when written); `crash` (debug images) stores to an unmapped address: a data abort, the panic, the report to the crashlog flash region, and the phone stops (D101, "Logs on the phone" above); `assert` (debug images) fails an assertion in a task of its own, which only ends that task: `crash-<n>.log` a second later |
| `fw89 dmesg` | the system log's RAM ring as text, oldest line first (also with no `/data` and no card; D113's amendment) |
| `fw89 card info` | storaged's state and platform/sd's counters: `card: info state <none\|mounted\|failed> error <e> blocks <n> sdhc <0\|1> clock <Hz> gen <n> cd <high\|low> probes <n> read <blocks> written <blocks> retries <n> errors <n> cd-events <n>` |
| `fw89 card sum PATH`, `card raw N` | CRC-32 (zlib's) of a file read in 32 KiB pieces, PATH may hold single spaces: `card: sum <size> <crc> us <us> kib/s <k>`; N blocks read from block 0 through platform/sd: `card: raw <n> us <us> kib/s <k>` (emulated time) |
| `fw89 card fault N` | The next N transfer commands and CMD13s time out without reaching the card (`sd_inject_silence`): 1 or 2 is a retried error, 4 or more a card that stopped answering, which storaged unmounts and mounts again: `card: fault <n>` |
| `fw89 card tree DIR` | Every file under DIR (on `/card` or `/data`, single spaces allowed) with its size and CRC-32, and every folder: `card: tree <size> <crc> <path under DIR>`, `card: tree dir <path>`, then `card: tree done <files>` (T6.2) |
| `fw89 flash-refuse` | the write-refusal test (flash and RAM-boot images): the NOR driver is asked to program 0xFFFF words (which change nothing) at each board region outside the writable flash and, in a RAM boot, around each stock FFS volume's ends; `flash-refuse: 0x<addr>+<len> <err>` each, then `flash-refuse: OK <n>` when every one was refused (-11) or `flash-refuse: FAIL …` ([ramboot.md](ramboot.md), "Writing the FFS") |
| `fw89 rww [SECONDS] [HOLD_US]` | the read-while-write proof: `/data` writes for SECONDS (5) with every program and erase holding its partition busy for HOLD_US (15000), while the tick runs from flash; `rww: ops <n> at <lo>-<hi> … ticks <n> expected <n> OK\|FAIL` |
| `fw89 tone FREQ SECONDS [VOLUME [speaker\|headset]]` | plays a sine of FREQ Hz computed on the ARM at 44.1 kHz mono through platform/dsp, at volume step 1–16 (default: the board's starting step) on the loudspeaker or the headset: `tone: start freq=… seconds=… volume=… output=…`, then `tone: done blocks=<n> underruns=<n> silence=<n>` or `tone: FAIL <step> <errno>`. Debug builds also play `tone 440 3` on the headset when the play/pause key is held (on the EL71 the front play/pause key [2,6], the bsp's MUSIC; D20), for runs without a console |
| `fw89 dsp-info` | `dsp-info: state=<0\|-errno> mask=0x<id> personality=<name> volume=<step> power=<on\|gated\|pw_down>`, the stream line (bytes, records, words, source address, boot time, SHA-256, accepted), a line per pipe (sent, rejected, timeouts, longest µs) and the PCM counters |
| `fw89 dsp-power down\|wake` | PW_DOWN, or clock gating when the stream refuses it, and the wake-up: `dsp-power: <down\|wake> <0\|-errno>` |
| `fw89 dsp-hang` | Debug images: the DSP stops answering (interrupts off in a loop over its idle loop's first words); the next DSP command or hold restarts it (D123): `dsp-hang: <0\|-errno>` |
| `fw89 help` | Lists the firmware, UI and app commands available on this debug console. |
| `fw89 ui-state` | `ui-state: <path> keys <n>`: what the UI shows and how many key releases it has handled. The path is `home`, `menu`, `switcher` or `<app>/<screen>`, plus what is over it: `+sheet`, `+dialog`, `+progress`, `+symbols`, `+poweroff`, `+lowbattery`, `+batteryempty`, `+boot`, `+shutdown`, `+charging`, `+lock`, `+hud`, `+toast` |
| `fw89 test-cfg KEY=VALUE…` | UI test settings (`test-cfg: OK`): `trace=1` (prints `ui: key <type> <role>` per key, `ui: locked, key <code> blocked` per key press the keypad lock stops, and `ui: shown <path> keys <n>` whenever the screen has changed and is drawn), `noanim=1`, `hold=1`, `clock=HH:MM\|off`, `date=YYYY-MM-DD`, `lang=en\|ru`, `theme=dark\|light`, `build=fixed\|real` (About's commit `0000000` and build date 2026-12-06, for goldens) (`ui/appmgr/state.c`). The same `KEY=VALUE` lines are read at start from `/data/fw89var/fw89-test.cfg`, then `/card/fw89-test.cfg` |
| `fw89 ui-status KEY=VALUE…` | the status the services will publish, set by hand: `batt=0..100`, `charging`, `card`, `play=none\|paused\|playing`, `locked`, `h24`, `registration=off\|searching\|unregistered\|registered\|roaming\|pin` (pin: the Enter PIN dialog), `signal=0..4`, `operator=NAME`, `call=none\|dialing\|alerting\|incoming\|active\|held\|ended`, `number=TEXT` (the other party), `cause=N` (the call screen, doc/ui/README.md "Calls") |
| `fw89 sys [reset]` | every phone setting as `fw89_sys_get` gives it, `-` where there is none (`sys: language=<n> clock_24h=<n> timezone_min=<n> volume=<n> key_tones=<n> eq=<n> pause_on_unplug=<n> brightness=<n> backlight_s=<n> autolock_s=<n> legacy_cp1251=<n> key_clicks=<n> slider_lock=<n>`, then `sys: OK`); `reset` is `fw89_sys_reset` (`sys: OK` or `sys: FAIL <errno>`) (`ui/sdk/sdk_ui.c`) |
| `fw89 call dial NUMBER\|answer\|hangup\|reject\|clear\|dtmf DIGITS` | calls as an app does (`fw89_telephony_dial` and friends, telephony builds): `call <op> <0\|-errno>`; the call's progress follows as `telephony: call dialing\|alerting\|incoming\|active\|held\|ended` (the built-in cell answers a call attempt with CM SERVICE REJECT, so a dialled call ends at once) |
| `fw89 sim-pin PIN` | gives the SIM its PIN as an app does (`fw89_telephony_pin`, telephony builds): `sim-pin <0\|-errno>`; the card's answer follows as `telephony: pin ok\|wrong\|blocked` |
| `fw89 radio tx [on\|off]` | The bench's transmit switch (decisions D38, debug builds only): sets the setting `receive_only` (namespace `telephony`) for the next start: `telephony: transmit setting <on\|off> <0\|-errno> (from the next start)`, or for `on` `telephony: transmit setting refused (<why>, block <id>, <-errno>)` when the phone's IMEI wasn't read or its transmit calibration fails its check. Then `radio: tx <on\|off> now <ret>`: what this session may do. At every start `telephony: transmit <on\|off>` or `telephony: transmit refused (...)`. Test `test/emu/transmit_test.py` |
| `fw89 cellmon` | The cell monitor (apps/cellmon, [gsm-cell-monitor.md](gsm-cell-monitor.md)): starts the app, brings it to the front and prints its lines, `cellmon: <label>: <value>` for each of them (`State`, `Cell`, `BSIC`, `PLMN`, `LAC`, `CI`, `RXLEV`, …, `NB 1` …). Also available under Menu → Developer → Cell monitor. |
| `fw89 telephony report [SECONDS\|off]` | services/telephony's report: `telephony: heap <s> used=… grown=… free=… largest=…` (used: heap in use; grown: signed change since telephony started, on the shared heap), `telephony: l1 requests … \| indications …`, in debug images `telephony: cell blocks …` (and the packet channel's lines while it runs), in release images `telephony: stack used=…`, and last `telephony: l1ctl tx=…`. Alone it prints the report once; with SECONDS (1–86400) every SECONDS from now on (`telephony: report every <s> <0\|-errno>`), `off` or 0 stops that (`telephony: report off <0\|-errno>`; -ENOTCONN when the stack never started). Off at start: the start-up `telephony: summary` lines at 1, 5 and 30 s, and the report after an event that matters (`telephony: event …` and `telephony: state …` first; rate-limited per kind, ten minutes), come by themselves |
| `fw89 net status` | the network devices of `/proc/net/<name>` and the routes of `/proc/net/route/ipv4`: `net: if NAME ADDRESS/BITS STATE mtu N` per device (`lo`, the modem app's `fw89tun0`), `net: route ...` per route, `net: routes N`, `net: dns ADDRESS` (the DNS client's servers, `-` when none; `platform/net.h`, implemented by `os/nuttx/adapters/net.c`), `net: OK` (`services/init/src/net_cmd.c`; doc/browser.md) |
| `fw89 httpd [start [PORT]]\|stop\|status` | the test HTTP server on the loopback address with one built-in page (`httpd_page.h`): `httpd: listening 127.0.0.1:<port>` (PORT default 80), `httpd: running 127.0.0.1:<port> served <n>`, `httpd: stopped (<n> served)`, `httpd: FAIL ...` (`services/init/src/httpd.c`; doc/browser.md) |
| `fw89 browser fetch URL`, `fw89 browser` | the browser app's own console command (`struct fw89_app_def.command`, on the UI thread): starts the app if need be and loads URL, ending with `browser: OK` (its arrival is `browser: loaded <url> status=<n> bytes=<n> links=<n>` or `browser: failed <url> <why>`); an address it can't take ends with `browser: FAIL <why>`; without `fetch`, `browser: idle\|loading <url>` then `browser: OK` (apps/browser, doc/browser.md) |
| `fw89 ui-alert low-battery N\|battery-empty N\|boot\|shutdown\|charging\|error TEXT\|none` | shows a system screen or dialog, or TEXT as an error (one word, `_` for a space) (`ui-alert: OK`) |
| `fw89 wallpaper PATH\|default` | fits a JPEG or PNG to the screen and keeps it as the idle wallpaper (`/data/fw89var/settings/wallpaper`, the SDK's `fw89_wallpaper_set`), or goes back to the theme's: `wallpaper: OK` or `wallpaper: FAIL <errno>` |
| `fw89 ui-bench` | `ui-bench: full-screen list render+update avg <us> us (<n> frames/s), list step avg <us> us` and `ui-bench: heap <bytes> bytes, used <n>, max used <n>, frag <n> %` (LVGL's heap) |
| `fw89 erase-delay MS` | debug builds of installed images: Erase drives sleeps MS after each block it erases (0 off), so its progress screen can be watched (emulators before pmb887x-emu 88ed528a8f erased instantly: [emu-gaps](emu-gaps/README.md#fixed-upstream)); the sleep counts in the `storage: erase timing` line (its `delay_ms=`). `erase-delay: <ms> ms` |
| `fw89 app-start-bench [ROUNDS]` | the start-time benchmark (D131): every packaged app and Files, Settings and Apps started ROUNDS times (default 3, the first round cold), each timed from the request to its first frame and to the UI taking keys again, with the package open's parts (record, data window, hot window); then the relink a new image brings. Lines `app-start: ...` on the console and in /card/fw89var/logs/app-start.txt. Without a console (the S66), a file /card/fw89/app-start-bench.txt holding ROUNDS starts it 10 s after start-up and is renamed to .done |
| `fw89 gfx-stats [reset]` | debug builds: the graphics path's cost by stage since the last reset, by the STM: `gfx-stats: window <ms> ms frames <n> (<x.y>/s)`, then for each stage used `gfx-stats: <stage> n <n> total <us> avg <us> max <us> us px <pixels> load <n> permille` (refresh, render, flush_wait, dif, img_copy, img_dma, fill_dma, java_write, java_wait, video_conv, video_copy, direct, java_direct, img_argb), `gfx-stats: done`. Stages are described in `platform/include/platform/gfxstats.h`; `test/emu/gfx_stats.py` runs the spike's scenarios ([spikes/S-display-path.md](spikes/S-display-path.md)) |
| `fw89 gfx-proto [dma2d\|direct\|area\|yuv\|javalvgl on\|off]` | debug builds: the display-path spike's prototype switches (`gfx-proto: dma2d=off direct=off area=off yuv=off javalvgl=off`); all off unless the build had `FW89_GFX_PROTO=<mask>` in its environment (1 dma2d, 2 direct, 4 area, 8 yuv), for running the emulator tests with them on |
| `fw89 gfx-argb [rgb]` | debug builds, pauses the UI: one full-screen ARGB8888 picture sent 5 times converted by the CPU and 5 times as ARGB through the DIF's converting bit map: `gfx-argb: <w>x<h> conv avg <us> rgb565 avg <us> argb avg <us> runs 5`; leaves the DIF's picture on the screen (with `rgb` the CPU's) |
| `fw89 ui-pause`, `fw89 ui-resume` | stop and restart the UI's drawing and key handling; `display-test` and `key-log` pause it first, and it stays paused until `ui-resume` |
| `fw89 stack [fill LEFT]` | the command thread's high-water mark: `fw89: stack <used> of <size>` (`fw89: stack unknown` without stack colouring); `fill` first uses the stack down to about LEFT bytes above its bottom, to test the warning and the margin check |
| `fw89 stack overflow` | a thread named `stack-ovf` with a 2 KiB stack writes 64 bytes past its bottom: the margin check stops the phone with `PANIC stack overflow: stack-ovf pid <n> stack <bottom>-<top> sp <sp>`; `fw89: stack overflow not caught` if it doesn't |
| `fw89 stack all` | every thread's high-water mark from procfs: `fw89: stack <pid> <name> <used> of <size>`, with ` NEAR` when less than 1 KiB of a stack more than half used stays unused, then `fw89: stack all done <threads> near <n>` (debug builds) |
| `fw89 obex last` | the last OBEX request that failed on the file system: `fw89: obex last PUT /data/x failed: EIO (Internal Server Error)`, or `fw89: obex last none` ([obex.md](obex.md), "When a request fails") |
| `fw89 cell-scan` | SGOLD debug image, the CX70 only: one receive-only look at the GSM cells around, about 35 s ("cell:" lines, hw/gsm-l1-sgold.md; they tell where the phone is) |
| `fw89 free` | the heap: `fw89: free heap <bytes> used <bytes> free <bytes> largest <bytes>` (NuttX's `mallinfo`; largest is the biggest free block), then `fw89: free midlet-heap <bytes>`, estimated MIDlet capacity before the frame and VM thread are allocated (3–6 MiB, then a 2 MiB fallback, zero if none fits). Debug images log the actual capacity as `javad: MIDlet heap <bytes> bytes` on successful startup |
| `fw89 display-test` | draws colour bars, a 1-pixel grid and gradients in separate windows (`display-test: patterns drawn`), waits up to 10 s for Enter, clears the screen, redraws it with 10 timed full-screen DMA updates (`display-test: full-screen update avg <us> us …`), switches the backlight off and on and the panel to sleep and back, and draws the windows again (`display-test: redrawn after the wake-up`, `display-test: done`) |
| `fw89 display-info` | the panel: `display: panel <name> <w>x<h> id 0x<id> <unread\|ok\|mismatch> strap <0xNN\|none> detected <name\|none> recoveries <n> vsync <h><l> present\|absent`; the strap is the module's (doc/hw/display.md facts 40, 68), recoveries the flush timeouts recovered (fact 74), vsync the stock's VD loopback check (fact 73) |
| `fw89 display-standby-test` | EL71, pauses the UI: the JBT6K71's stock deep standby, about 2 s, the stock wake-up without drawing, 5 s to look at what the panel kept, then the UI redraws: `display-standby-test: deep standby now`, `… awake, nothing redrawn: look for 5 s`, `… redrawing`, `… done` (doc/hw/display.md, open questions) |

`test/emu/display_test.py --board B [--no-build] [--update-goldens]` runs it in the emulator
(T3.2): both screenshots must equal `test/emu/<board>/goldens/display-test.png`, and the PMIC
and GPIO trace must show the backlight on, off and on (and, on the S75, the W2182 pins). It
then shows the SIM PIN dialog over the idle screen at a fixed clock (`fw89 ui-alert pin`), which
must equal `test/emu/<board>/goldens/pin-dialog.png`, and the call screens (the dialler after
four digits on the idle screen; the active, incoming and ended call set with `fw89 ui-status
call=`), which must equal `test/emu/<board>/goldens/call-{dial,active,incoming,ended}.png`. It
prints the panel id, the full-screen update time and the backlight sequence:

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/display_test.py --board el71
```

`test/emu/nor_data.py --board B [--runs N] [--seed S] [--only STEPS] [--no-build]` is the `/data`
acceptance run (T3.1, [hw/nor-flash.md](hw/nor-flash.md)): a directory pre-loaded with `mkdata`
mounts and checks; files survive restarts and removals stick; the file-system overhead
(`overhead:` lines); the RWW proof; `--runs` power cuts (default 20; check.sh uses 5): the VM is
stopped at a random moment during `fs stress` and the next boot runs `fs verify`; then
`fw89img verify` on the last flash. It starts its instances with `--rw` and prints the seed of
the cut times; `--seed` repeats a run. `--only rate [--rate-seconds S]` measures the update rate
instead (`fs rate` on a fresh format, 60 s by default; not part of the default steps).

```sh
FW89_FULLFLASH_S75=… python3 test/emu/nor_data.py --board s75 --runs 20
FW89_FULLFLASH_EL71=… python3 test/emu/nor_data.py --board el71 --only rate
```

### Memory card

The card is mounted at `/card` (vfat, long UTF-8 names) by storaged when it answers, at boot and
after every card-detect edge (D25; [hw/mmci.md](hw/mmci.md)). To try it by hand:

```sh
.venv/bin/python test/fixtures/card/gen.py dir tmp/card
python3 tools/fw89.py run --board el71 --debug --sdcard tmp/card/card --seconds 30 --keep
python3 tools/emu/emu.py serial <tree>-run-el71 --send 'fw89 fs ls /card\r' --expect 'fs: ls done'
python3 tools/emu/emu.py mon <tree>-run-el71 qom-set /machine/peripheral/SD_SLOT inserted false
python3 tools/emu/emu.py stop <tree>-run-el71
```

A directory becomes a 504 MB FAT16 card (QEMU's vvfat) that keeps nothing the phone writes; an
image (`gen.py image`, or any FAT image up to 1 GiB) is copied to `build/run/<name>/sdcard.img`
first, and the phone's writes stay in that copy until the instance starts again. `emu.py serial
--send` sends non-ASCII text as UTF-8, so Cyrillic and CJK paths can be typed.

`test/emu/card_test.py --board B [--no-build] [--only nocard,dir,image]` is the acceptance run
(T3.4): without a card `/card` is absent and nothing waits; a directory card lists with the
host's names and sizes, files match the manifest's CRC-32, read throughput through FAT and raw
(`throughput:` line), and hot plug (`hotplug:` line) unmounts and remounts `/card`; on an image
card a 5 MiB and a Cyrillic-named file survive a reboot, then `fsck.vfat -n` and an mtools copy
check the image on the host. Work files go to `build/card-test-<board>/`.

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/card_test.py --board el71
```

The display API for the UI is `platform/include/platform/display.h`, called directly (no NuttX
LCD device): LVGL's flush callback passes its area and buffer to `display_flush_async()`.

At start-up every build boots the DSP from the image's own copy of the stream (D12) and prints `dsp: booted mask 0x0801
stream <bytes> bytes sha256 <8 hex digits> in <us> us` or `dsp: refused: <reason>`, then
`fw89_main: dsp <0|-errno>`; a refused stream leaves the rest running.
`test/emu/dsp_test.py --board B [--no-build] [--only tone|headset|corrupted]` (T3.6) checks
`tone 440 3` in the WAV capture (440 Hz ±1 %, 3 s ±50 ms, no dropout over 5 ms, with
`tools/emu/audio.py`'s `tone_spans()`), on the EL71 also two tones at steps 8 and 10 (6 dB apart
±1 dB), the loudspeaker and headset routes in the PMIC trace (headset: `--accessory
headset-stereo`, the play/pause key held), and on both boards a flash whose DSP stream has one
changed byte: refused, console still answering.

### The UI

The UI (`ui/`, T4.2) starts from `fw89_main` in every build: LVGL runs on its own thread, which
reads `/dev/keys`, the bus and the debug commands between `lv_timer_handler()` runs. The fonts,
strings, theme and images are generated at build time (`ui/ui.cmake`): the fonts, by each
density's `fontSource` in `doc/ui/tokens.json`, on the EL71 by `tools/fonts/build_fonts.py`
(lv_font_conv, from the Noto subsets in `assets/fonts/`, with the Phosphor icon font of
`tools/ui/gen_icons.py`) and on the S75 by `tools/fonts/build_pixel_fonts.py` (1 bpp, from the
bitmap fonts in `assets/fonts/pixel/` named in `tools/fonts/pixel.toml`) with the pixel-art icons
of `tools/ui/gen_pixel_icons.py` (D35); `tools/fonts/subset.py` makes both kinds of subsets from
the ranges in `tools/fonts/fonts.toml`. The strings by
`tools/i18n/gen_strings.py` from `assets/strings/<lang>.toml`, the theme by
`tools/ui/gen_theme.py` and the wallpaper and boot image by `tools/ui/gen_images.py`, both from
`doc/ui/tokens.json`. `build_fonts.py --density D --cost --out DIR` prints the flash cost of each
Noto range; `tools/fonts/check_glyphs.py` fails when a string uses a character the fonts of
either density don't have, and the host test `ui.noblend.s75` (`test/host/ui/noblend.c`) when
any S75 text or icon pixel is blended.

A walk file (`test/ui/<name>.walk`) drives both tests: `cfg`, `status` and `alert` lines are the
commands above, `key ROLE[:long]` presses a key by role (or `0`–`9`, `star`, `hash`), `expect
PATH` checks `ui-state`'s path and `shot NAME` compares the screen exactly. `test/ui/shell.walk`
covers the shell around the apps (Developer and Messages): the switcher, the volume HUD, END in
an app and on the idle screen, the power screens and the keypad lock.
- **Host** (`ui.shell.el71`, `ui.shell.s75` in ctest): `test/host/ui/runner.c` renders off-screen
  with a simulated clock and compares with `test/host/ui/goldens/<board>/<prefix>NAME.png`.
  Rewrite the goldens with ctest's own command line (`ctest -V -R ui.shell` shows it) plus
  `--update`, e.g. `build/host/ui/ui_host_<board> --walk test/ui/shell.walk --out DIR --prefix
  shell- --goldens test/host/ui/goldens/<board> --update`.
- **Emulator:** `test/emu/uidemo.py --board B [--no-build] [--update-goldens]` boots the debug
  image, waits for `input: END released`, sends the walk with `trace=1` and waits for each key's
  `ui: shown … keys <n>`; screenshots go to `build/run/<name>/` and are compared with
  `test/emu/<board>/goldens/<walk>-NAME.png`. It ends with `ui-bench`. The emulator's screenshots
  equal the host's. A walk line `emu-only OP ARGS` runs only in the emulator (the host runner
  skips it), `host-only OP ARGS` only on the host (where most apps are stand-ins whose screen is
  `probe`).
- **Camera** (D138, D140): the emulator's CIF and OV9650 see a picture or a clip
  (`--camera image:PNG|video:FILE`; never `webcam` in tests). `test/emu/camera_input.py` generates
  the inputs (no files in the tree): `image:bars`, `image:shapes` and `video:clip` given to
  `uidemo.py --camera` (or `emu.py --camera`) name them, and its references model the sensor's
  fill and YCbCr. The EL71 needs `--device siemens-el71+ov9650`, the E71 has the sensor. Walk
  steps for a live picture: `log REGEX` waits for a serial line after the last key (the Camera
  logs `camera: viewfinder ready` and `camera: saved PATH` as the screen shows them),
  `shot-settled NAME` retries the comparison until the picture matches (with `--update-goldens`:
  three equal screenshots in a row). `test/emu/camera_photo_test.py --board el71|e71` checks
  photos at every size, quality and format against the input; `test/emu/camera_record_cam_test.py
  --board el71|e71` records from the camera seeing the clip and prints the frame rate and the
  per-picture split (`record: per picture`); `test/emu/camera_bench_test.py --sections cif`
  times the camera path alone and prints the sensor's frame period (measured, and as its
  registers give it; doc/hw/camera-sensors.md). Key latency (serial console; in `dmesg.log`
  only from 300 ms): every `ui-stats: key` line ends with
  `queued X ms`, the key's wait from its scan to the UI reading it; the walk step
  `max-latency KEY MS` fails when the last key's queued + total exceeds MS on the phone's clock
  (and prints `latency KEY …`). `uidemo.py --icount shift=4,sleep=off` clocks the CPU by
  instructions, slower than the handset for the camera's work (the 176 × 144 MP4 encode 8x the
  plain emulator's, the handset's about 1.7x), so a thread that starves the UI on the handset
  starves it there too: `test/emu/camera-latency.walk` (check.sh `camera-latency`).
- **Settings and About** (T6.3): `test/ui/settings.walk` runs on the host as `ui.settings.<board>`
  (a runner with only the settings and about apps; goldens `settings-*.png`) and in
  `test/emu/settings_test.py --board B [--no-build] [--update-goldens]`, which also changes every
  setting by keys and reads them back with `fw89 sys` across a restart (`mon system_reset`),
  checks the brightness as `LIGHT_PWM1` in the PMIC trace, the language in the screenshot
  `settings-restart-ru` and the volume as the level of confirm beeps in the WAV, then
  `fw89 sys reset`.
- **Idle screen, menu and lock** (T6.1): `test/ui/idle.walk` runs on the host (`ui.idle.<board>`)
  and, with the emulator-only `test/emu/idle-apps.walk` (every app from the menu, a song on the
  widget, a user wallpaper), in `test/emu/idle_test.py --board B [--no-build]
  [--update-goldens]`, which also checks the lock on the trace lines, the widget's play/pause on
  the WAV capture and the wallpaper over a reset.

**Key-to-screen latency** (debug builds on the phones, `platform/lagtrace.h`): after Right or
Left in Music's Now playing, and after a gapless change to the next track, the UI prints one
line with the STM times (ms) of each step, from the key's arrival at the UI thread (`auto`: from
mediad's receipt of audiod's END) to the frame on the panel:

```
lag: next key 0.0 call 0.0 mediad 0.0 now_sent 0.3 reply 0.4 now_in 0.4 song 0.6 cover - update 1.0 draw 80.5 flushed 90.9 open 90.1 preload 378.9 playing 90.1 ring 359.3 ms rebuilds 0 frames 1
```

`call`/`reply`: the app's `fw89_media_next()`; `mediad`, `now_sent`: mediad took the request and
published the NOW event; `now_in`: the UI got it; `song`, `cover`: the reads of the index and the
thumbnail pack; `update`: Music changed the screen; `draw`, `flushed`: the first and the last area
of the next frame left for the panel; `open`, `preload`: mediad's two audiod opens returned;
`playing`: the UI got audiod's PLAYING state of the new track; `ring`: audiod's decoder found its
PCM ring full the first time. `rebuilds` counts full rebuilds of the screen, `frames` the frames
sent after the update. A step that didn't happen within 3 s is `-`. `test/emu/player_test.py
--only lag` checks the line.

`key-log` lines name keys by boardgen's (the bsp's) names and roles by FW89's (`-` for none).
Slider levels are hex, bit n = `fw89_board_slider_gpio[n]` high. At boot the input driver logs
`input: END held at start, ignored until released` when END is down, and `input: END released`
when it goes up. While END is down, the keys on its input line (KP_IN0: NAV_UP and SEND on both
phones) are hidden too ([hw/keypad.md](hw/keypad.md) fact 6), so tests that press keys wait for
that line.

`test/emu/key_log.py --board B [--no-build] [--update]` runs it on the debug image in the ONLINE
startup scenario (END held for 5 s): the log goes on while END is held, then, after the hold, the
test presses every key of the board's table, END for 1.5 s and NAV_DOWN for 0.9 s. The log, times
masked, must equal `test/emu/<board>/goldens/key-log.txt`; the test also checks the long-press and
repeat times and that the log was on during the hold. It waits for each key's release line before
the next key, because emulated time doesn't keep pace with the wall clock.

## RAM boot

`tools/fw89.py build --ram [--debug]` and `--config bare --ram` build payloads that
the bsp's `boot.sh` loads over the serial cable into SDRAM, with no flash write code at all; they
are how FW89 runs on a real phone (D38). Build options, the guarantees, the PMIC allow-list, the
`boot.sh` command lines and load times, and the hardware steps are in [ramboot.md](ramboot.md);
the boot ROM and preloader facts in [hw/uart-boot.md](hw/uart-boot.md); the staged procedure for
the real phones, its status and the emulator gaps to watch in
[hardware-bringup.md](hardware-bringup.md). The emulator test is
`test/emu/ramboot_test.py --board el71|s75` (in `scripts/check.sh`).

### Flash installs

SGOLD2 builds publish one compact `FW89_<PHONE>_From_0008.bin` under
each phone's build directory when its audio resources are embedded.
See [SGOLD2 flash installs](flasher.md) for setup, filenames, offsets
and readback. The two phones sharing an image can have different
erase block sizes and different audio donors. Debug builds use the
same filenames under `build/<phone>-debug/`. RAM and diagnostic builds
do not publish these files.

For the S66 application, use `--board sgold-132x176` and the
[separate S66 kit](s66-flasher.md); with `--debug` it has the debug console ("Debug commands"),
without the commands for chips only SGOLD2 has. The `--board s66` target retains
its diagnostic shell.

`python3 tools/kit.py --flasher-only` loads the environment and the local
`../FW89-hw/kit.env` defaults, builds the selected images and refreshes only the flash installs in
`../FW89-hw/flasher/` (see "The hardware kit" below). Verify each from its folder with
`sha256sum -c SHA256SUMS`.

### The hardware kit

`tools/kit.py` rebuilds every image the owner uses in one go, from a committed tree, into the kit
folder (default `../FW89-hw`). The default run updates RAM, flash and emulator files for all supported phones.
- **RAM boot:** `<board>/fw89-<board>-debug.bin` (S68: also `fw89-s68-cs2.bin`; S66: the release
  application payload `s66/fw89-s66-app.bin`). None for the E71: it is only flashed (the owner,
  2026-12-18), with `e71.sh` in the kit (both 64 MiB chips, 0020:8819 and 0089:887E).
- **Optional memory card** (`--sdcard`) writes `sdcard/<board>/fw89.img`, the same payload, keeping the image it replaces as
  `fw89-previous.img`. Only the EL71 and S75 have the stock patch that boots it (`vkp/`).
- **Flash** files go in `flasher/<image>/`. EL71/E71 and S75/S68 use the same debug images as the emulator. Pass `--release` for release flash installs. S66 always uses release. A shared image's install is
  two files, always written together ([flasher](flasher.md#the-apps-area-file-d111)): the core,
  the image itself, `FW89-<revision>_<PHONES>_From_0008.bin`, written at 0x80000: built
  with `kit.env`'s bases, it embeds every phone's stock resources (`tools/embedded_audio.py`;
  the DSP startup stream goes into every variation, RAM payloads too, `tools/dsp_bundle.py`);
  and the apps area (D111), `FW89-<revision>_<PHONES>_Apps1_From_<addr>.bin`, erased, from the
  block after the image to the end of the apps area (`tools/apps_image.py`, made by `fw89.py
  flash --apps-out`; flash map 5 has one apps run per phone, D136). The kit also writes both
  as one file, `FW89-<revision>_<PHONES>_Full_From_0008.bin`: the core at 0x80000, erased up to
  the apps file's address, then the apps file, so one write at 0x80000 reflashes a phone from
  any older flash map. The S66's are the install and undo files of its backup
  (`flasher/sgold-132x176/s66/`); it gets no apps or Full file.
- **Emulator:** the whole flash, `emu/fw89-<board>-emu.bin` (not the S66).

Up to 16 targets build concurrently by default. Set `--jobs N`
to change this limit. Each target gets a share of the available CPUs. Fresh trees reuse
Git archives under `build/nuttx-archives/` keyed by submodule commit. Each target keeps
its own writable sources and compiled NuttX export.

The kit builds each shared debug image once. The emulator
tests cover RAM boot on EL71, S75 and S68, card boot on EL71 and S75 with `--sdcard`, and
the S66 full image. A failure is retried once alone. The kit installs passing boards and
publishes flash files only if all selected boards passed. It updates checksums and writes
`BUILD.txt`.

- Quick and focused runs publish each completed output immediately. Shared flash filenames
  include the short Git hash at startup and `-dirty` for local edits. Flash checksums update
  at publication. The overall report is written at the end of a successful multi-output run.
- `--quick` skips emulator tests. It checks the NuttX export against the source and
  configuration inputs, submodule revisions, compiler and saved output hashes. It reuses
  phoneME VMs that pass `--check-prebuilt` and shares the MIDP JAR when the Java sources,
  fonts, tools and CLDC class contents match. It still runs Ninja, which tracks changes
  to sources, CMake files and file lists. Firmware checks and packaging still run.
- To force one export to rebuild, remove its generated `build/<target>/nuttx-*/export.json`.
  A regular full kit run without `--quick` runs the export, Java and CMake configuration
  steps unconditionally. For a clean build of a specific target, use `tools/fw89.py build`
  with `--fresh` and the corresponding board and build options.
- `--board el71` limits a run to one phone and its shared flash image. Repeat for more phones.
- `--ram-only` and `--emu-only` are quick updates for one kind of output. The former includes
  the loader and accepts `--sdcard`. S66 has no kit emulator image.
- `--flasher-only` updates just the install files. Use `--flasher-only --release` for the
  previous release-only behaviour.
- **Serial loader.** The kit tests full RAM images through the staged ram89 uploader using
  `FW89_RAM_LOADER`. To update only the uploader and board launchers in an existing kit, run
  `python3 tools/kit.py --kit ../FW89-hw --loader-only`. This skips image builds and testing.
  See [RAM boot](ramboot.md#hardware-kit-serial-upload) for the original loader option.
- **Fullflashes:** the stock fullflashes come from `FW89_FULLFLASH_<B>` (the tests' base, the
  owner's firmware) and `FW89_EMU_FULLFLASH_<B>` (the emulator image's base), set in the
  environment or in the kit's `kit.env`.
- **Logs:** in `build/kit/logs/`.

## Debugging FW89 with gdb

The emulator has a gdb server. `emu.py start … --gdb` listens on port 1234 with the CPU halted;
only one such instance can run on the machine. To pick a port, pass QEMU's own option instead:

```sh
E="python3 tools/emu/emu.py"
$E start mytask-el71 --device siemens-el71 --flash build/el71/flash.bin --serial \
  -- -gdb tcp:127.0.0.1:23481 -S
gdb-multiarch -q build/el71/fw89-bare.elf \
  -ex 'set architecture armv5te' -ex 'target remote 127.0.0.1:23481'
(gdb) break fw89_os_start
(gdb) continue
$E stop mytask-el71
```

- Load the ELF (`fw89-bare.elf`, later `fw89-el71.elf`) for symbols; the image in the flash
  is the same code, so no `load` is needed. The ELF is built with `-g`.
- `-S` halts the CPU at reset, in the boot ROM. The bootcore reaches FW89's `__start` at
  0xA0080100 about 120 ms (emulated) later; break there or on any later symbol.
- `.ramfunc` code is linked at its SRAM address, so breakpoints in `hal_boot_clocks` and
  `hal_boot_ebu` work once `hal_boot_early()` has copied it, not before (use `hbreak` to stop
  in it the first time).
- `tools/emu/gdb/handover.gdb` prints the CPU, SCU, CGU, EBU, VIC, PM_WADOG, STM and USART0
  state at any stop: `gdb-multiarch -q -batch -x tools/emu/gdb/handover.gdb -ex 'target remote
  127.0.0.1:23481' -ex 'handover-stop 0xA00808FC' -ex handover-dump` (an address, for example
  `fw89_os_start` from `arm-none-eabi-nm`). This is how
  `doc/hw/boot-handover.assets/fw89-postinit-*.txt` were made.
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

## Worktrees

Every task works in its own worktree on its own branch (see [../BRIEF.md](../BRIEF.md)):

```sh
git -C /workspace/FW89 worktree add -b fw89-<name> /workspace/FW89-wt/<name> main
cd /workspace/FW89-wt/<name>
scripts/worktree-setup.sh
```

`scripts/worktree-setup.sh` initialises each submodule with `git submodule update --init
--reference <main tree's submodule>`, so the worktree borrows the main tree's objects and
nothing is downloaded again; only commits the main tree's checkout lacks are fetched. It then
creates `tmp/` (gitignored, for temporary files). When the main tree has no checkout of a
submodule, the script fetches it over https instead and says so.

Because the worktree borrows objects, the main tree's submodule checkouts must stay in place
(don't `git submodule deinit` them in the main tree while worktrees exist).

The script is safe to rerun. In the main tree or a plain clone it just runs `git submodule update
--init`.

Each worktree has its own `.venv/`: run `scripts/setup-toolchain.sh` in it as well (apt packages
already present make this quick).

### Removing stale worktrees

`scripts/worktree-prune.py` lists the worktrees and says for each why it stays; `--remove`
deletes the stale ones and `--delete-branches` their merged branches (`git branch -d`). A
worktree is stale only when nothing would be lost and nobody uses it: not locked, HEAD on main,
`git status` clean (ignored build output aside), every HEAD, branch, tag and stash of its
submodules (nested ones too) also in the main tree's submodule (a commit made in a worktree's
submodule lives only there; what a branch of the submodule's remote has doesn't count), no process
inside it, and no git activity for `--min-age` hours (12 by default, so a new worktree whose
branch has no commits yet stays). Keep one for good with `git worktree lock --reason "…" <path>`.
Build folders are a cache: a `build/<name>` folder that no build has touched for `--build-max-age`
days (2 by default) goes too, and so does an emulator test's folder (under `build/run`,
`build/check`, or with a `flash.bin` in an image's folder) after `--run-max-age` days (1 by
default), in the main tree and every worktree that isn't locked, unless a process uses it (its directory, or a path on an emulator's command line).
Folders that are only read once made and are costly to make again stay (`SOURCE_CACHES` in the
script: the fetched sources, the patched SGSN, the Teakra tools, `build/cache`).
`--install-hook` adds a post-merge hook that runs `--remove --delete-branches` in the background
after every merge, logging to `.git/worktree-prune.log`.
