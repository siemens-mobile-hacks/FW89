# A buffered program over a programmed A half completes in the emulator, times out on an E71

- Phones: any with an M58PR or Intel M18 part (0020:8819, 0089:887E): e71, el71, s68
- Status: open, seen in the source of 631b8405c5

## What happens

With the program regions modelled, `cfi_intel_region_error` (`qemu/hw/block/cfi-flash/intel.c`)
still accepts a buffered program (0xE9) into a control-mode A half that already holds data. It
completes after its typical program time and the status reads 0x80.

## What should happen

On a tester's E71 (ST 0020:8819, CFI 0200) a 16-byte buffered program over the A half at 0x393C2E0,
which held `33 33 04 00 4c 45 00 00` followed by 0xFF and whose first word was to change from `3333`
to `0000`, timed out twice:

```
data: program at 0x213c2f0: timeout
```

(The offset is the end of the failing unit in the data region.) Two writes lost in the session
before were the same kind of rewrite. The stock E71v45 changes programmed data in place with
single-word programs (0x41): 50 of 56 single-word programs in 40 s of boot went into A halves that
already held data, and none of its buffered programs changed an A half programmed before the session
([../hw/nor-flash.md](../hw/nor-flash.md) fact 37). The datasheet's control mode (sections 5.1, 5.2)
allows further programs into A halves and doesn't say whether a buffered one must fail.

## Minimal reproducer

Program an A half of a control-mode region with a buffered program, then clear more bits in it with
a second one: the emulator reports success. On an FW89 image, trace `FLASH*` during a sieffs journal
close.

## Effect on FW89

The emulator can't show which rewrites the real part refuses. `hal_cfi_program` changes the words of
a range that already holds data with single-word programs, as the stock does, and keeps buffered
programs for blank ranges.
