# Flash word programs cost about 20 times more host time than on the previous emulator

- Phone(s): el71, s75, s68 (every RAM-boot run that fills /data)
- Emulator: /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-2f6ddc8e/pmb887x-emu
  (build-fresh); compared with /workspace/pmb887x-emu-bt, commit b843c39334
- Found by: the test-health pass (scripts/check.sh, emu tier: ramboot, ramboot-mmc, ramboot-stock)
- Status: open; the cause is not established

## What happens
`test/emu/ramboot_test.py --board el71 --no-build` alone on an otherwise idle host. Up to the
`fw89 fs fill /data/fw89-full 400 65536` command, the phone runs at about 0.8 times real time:
205 s of phone time in about 260 s of wall time. During the fill it programs about 4.0 million
16-bit words (trace lines `[FLASH0]: <n> program word`) in the test's 240 s window. That window
is only about 12 s of phone time, and the fill has no answer before the test gives up. The run
took 510 s of wall time for 217 s of phone time.

The same test on pmb887x-emu-bt (worktree packages, 2026-12-18 04:03, the same command list)
programmed 14.1 million words and finished the fill. Its whole run took 240 s of phone time in
246 s of wall time. The two traces are the same size per line (about 85 bytes), so the extra
time isn't trace output. In the full check, ramboot-mmc and ramboot-stock stopped at the same fill
on every board they run on, ramboot on el71 and s68 did too, and s75 ramboot stopped one write
earlier (`fs write /data/fw89-ramboot.bin 70000 5`). Every el71 ramboot run on build-fresh in the
other worktrees (cx75-base, cx75-helix, s66-midi) stops at the fill. Every run on
pmb887x-emu-bt gets past it.

## What should happen
A word program costs about as much host time as before. The two runs differ in the emulator and
in the branch (packages against test-health). No change to FW89's flash write path is known
between them, but that was not bisected either.

## Minimal reproducer
```
PMB887X_EMU=/workspace/pmb887x-emu/build-fresh/pmb887x-emu \
FW89_FULLFLASH_EL71=<EL71 fullflash> test/emu/ramboot_test.py --board el71 --no-build --name rb
# build/run/rb-el71-fw89/trace.log: count "program word" lines per 10 s of phone time
```
Candidate emulator commits between the two, not bisected: 58fe09abaf (EBU: BUSCON.WRITE enforced
on chip select windows), 4faee25a35 (EBU: SDRAM self-refresh status), 3c5762dfbd (module bus
errors). The old emulator can no longer run the current ramboot test to the end: test/emu/key_log.py
can't read its bsp's list-form `extends`, so the run stops at the dial step before the fill.

## Effect on FW89
ramboot, ramboot-mmc and ramboot-stock fail at the fill on el71, s75 and s68. Their later steps
are not checked: ENOSPC on a full /data, the tree and rm after it, and poweroff. The firmware
side was not changed.
