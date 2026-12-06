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
| `host` | host tests, ctest over `test/host/` | skipped (T0.2, T1.x, T4.x, T5.x) |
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
