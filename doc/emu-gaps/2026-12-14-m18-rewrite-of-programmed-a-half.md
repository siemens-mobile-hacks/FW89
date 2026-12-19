# A buffered program over a programmed A half completes in the emulator, times out on an E71

- Phone(s): e71, el71, s68 (any board with an M58PR or Intel M18 part: 0020:8819, 0089:887E)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: with the program regions modelled (qemu eafe4cac29, 5fa01c999d), a buffered
  program over an A half of a control-mode region is still accepted (`cfi_intel_region_error`).
  Filed on /workspace/pmb887x-emu-bt, commit b843c39334 (qemu 650b85d36e), binary
  /workspace/pmb887x-emu-bt/build/pmb887x-emu (`tools/emu/emu.py`'s default)
- Found by: E71 hardware run 2, 2026-12-14 ([../hw/board-e71.md](../hw/board-e71.md) fact 5)
- Status: open

## What happens

The emulated ST M58PR512LE (0020:8819) completes at once any buffered program (0xE9) of 16 bytes
into a control-mode A half that already holds data. It clears more bits in the programmed bytes
and rewrites the same values in the rest, and the status reads 0x80. The model keeps no record
of what an A half has received (see also
[2026-12-07-m18-program-regions.md](README.md#fixed-upstream) and
[2026-12-06-cfi-flash-instant-operations.md](README.md#fixed-upstream)).

## What should happen

On the tester's E71 (ST 0020:8819, CFI 0200), FW89 `0e8dc68e` closed a sieffs journal with one
16-byte buffered program over the A half at 0x393C2E0. The A half held `33 33 04 00 4c 45 00 00`
followed by 0xFF, and the program changed the first word from `3333` to `0000`. The program
failed twice:

```
data: program at 0x213c2f0: timeout
data: program at 0x213c2f0: timeout
```

The logged offset is the end of the failing 16-byte unit in the data region (flash
0x1800000 + 0x213C2E0 = 0x393C2E0). That build didn't log whether the buffer setup or the
program timed out, or the status register. Since `f48ef483` FW89 logs the phase, the last
status and the time waited. In the session before, the two writes that were lost were the
same kind of rewrite: a directory entry next to one already in its A half, and a journal close.

The stock E71v45 changes programmed data in place with single-word programs (0x41): in 40 s of
emulated boot from the tester's backup, 50 of 56 single-word programs went into A halves that
already held data. None of its buffered programs changed an A half programmed before the
session ([../hw/nor-flash.md](../hw/nor-flash.md) fact 37). The datasheet's control mode
(sections 5.1, 5.2) allows further programs into A halves. It doesn't say whether a buffered
program over a programmed A half must fail. The hardware result says this part doesn't complete
one.

## Minimal reproducer

The tester's backups aren't committed. With `tmp/e71-ffs0-after-fw89.bin` (the read-only FFS_0)
placed at 0x2840000 of an E71 fullflash that has FW89 `0e8dc68e` installed:

```sh
python3 tools/emu/emu.py start m18-rewrite --device siemens-e71 --flash FLASH --rw --serial \
    --trace 'FLASH*' --trace-time
python3 tools/emu/emu.py wait m18-rewrite --serial 'fw89_main: ui' --timeout 250
python3 tools/emu/emu.py stop m18-rewrite
grep -n -B3 'to 0393C2E0' build/run/m18-rewrite/trace.log
```

The emulator completes the buffered program at 0393C2E0, and FFS_0 mounts read-write. On the
tester's E71 the same image and flash time out, and FFS_0 stays read only.

## Effect on FW89

The emulator can't show which rewrites the real M18 part refuses. sieffs FFS_0 on the first E71
stayed read only for good: a journal close and a directory entry that the emulator accepts were
lost on the phone. FW89 now follows the stock firmware: `hal_cfi_program` changes the words of a
range that already holds data with single-word programs, and keeps buffered programs for blank
ranges. Whether that is enough is for the next E71 run to show. Nothing was worked around in
the emulator.
