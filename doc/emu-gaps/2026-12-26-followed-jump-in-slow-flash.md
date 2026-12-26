# The emulator aborts when a block follows a jump in flash that is read as I/O

- Phones: seen on the S68, possible on all
- Status: open, seen with 4338c1f979 (qemu 0a9c588e71)

## What happens

```
qemu-system-arm: ../../qemu/accel/tcg/translator.c:701: record_save: Assertion
`offset <= db->record_start + db->record_len' failed.
```

After a flash command the model keeps the partition's memory region out of ROMD mode until enough
array reads were counted (`romd_threshold`, `hw/block/cfi-flash/cfi-flash.c`), and code there is
translated from I/O reads, which `record_save` stores as one contiguous piece. A block that follows
a direct jump goes on reading at the jump's target in the same page, which isn't next to what was
recorded, and the assertion ends the emulator.

At the abort the S68's block began at A0271BC4 with `e01b` (`b` to A0271BFE), `record_start` was 0,
`record_len` 2, and the next read was at A0271BFE. The recorded bytes are the image's own, so the
flash was in read-array mode: the firmware does nothing a phone wouldn't allow.

## What should happen

A block read from I/O doesn't follow jumps, or its record holds separate pieces.

## Minimal reproducer

`python3 test/emu/logs_test.py --board s68 --no-build` in several instances at once: about half of
them lose the emulator within seconds of the start after a crash, with "Connection refused" in the
test's log and the assertion in `build/run/<name>/emu.log`. It depends on where the image has its
jumps. The image was FW89 814f1e286, debug.
