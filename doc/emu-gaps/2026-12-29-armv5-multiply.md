# ARM926 emulation can hide invalid multiply operands

- **Scope** All PMB887x boards using the ARM926 model and the host ARM codec tests.
- **Status** Test limitation. The operand handling is visible in pmb887x-emu
  `4338c1f979` (QEMU `0a9c588e71`). The example below runs under qemu-arm 10.2.1.

## What happens

A multiply can produce the expected result in QEMU even when the first input register
also holds the destination. This occurs with both `MUL` and `SMULL` in ARM state.
The ARM926 in `qemu/hw/ifx/soc/pmb887x/pmb887x.c` uses the translator in
`qemu/target/arm/tcg/translate.c`. Its `op_mla` and `op_mlal` load both inputs
before writing the result and do not reject this overlap.

## What should happen

Before ARMv6, the first input of `MUL` or `MLA` must differ from the destination.
For a long multiply it must differ from both halves of the result. See the register
restrictions in the [Arm Assembler Reference, DUI 0489C](https://documentation-service.arm.com/static/5ea689299931941038ded38c#page=109).
The restriction gives no basis for expecting a particular exception or product on the
phone. A successful emulated decode cannot establish whether the instructions are valid.

## Minimal reproducer

Run this only with the user-mode emulator. The example deliberately violates both
restrictions. Its final instruction uses the Linux exit convention.

```sh
mkdir -p tmp/arm-overlap
cat >tmp/arm-overlap/bad.s <<'ASM'
.syntax unified
.arm
.text
.global _start
_start:
    mov r0, #6
    mov r1, #7
    mov r2, #6
    mul r0, r0, r1
    smull r2, r3, r2, r1
    cmp r0, #42
    cmpeq r2, #42
    cmpeq r3, #0
    moveq r0, #0
    movne r0, #1
    mov r7, #1
    svc #0
ASM
arm-none-eabi-as -mcpu=arm926ej-s -o tmp/arm-overlap/bad.o tmp/arm-overlap/bad.s
arm-none-eabi-ld -Ttext 0x10000 -o tmp/arm-overlap/bad.elf tmp/arm-overlap/bad.o
qemu-arm -cpu arm926 tmp/arm-overlap/bad.elf
echo "QEMU status $?"
```

GNU as 2.45.50.20251209 warned about both multiplies. The object still existed and
the program exited with status 0, meaning both products were 42 and the high word was
zero. On this assembler even `--fatal-warnings` returned 0 for these two warnings.

## Effect on FW89

The AAC encoder uses hand-written ARMv5E routines. In particular, inspect
`AutoCorrelation_v5.s` and `band_nrg_v5.s` when replacing the encoder. Check the
diagnostics as well as the assembler's exit status. The following check expects a
clean assembly of every such routine.

```sh
(
  set -e
  mkdir -p tmp/arm-check
  for f in third_party/codecs/vo-aacenc/aacenc/src/asm/ARMV5E/*.s
  do
    arm-none-eabi-as -mcpu=arm926ej-s --fatal-warnings \
      -o "tmp/arm-check/$(basename "$f").o" "$f"
  done 2>tmp/arm-check/diagnostics
  cat tmp/arm-check/diagnostics
  test ! -s tmp/arm-check/diagnostics
)
```

The [ARM audio tests](../testing.md#audio-decoder-fixtures-and-the-arm-bench)
check decoded samples and instruction counts separately.
