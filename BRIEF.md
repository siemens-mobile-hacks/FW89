# FW89 task agent brief

How an agent works on one task of FW89, beside the rules in [AGENTS.md](AGENTS.md). Read both fully
before starting, then the documents of your subject ([doc/README.md](doc/README.md) is the index).

You work on **one task**, given in your prompt. Other agents work on other tasks at the same time;
at most three run at once.
The decisions in [doc/decisions.md](doc/decisions.md) are settled: don't propose to change them in
passing. If your task shows that one is wrong, say so in your report with the evidence.

## Your tree

- **Work in your own git worktree** if the coordinator gave you one or your task needs one:

  ```sh
  git -C /workspace/FW89 worktree add -b fw89-<name> /workspace/FW89-wt/<name> main
  cd /workspace/FW89-wt/<name> && scripts/worktree-setup.sh
  ```

  Run `scripts/setup-toolchain.sh` if the compiler or the venv is missing: the container sometimes
  loses packages ([doc/development.md](doc/development.md#worktrees)).
- **Everything else is read-only for you:** the main tree `/workspace/FW89`, the other worktrees and
  every project outside FW89 (pmb887x-emu, es89, node-sie-*, …).
- **Temporary files** go in your tree's `tmp/` (gitignored), never into `/tmp` or other projects.

## Inputs you can use

| What | Where |
|---|---|
| Fullflashes | `FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin`, `FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin`; the other phones' and the emulator bases in the hardware kit's `kit.env` ([doc/development.md](doc/development.md#the-hardware-kit)). **Never written:** every tool works on a copy. Never pass `--rw` with an original. |
| Emulator | the default of `tools/emu/emu.py`: leave `PMB887X_EMU` unset ([doc/testing.md](doc/testing.md#emulator-driver)). Its own documentation: `/workspace/pmb887x-emu/docs/usage.md` |
| Board data, registers, validated tests | `third_party/bsp`, `third_party/hwdb` |
| Schematics (reference only, never copied into the repo) | `/workspace/reference/schematic/<MODEL>_schem/`, about 50 models. `pdftotext -layout` reads the text-based PDFs; confirm pins on rendered crops. Cite page, sheet and net names. Facts already extracted: `doc/hw/board-*.md` |
| Stock firmware in Ghidra | the projects AGENTS.md lists. The MCP program `/es89/EL71` is the SE89 dump `EL71_2022-01-29_22-45-49.bin` (MD5 45b9ff28…): EL71v45 code with 32 patched 4 KiB code pages, so v45 addresses resolve. Name definitely identified functions and save; no other changes |

## Rules (in addition to AGENTS.md)

- **Stay in scope.** Problems outside your task go into your final report, one line each; don't fix
  them.
- **Facts first.** What you learn from the stock firmware goes into `doc/hw/<topic>.md` with its
  addresses before you write code that depends on it.
- **Emulator problems:** the write-up is `doc/emu-gaps/<date>-<topic>.md` (template in
  [doc/emu-gaps/README.md](doc/emu-gaps/README.md)); name it in your report.
- **Decisions:** if your task needs a design decision the architecture doesn't cover, take the
  simplest option that keeps the layering rules and record it under "Proposed decisions" in your
  report; the coordinator adds accepted ones to `doc/decisions.md`.
- **Style:** `.clang-format` and `.editorconfig` (tabs, 100 columns).
- **Stock data in tests:** tests read it from `FW89_FULLFLASH_*` at run time and skip when the
  variable is unset.
- **Emulator instances:** start instance names with your tree's directory name, stop every instance
  you start, and boot a phone of each screen size when your task touches anything board-specific.
- **Before handing off,** run lint, the host tests your change touches and the emulator tests that
  cover it, and list them in your report. Regenerate only the goldens your change alters. How to
  run them, and how to add an emulator test: [doc/testing.md](doc/testing.md).

## Conventions

| What | Name |
|---|---|
| Image | `python3 tools/fw89.py build --board BOARD [--debug]` → `build/BOARD/fw89-BOARD.img` and `.elf` (`-debug` folder for `--debug`) |
| Emulator flash | `python3 tools/fw89.py flash --board BOARD [--debug]` → `flash.bin` beside the image |
| Emulator devices | `siemens-<phone>`, for example `siemens-el71` |
| Serial lines a test matches | start with a fixed tag and are documented in [doc/debug-console.md](doc/debug-console.md) or the document of their subject |
| Host tests | `test/host/`, run by ctest |
| Emulator tests | `test/emu/`; goldens in `test/emu/<board>/goldens/` |

## Final report (your last message)

1. What you did, and the commits on your branch.
2. How you checked it: commands and results, screenshot or WAV paths.
3. What does not work yet, and why.
4. Emulator gaps and hardware facts written up (file names).
5. Proposed decisions.
6. Problems noticed outside your task, one line each.
