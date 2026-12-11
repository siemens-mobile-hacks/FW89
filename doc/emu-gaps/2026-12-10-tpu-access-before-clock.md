# A TPU register write before the module's clock is on works in the emulator, aborts on the phone

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19
- Found by: the owner's RAM-boot run of FW89 1398819 on both phones (2026-12-10)
- Status: open in the emulator; FW89 fixed (layer 1 touches the TPU only after `hal_tpu_init`)
- In Russian: [2026-12-10-tpu-access-before-clock.ru.md](2026-12-10-tpu-access-before-clock.ru.md)

## What happens

FW89's layer-1 start called `l1_pdch_reset()` before `hal_tpu_init()`. The reset ends by writing
the mid-frame interrupt tick, `TPU_INT1` (0xF6400028), with a 32-bit store, before anything had
written `TPU_CLC` (0xF6400000) to switch the module on. On both phones that store is a data abort,
the same instruction each time:

```
arm_dataabort: Data abort. PC: a81d5694          (el71; s75: a81d57e4)
R0: 00002300 R3: f6400000 ... LR: a81ced04       (the return from bl l1_pdch_reset, a tail call)
```

In the emulator the same build runs past it: the write is taken, and the RAM-boot test passed.
The fault status wasn't printed then (NuttX printed FAR/FSR only with paging; FW89's NuttX patch
0006 adds them), so "the module's clock is off" is the likely cause, not a measured one: every
TPU access after `hal_tpu_init`'s CLC write works on the phone in the stock firmware, which
writes INT1 the same way (32-bit store at base + 0x28, A07FE638 in EL71v45).

## Reproducer

A bare RAM-boot payload that stores any value to 0xF6400028 before writing TPU_CLC, then prints
a line: on the phone the line never comes (data abort); in the emulator it does.

## Expected

An access to a module whose CLC has it disabled (DISS set, the state after reset) ends in a bus
error, as on the phone, so the emulator catches code that uses a module before enabling it.
Which modules behave like this on the PMB8876 is to be measured; the TPU is the one seen.
