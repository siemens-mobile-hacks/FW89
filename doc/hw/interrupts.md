# Interrupts: address 0, exception vectors, VIC and FIQ

## Summary

FW89 on NuttX puts its exception vectors at **0xFFFF0000** (SCTLR.V = 1) and leaves **virtual
address 0 unmapped**. The reason is that, once SCU_ROMAMCR bit 0 is cleared, physical address 0 is
not a private vector page. It is a mirror of internal SRAM: the same bytes as 0x00080000, where FW89
keeps its L1 page table. The stock firmware avoids this by enabling ITCM at 0 first; FW89 keeps ITCM
at 0x01000000, like the bsp. FW89 currently leaves ROMAMCR set (the boot ROM stays visible at PA 0),
which doesn't matter while VA 0 is unmapped.

The bare-metal programs (`os/bare`, no MMU) instead move ITCM to address 0 and keep low vectors
there, as the stock firmware does (fact 11).

The VIC is per-source: each source has a priority (0 masks it) and an FIQ route bit. Reading the
CURRENT register opens a priority frame and ACK closes it, separately for IRQ and FIQ.

## Facts

### Address 0

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | At the jump to FW89, SCU_ROMAMCR (0xF440007C) = 1 and PA 0 reads the boot ROM (the same words as 0x00400000: `E59FF018` × 4, an `ldr pc` vector table). | el71, s75 | [boot-handover.md](boot-handover.md) fact 8; [interrupts.assets/addr0-el71.txt](interrupts.assets/addr0-el71.txt), [-s75](interrupts.assets/addr0-s75.txt) | verified (emulator) |
| 2 | After clearing ROMAMCR bit 0, **PA 0 is internal SRAM**: a word written at 0x00080000 reads back at 0x00000000, 0x00020000 and 0x00800000, and a word written at 0x00000004 reads back at 0x00080004. SRAM (96 KiB) is mirrored every 128 KiB below 8 MiB; 0x00800000 is its home in the emulator. | el71, s75 | interrupts.assets/addr0-*.txt; pmb887x-emu (SRAM at 0x00800000 and its mirrors; the BROM mirror at 0 is switched by the SCU, `qemu/hw/ifx/scu/scu.c`) | verified (emulator) |
| 3 | In each 128 KiB window, the 32 KiB above SRAM's 96 KiB reads 0 (0x00018000). | el71, s75 | interrupts.assets/addr0-*.txt | verified (emulator) |
| 4 | Consequence: low vectors without TCM would share their bytes with the first page of SRAM, wherever software uses SRAM at 0x00080000. The bsp's SRAM layouts leave the first 8 KiB (intram/tcm) or 16 KiB (flash) of SRAM free and copy their vectors to 0 (`lib/ld/intram.ld:10`, `lib/ld/flash.ld:60`, `lib/init/reset_handler.c:40-42`). | el71, s75 | bsp; facts 2 | inference |
| 5 | The stock firmware enables ITCM at 0 (region register 0x00000011) before it clears ROMAMCR, so its low vectors live in ITCM. | el71, s75 | [boot-handover.md](boot-handover.md) facts 8–9 | verified |
| 6 | FW89 on NuttX: SCTLR.V = 1, a 4 KiB SRAM page (inside FW89's SRAM area) mapped at VA 0xFFFF0000, VA 0 unmapped (a NULL access takes a data abort). Exceptions, IRQs and NuttX's own SVC run through it on both phones. | el71, s75 | `os/nuttx/arch/pmb887x/pmb887x_mmu.c`; `test/emu/nuttx_nsh.py --ostest` | verified (emulator) |

### VIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 7 | VIC_CON(n) holds the source's priority (bits 3:0, 1–15; 0 masks the source) and the FIQ route (VIC_CON_FIQ, bit 8). Source numbers are the VIC line numbers of the bsp's `lib/gen` headers (USART0 RX 6, TBUF 5; GPTU0 SRC6 93; SCU EXTI0 for the FIQ test). | el71, s75 | bsp `unit/vic/test.c:68-76`; emulator `vic.c` | verified (emulator) |
| 8 | Reading VIC_IRQ_CURRENT (or VIC_FIQ_CURRENT) returns the highest-priority pending source in bits 7:0 and opens a frame at its priority; 0 means none and opens nothing. Writing 1 to VIC_IRQ_ACK (VIC_FIQ_ACK) closes the newest frame. An ACK with no frame open is ignored. | el71, s75 | emulator `qemu/hw/ifx/vic/vic.c` | verified (emulator) |
| 9 | A source can be raised by software through its SRC register (SRE \| SETR). SCU EXTI0 routed to FIQ this way is taken on the FIQ vector at once when CPSR.F is cleared; the FIQ handler masks the source (VIC_CON = 0) before ACK. | el71, s75 | bsp `unit/vic/test.c:91-97`; "FIQ selftest OK" in the nsh boot log | verified (emulator) |
| 10 | NuttX's ARM9 code starts every thread with FIQ masked (`arch/arm/src/arm/arm_initialstate.c`, PSR_F_BIT). FW89's flash images start them with FIQ open (NuttX patch 0037), and NuttX's exception handlers run with it open; NuttX's `up_irq_save()` masks IRQ only. | el71, s75 | NuttX 13.1.1 source | from code |
| 11 | With the MMU off (os/bare), ITCM moved to address 0 (CP15 c9 ITCM region register = 0x00000011, the stock's value, fact 5) holds the low vectors: after copying a table there, IRQs (software-raised SCU EXTI0 and GPTU0 SRC7, GPTU0 T2A overflow, USART0 TBUF) and an undefined instruction are taken through it. Data writes to 0 reach the ITCM. | el71, s75 | `os/bare/vectors.S`; `tools/emu/haltest.py` (suite `vic`, selftest `crash`); emulator `qemu/target/arm/arm926-tcm.c` (ITCM is a RAM region mapped at its base) | verified (emulator) |

## FIQ in FW89

A flash image routes one source to FIQ: GPTU0 service request 5, timer T0's overflow, which comes only
when no tick ran for 500 ms (`pmb887x_timer.c`; [watchdog.md](watchdog.md#fw89s-policy), "On a hang").
The handler serves the PMIC watchdog under its lease and, when that ran out, saves the interrupted
registers and has the report written; otherwise it returns and nothing notices it. It calls no OS
function. Any other source routed to FIQ is masked, counted and logged by the tick.

Code that no FIQ may interrupt masks it itself: the flash driver around each command sequence
(`cfi_irq_mask()`), the crash writer, the switch-off loop and the reset. T0 stands still during an
SCCU sleep, with the tick. A RAM boot keeps FIQ masked in every thread, because the handler could meet
memory that is paged out.

## Sequence

The address-0 probe (facts 1–3), run on the bare image (`os/bare`), which leaves ROMAMCR and the MMU
alone:

```
fw89img build-flash … --image build/<b>/fw89-bare.img --out build/<b>/flash-bare-probe.bin
tools/emu/emu.py start nuttx-port-addr0 --device siemens-<b> --flash … --serial \
  -- -gdb tcp:127.0.0.1:23491
tools/emu/emu.py wait nuttx-port-addr0 --serial '\nHB 2\n'
gdb-multiarch -q -batch -x doc/hw/interrupts.assets/addr0.gdb build/<b>/fw89-bare.elf
tools/emu/emu.py stop nuttx-port-addr0
```

## Open questions

- On real hardware, is PA 0 after the ROM unmap the same SRAM mirror? The bsp's free space at the
  start of SRAM suggests it, but no hardware read exists. FW89 doesn't depend on the answer.
