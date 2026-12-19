# NOR flash: program and erase finish at once, and suspend does nothing

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T3.1
- Status: fixed upstream in pmb887x-emu 902ba35e62 (qemu `block: cfi-flash: model Intel program
  and erase timing`, `... AMD program and erase timing`), FW89's default emulator since 2026-12-18.
  An EL71 first boot now spends about 125 s formatting /data's 157 blocks, as a real phone does.

## What happens

`qemu/hw/block/cfi-flash/intel.c` carries out a word program, a buffered program and a block
erase inside the bus write that confirms it (`cfi_intel_word_program`, `cfi_intel_buffer_commit`,
`cfi_intel_block_erase`, lines 375–465). The status register reads ready (SR.7 set) on the very
next read. The CFI typical and maximum times the model reports are not used for anything.

The program/erase suspend command 0xB0 is accepted when the PRI declares suspend (line 548), but
its handler only logs it (lines 656–658): the status register never shows SR.6 (erase suspended)
or SR.2 (program suspended), and resume (0xD0) has nothing to resume.

Times FW89 measures in the emulator are therefore driver overhead only (HAL suite `cfi`
diagnostics): block erase about 181 µs, word program about 262 µs, full write buffer about
350–376 µs, on both phones.

## What should happen

The chips take time, and their CFI tables say how long ([../hw/nor-flash.md](../hw/nor-flash.md)
fact 4): EL71 (M58PR512LE) word 64 µs, full buffer 2048 µs, block erase 1024 ms typical, four times
that at most; S75 (0x880D/0x881C) word 256 µs, buffer 512 µs, erase 1024 ms typical. During that
time the partition reads status, and an erase can be suspended (SR.6 set within the suspend
latency) to read or program another block of the same partition, then resumed.

## Minimal reproducer

```sh
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite cfi
# emulated times: erase 181 us, word 263 us, full buffer 376 us
# ok 53 - cfi: erase suspends # SKIP the erase finished before the suspend command
```

## Effect on FW89

- `hal_cfi_suspend()` and `hal_cfi_resume()` follow the Intel command set (0xB0, SR.6/SR.2,
  0xD0) but are untested: the HAL suite skips its suspend test. `/data` doesn't use them yet.
- The read-while-write proof (`fw89 rww`) has to hold the data partition in status mode for a
  set time (`hal_cfi_set_min_busy`) instead of relying on real busy periods.
- Debug builds' `fw89 flash-times PROGRAM_US ERASE_MS` (`hal_cfi_set_min_erase` for erases) give
  every program and erase a chip's typical time, an erase's wait sleeping and a program's polling
  as on hardware. The emulator tests of installs use the EL71's (2048 µs, 1024 ms); without them
  an install that starved powerd on the phone passed (D111 amendment, 2026-12-18).
- Write and erase timings, and with them `/data`'s latency on the phone (an erase per sieffs
  reclaim, about 1 s each on hardware), can't be measured in the emulator.
- A power cut can't fall inside an operation: the power-cut test (`test/emu/nor_data.py`) only
  covers cuts between flash operations. Half-programmed words or half-erased blocks are not
  exercised.

## Seen again: package installs starving the watchdog (2026-12-18)

On the owner's EL71, `install /card/fw89/ffmpeg.elf` (1.6 MiB) switched the phone off with
`wdt: powerd missed its heartbeat for 10098 ms, switching off`. The install ran at powerd's
priority, and the driver polls the status register while it programs, about 2 ms per write
buffer on this chip. The emulator's packages tests passed, because each program finishes at
once. Emulator pmb887x-emu 2f6ddc8e2e.

The packages branch (fw89-packages, 771e3bb7) adds a debug command, `fw89 flash-times
PROGRAM_US ERASE_MS`, that gives FW89's flash driver the chip's times in the emulator. An erase's
wait sleeps and a program's polls, as on hardware. With the EL71's figures (2048 µs, 1024 ms) the
old code gives `missed its heartbeat for 10069 ms`, and the fixed one passes. This adds the time
in FW89, not in the model. It doesn't model status reads during a busy period, suspend, or a
power cut inside an operation. Long flash work can't be trusted in the emulator unless a test
turns these times on.
