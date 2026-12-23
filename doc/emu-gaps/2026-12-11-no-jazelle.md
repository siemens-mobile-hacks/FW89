# The ARM926EJ-S has no Jazelle: BXJ is a BX and the Jazelle registers are constants

- Phones: el71, s75, s68
- Status: open, seen in the source of 631b8405c5

## What happens

`trans_BXJ` in `qemu/target/arm/tcg/translate.c` is equivalent to BX. JIDR, JOSCR and JMCR are
constant 0, so software can't tell that Jazelle is there. The CP14 registers c3 (array layout) and
c4 that the stock writes aren't defined, so writing them is an undefined instruction.

## What should happen

With JMCR.JE set the ARM926EJ-S runs Java bytecodes in hardware: BXJ enters Jazelle state at the
bytecode `lr` points to, with the stack cache in r0–r3, the handler table at r5 and the special
handlers (null pointer, bounds, configuration invalid, prefetch abort) at table +0x400. The evidence
is the stock on real phones: its VM (EL71 A0A95D0C, S75 A0A68934, S68 A08CA0BC) sets JMCR =
0x38000001 and c3 = 0x1200 from the configuration-invalid handler, which the hardware calls only in
Jazelle state, and FW89's probe ran bytecode in hardware on the owner's S75
([../hw/stock-java.md](../hw/stock-java.md) fact 15). Bit meanings: Hackspire's public "Jazelle"
page (ARM's DDI 0225A isn't public).

## Minimal reproducer

Read JIDR (`mrc p14, 7, r0, c0, c0, 0`) on an emulated phone: 0. On an ARM926EJ-S it is the
implementation's non-zero id.

## Effect on FW89

The emulator tests of the Jazelle back end cover only what runs without Jazelle: the interpreter's
BXJ dispatch as a BX, the switch's start, preempt, resume and stop, and the handlers entered
directly (`fw89 java jazelle selftest`, without the configuration handler because c3 is undefined
here). Everything in Jazelle state needs a phone.
