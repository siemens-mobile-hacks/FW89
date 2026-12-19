# The ARM926EJ-S has no Jazelle: BXJ is a BX and the Jazelle registers are constants

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: BXJ, JIDR/JOSCR/JMCR and CP14 unchanged (source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf, QEMU submodule's target/arm
- Found by: Java speed task (doc/hw/stock-java.md)
- Status: open

## What happens

`trans_BXJ` in qemu/target/arm/tcg/translate.c is "Trivial implementation equivalent to bx".
JIDR, JOSCR and JMCR (`jazelle_regs` in target/arm/helper.c) are `ARM_CP_CONST` 0: writes are
ignored, JIDR reads 0, so software can't tell that Jazelle is there. The CP14 registers c3
(array layout) and c4 that the stock firmware writes aren't defined, so writing them is an
undefined instruction.

## What should happen

The ARM926EJ-S runs Java bytecodes in hardware once JMCR.JE is set: BXJ enters Jazelle state
at the bytecode `lr` points to, with the stack cache in r0-r3, the handler table at r5, the
special handlers (null pointer, bounds, configuration invalid, prefetch abort) at table +0x400.
The evidence is the stock firmware on real phones: its VM (EL71 A0A95D0C, S75 A0A68934, S68
A08CA0BC) sets JMCR = 0x38000001 and c3 = 0x1200 from the configuration-invalid handler, which
the hardware only calls in Jazelle state; the owner's S75 scores 2500 on JBenchmark with it.
Bit meanings: Hackspire's public "Jazelle" page (ARM's DDI 0225A is not public).

## Minimal reproducer

Read JIDR (`mrc p14, 7, r0, c0, c0, 0`) on an emulated phone: 0. On an ARM926EJ-S it's the
implementation's id (non-zero). A FW89 debug build has no probe yet (see "Effect"); the
stock's software-only scores in the emulator are in doc/hw/stock-java.md fact 11.

## Effect on FW89

A Jazelle back end for FW89's VM can't be developed or tested in the emulator. Work stopped at
the study (doc/hw/stock-java.md, "What this means for FW89"); any such back end would ship
behind a runtime switch, off by default, and need the owner's phone to validate.

**Update (Jazelle back end task, 2026-12-11):** the back end was built anyway (D82), behind
the switch and off by default, after the owner's probe on the S75 ran bytecode in hardware
(doc/hw/stock-java.md fact 15). In the emulator FW89 tests only what runs without Jazelle:
the interpreter's `BXJ` dispatch as a `BX`, the switch's start, preempt, resume and stop, and
the handlers entered directly (`fw89 java jazelle selftest`; the configuration handler is
skipped because c3 is undefined here). The hardware paths (the spill, the configuration,
anything in Jazelle state) need the phone: tmp/NEXT-java-jazelle2.txt in the task's worktree.
A Jazelle model in the emulator would let all of it run in java_test.
