# The emulator aborts on a branch into the last bytes of a page it runs as MMIO

- Phones: all; seen on the S68, on the S65 (`sgold-sleep`, `sgold-gsmnet-bluetooth-s65`) and, with an earlier emulator, on the EL71
- Status: open, seen with 4338c1f979 and its successors (qemu 6d94729644 mends another case of the
  same assertion)

## What happens

```
qemu-system-arm: ../../qemu/accel/tcg/translator.c:701: record_save: Assertion
`offset <= db->record_start + db->record_len' failed.
```

1. FW89's crash log writer asks every partition of the flash for its status and puts it back to read
   array (`wait_idle()` in `hal/src/cfi/cfi_crash.c`), from SRAM with interrupts masked. A phone
   allows that.
2. The model keeps the partition out of ROMD mode (`cfi_flash_romd_unmap()`) until `romd_threshold`
   array reads. The code in it runs as MMIO, one instruction in a block.
3. In the S68 image the Thumb instruction at A0271BC4 is `b` to A0271BFE, 2 bytes before the end of a
   1 KiB page.
4. `insn_crosses_page()` reads the halfword at `pc_next` = A0271BFE. It is at offset 0x3A of the
   block, whose record holds only the 2 bytes of the branch, so it isn't next to them.

At the abort `record_start` was 0, `record_len` 2 and the recorded bytes were the image's own `e01b`:
the flash was in read-array mode.

## What should happen

The block ends after its one instruction, without a record of the halfword at the target:
`record_save()` could leave out a read past a gap, or `insn_crosses_page()` could be skipped when the
first page is MMIO.

## Minimal reproducer

`python3 test/emu/logs_test.py --board s68 --no-build` with FW89 814f1e286 (debug), several instances
at once: about half of them lose the emulator within seconds of the start after a crash, with
"Connection refused" in the test's log and the assertion in `build/run/<name>/emu.log`. It comes and
goes with where the linker puts code.

## Effect on FW89

None on a phone. The `logs` test can fail with "Connection refused". Other tests wait for an answer of the
console that doesn't come: `build/run/<name>/emu.log` has the assertion then. With one image a phone may hit
it at every start, as the S65 did, and with the next at none.
