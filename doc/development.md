# Development

How to set up a machine, which third-party revisions FW89 builds against, how to run the checks
and how worktrees are made. The rules themselves are in [../AGENTS.md](../AGENTS.md).

## Setup

```sh
git clone <FW89 repository> FW89
cd FW89
scripts/worktree-setup.sh      # in a clone: git submodule update --init, and tmp/
scripts/setup-toolchain.sh
```

Don't clone with `--recurse-submodules`: it also fetches the submodules' own submodules, which
FW89 doesn't need.

`scripts/setup-toolchain.sh` is idempotent. Rerun it whenever the container has lost packages;
when everything is present it finishes in about two seconds. It:

- installs with apt (through sudo when not root) whatever is missing or no longer works:
  `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi`, `cmake`, `ninja-build`, `genromfs`,
  `python3-venv`, `perl`, `nodejs`, `node-corepack`;
- creates the Python venv in `.venv/` and installs `tools/requirements.txt` into it (tasks that
  need a Python package add it there, pinned);
- checks Node (20 or newer) and that `pnpm` starts. Ubuntu's corepack 0.24 cannot run pnpm 12, the
  current "latest"; if `pnpm` does not start, the script installs pnpm 10.34.9 through corepack as
  the global default;
- links a small program against newlib-nano for the ARM926EJ-S, to prove the cross compiler works.

Use the venv's tools with `. .venv/bin/activate` or by prefixing `PATH` with `.venv/bin`. NuttX's
build finds kconfiglib's `olddefconfig`, `menuconfig` and friends there.

Fetching uses https only; the container has no ssh.

## Third-party pins

All submodules live in `third_party/`. They are initialised without `--recursive`: FW89 needs none
of their own submodules (the bsp's `third_party/printf` is for its test programs).

| Path | Upstream | Pin | Commit |
|---|---|---|---|
| `third_party/nuttx` | https://github.com/apache/nuttx.git | `nuttx-13.1.1` (latest stable) | `4268617f28ad0ed7e900a081ea1b33c9347458b3` |
| `third_party/nuttx-apps` | https://github.com/apache/nuttx-apps.git | `nuttx-13.1.1` | `3c772ea35b9245972e18999828f7b533e6fc57cc` |
| `third_party/lvgl` | https://github.com/lvgl/lvgl.git | `v9.6.0` (latest v9) | `80ca777e37a2b176770726a02e07a6fb79ef0b39` |
| `third_party/littlefs` | https://github.com/littlefs-project/littlefs.git | `v2.11.3` | `6cb4e86540eca0d9ba62500a298385c9d863c8be` |
| `third_party/bsp` | https://github.com/Azq2/pmb887x-dev.git | the commit pmb887x-emu uses | `e0a593722cf0a4e7a6e138fba308e26de0742f2a` |

The pins were taken on 2026-12-06.

**Moving a pin:** check out the new revision inside the submodule, `git add third_party/<name>`,
and update this table and [../THIRD_PARTY.md](../THIRD_PARTY.md) in the same commit. The bsp pin
follows the emulator: take `git -C /workspace/pmb887x-emu/bsp rev-parse HEAD`, so the register
data matches the emulator binary. The bsp is read-only to FW89 (architecture §3).

## Checks

```sh
scripts/check.sh               # all tiers
scripts/check.sh lint          # one or more tiers by name: lint build host emu
```

Each tier prints its output, then the summary lists every tier as PASS, FAIL or SKIP. The script
exits non-zero if any tier fails.

| Tier | What | State |
|---|---|---|
| `lint` | `scripts/lint.py` over the repository, then its self-tests | implemented |
| `build` | both board images, release and debug | skipped (T2.2) |
| `host` | host tests, ctest over `test/host/` (`cmake -S test/host -B build/host`, `cmake --build build/host`, then `ctest`) | implemented: `test/host/tools/` (T0.2), `test/host/fw89img/` (T1.1), `test/host/boardgen/` (T1.2), `test/host/media/` (T5.3); more from T4.x, T5.x |
| `emu` | emulator tests, when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75` are set | skipped (T2.2, T2.3, T7.1) |

### Lint rules

`scripts/lint.py` needs only Python 3, not the venv. It scans every file Git would commit
(tracked, plus untracked files that are not ignored) except `third_party/` and `test/lint/`.
Each violation is printed as `rule: path[:line]: message`.

| Rule | What it refuses |
|---|---|
| `layering-nuttx` | `#include <nuttx/…>` or `<arch/…>` outside `os/` |
| `layering-regs` | a register header outside `hal/` and `os/nuttx/arch/`: anything under a `regs/` directory (FW89's shim `hal/regs/pmb887x.h`), the bsp's generated `gen/cpu.h`, `gen/dsp.h`, `gen/board*.h`, `gen/peripheral/…`, and `pmb887x.h` / `pmb887*_regs.h` / `pmb887*_dsp.h` |
| `layering-apps` | in `apps/`, a `<…>` include other than `<fw89/…>` or a C17/POSIX header, or a `"…"` include that leaves the app's own directory `apps/<app>/` |
| `spdx` | a `.c .h .S .py .ts .mjs .sh .cmake` file or `CMakeLists.txt` without `SPDX-License-Identifier:` in its first 20 lines |
| `blob-size` | a file over 512 KiB outside `test/fixtures/` |
| `blob-name` | a file named `user-rom*`, `*.bin`, `*.fbk` or `*.esn` (any case) |
| `blob-hash` | a file whose SHA-256 is listed in `scripts/blob-hashes.txt` |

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
emulator driver's PNG comparison and the WAV analysis with synthetic inputs.
`test/host/fw89img/` runs fw89img's TypeScript tests with Node (one ctest per test file) and its
typecheck; the tests on real fullflashes run when `FW89_FULLFLASH_EL71` / `FW89_FULLFLASH_S75`
are set.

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

- **Run state:** `build/run/<name>/`, kept after `stop`: `flash.bin` (the copy the emulator runs),
  `cmdline`, `emu.log` (emulator and QEMU output), `serial.log`, `audio.wav`, `trace.log`,
  `sdcard.img` (a copy, when `--sdcard` names an image). `start` on an existing name stops that
  instance and clears its directory.
- **Start options:** `--device` and `--flash` are required. `--serial`, `--wav`, `--sdcard`,
  `--accessory`, `--startup`, `--gdb` (port 1234, so one instance at a time), `--trace`,
  `--trace-io`, `--trace-log`, `--trace-time` are passed to the emulator; any trace goes to
  `trace.log`. Arguments after `--` go to QEMU, for example `-- -rtc base=2025-01-01T12:00:00`
  for a fixed clock (the phone adds its own time-zone setting) or `-icount shift=3,sleep=off`.
- **Serial console:** USART0 is connected to a bridge that appends everything to `serial.log`.
  `serial --expect` and `wait --serial` search the whole log; `serial --send T --expect R` only
  searches what arrives after the send. `--send` understands `\r`, `\n` and `\xNN`. Headset
  accessories take the console lines, so the console is silent in headset tests.
- **Scripts:** one command per line: `sleep S`, `key K[:ms] …`, `shot NAME` (to
  `OUTDIR/NAME.png`), `expect REGEX [TIMEOUT]` (each expect searches after the previous match),
  `# comment`. `capture NAME <start options> --script FILE --out DIR` starts, runs the script and
  stops.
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
  ([research/emulator-audit.md](research/emulator-audit.md#esn)).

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
