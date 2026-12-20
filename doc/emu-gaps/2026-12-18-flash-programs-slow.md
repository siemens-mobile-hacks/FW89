# Flash word programs cost about 20 times more host time than on the previous emulator

- Phone(s): el71, s75, s68 (every RAM-boot run that fills /data)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: test/emu/ramboot_test.py --board el71 --no-build with FLASH* traced:
  during the /data writes about 800,000 program words per 10 s of phone time, with phone time at
  about 0.16 times real time, so about 13,000 words per host second (2026-12-18: about 17,000).
  Programs now take the chip's time (qemu fb1127b5eb), so phone time moves on, but the host cost per
  word is about the same. Filed on /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary
  build-2f6ddc8e/pmb887x-emu (build-fresh); compared with /workspace/pmb887x-emu-bt, commit
  b843c39334
- Found by: the test-health pass (scripts/check.sh, emu tier: ramboot, ramboot-mmc, ramboot-stock)
- Status: open; the cause is not established. FW89's tests no longer depend on it: the fills and
  the large write wait by phone time (2026-12-18, below)

## Real-time Bluetooth playback on EL71, 2026-12-20

On master `dd0ab6e4fe` with QEMU `0831352cbc` and BSP `911eaba592`,
a remote sink can run out of sound while the phone reports no underruns.
With the EL71 debug build and private btvirt configured as in
[Bluetooth](../bluetooth.md), run

```sh
python test/emu/bluetooth_files_test.py --board el71 --no-build --name bt-sustained --audio sbc --sustained
```

The receiver prints the largest host-time interval between packets.
The 60 s 48 kHz stream contained 7,500 packets with continuous RTP
timestamps, 2,880,000 decoded samples per channel and a 440 Hz tone.
In one run the host received them in 60.01 s, with a 22.9 ms 99th
percentile interval and individual gaps of 160, 187 and 188 ms. The
emulated CPU thread used 159, 186 and 179 ms of host CPU time during
those gaps. It spent less than 1 ms waiting in the host run queue.

In repeat runs, sampling `info registers` on the QEMU monitor when no
packet arrived for 40 ms and mapping R15 with the EL71 ELF showed
`hal_cfi_put`, `program_chunk` and other NOR program functions.
The stacks included sieffs directory updates and the log writer's
`flush_locked`. Long intervals occurred around 30 and 60 s after boot
as well as during log writes. A separate BlueZ 5.85 / PipeWire 1.6.2
guest recorded audible gaps at the speaker with continuous RTP counters.
The evidence links the host delays to flash programming. It does not
establish their cost on a handset. The storage path is unchanged.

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

*2026-12-18 (fw89-main-failures):* measured without any trace, on the EL71 RAM payload
(`fw89 fs write /data/bench.bin 4194304 3`, the phone's time read from its STM through the
monitor): idle, the phone runs at 1.00 times host time; during the write at 0.032 (4.5 s of phone
time in 139 s of host time). So the cost is the emulator's per flash write, not the trace. The
comparison with pmb887x-emu-bt could not be repeated: its loader and the current one both time out
writing the current payload (`writeMemory(): response timeout`). In the phone's own time the write
is as fast as before (the Intel/ST parts finish an operation at once), so `ramboot_test.py` and
`ramboot_stock_test.py` now give the fill and the large write their budget in phone time
(`expect_phone`, the STM read through `emu.py mon`, as doc/development.md asks), with an hour of
host time only for an instance that stops; the OBEX push's reply cap is 120 host seconds. A
host-speed fix in the emulator would only make the runs shorter.

With the fill waited for, the runs showed a firmware fault the host timeout had hidden: `fw89 fs
fill` ran on the console thread at priority 100, powerd's, and under FIFO without time slices
(`CONFIG_RR_INTERVAL=0`) the CPU-bound fill starved powerd until the watchdog switched the phone
off (`wdt: powerd missed its heartbeat for 10069 ms`; s68 ramboot, s75 ramboot-mmc and
ramboot-stock on all three; sieffs's free-space search on a nearly full volume never waits).
The fix is D127: powerd runs above every FW89 thread but the watchdog's, and its file writes go
to a thread at 80 (`services/powerd/src/io.c`); `test/emu/disk_fill_test.py` guards it. The
same fill starved the UI (100 too) past its 20 s heartbeat on the S68, so the `fw89 fs` commands
run at 80 as well.
