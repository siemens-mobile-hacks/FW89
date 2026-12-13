# The stock firmware's Java VM (facts)

What the stock EL71v45, S75v40 and S68v52 run Java with, and how fast, for FW89's Java speed
work ([../java.md](../java.md)). Facts only: addresses and values from the fullflashes and the
Ghidra program /es89/EL71; no stock code is copied. Addresses are flash addresses (file offset
+ 0xA0000000). Studied 2026-12-11.

## Summary

- **The VM is Sun's CLDC HotSpot Implementation**, a `product` build ("Java CLDC HotSpot VM
  (build %s, %s)", A0A96621; "CLDC-1.1", "MIDP-2.0", DoCoMo profile strings), the commercial
  relative of FW89's phoneME VM: the same interpreter structure (method entry, frame layout,
  `r5` globals table), with **Jazelle DBX enabled** in the hardware.
- **No dynamic compiler was found.** The only I-cache maintenance in the VM serves bytecode
  rewriting (fact 9).
- **The stock S75 runs MIDlets at 104 MHz**, never 208 (fact 12).
- **In the emulator the stock VM never enters Jazelle** (the emulator's BXJ is a BX), so its
  emulator scores are its software interpreter's. That interpreter at 104 MHz scores **3450**
  on JBenchmark 1.0.3 in the emulator's default mode, against FW89's 1746-1769 at 208 MHz
  (doc/java.md). Most of the gap is graphics: 2D Shapes 758 against FW89's 100, 3D 599 against
  187, Fill 457 against 250, Animation 628 against 321; Text is near (1008 against 902) at half
  the clock.

## Facts

| # | Fact | Phones | Source | Status |
|---|---|---|---|---|
| 1 | **BXJ sites:** EL71 197 `BXJ r12` in A0A90C80-A0A95D60 plus `BXJ r9` at A0A95D90; S75 from A0A638E0 to A0A689F0 (199 words in the whole image match BXJ, registers r3, r9, r12; the one at A010FAD0 is conditional and outside the VM); S68 198 from A08C5068 to A08CA178. Each bytecode handler ends with the dispatch `ldrb r12, [lr]` / `ldr r12, [r5, r12, lsl #2]` / `add r6, r6, #4` / `bxj r12` (e.g. EL71 A0A90C74-A0A90C80): with Jazelle on, BXJ runs the bytecode at `lr` in hardware; otherwise it branches to `r12`, the software handler of that bytecode. | el71, s75, s68 | aligned-word scan of the fullflashes; disassembly of EL71 A0A80000-A0AC0000 | verified (static) |
| 2 | **Register conventions** in the interpreter: `lr` = Java PC (bytecode pointer); `r5` = handler table and VM globals; `r6` = Java stack pointer, **growing up** (pushes are `add r6`, frame fields stored at `[r6, #-x]`); `r7` = locals; `r8` = constant pool (+12, as phoneME); `fp` (r11) = frame; method fields as phoneME's (access flags at +0x18, bytecodes at +0x28). These are Jazelle DBX's conventions as published by reverse engineering (Hackspire, "Jazelle": r0-r3 stack cache, r4 copy of local 0, r5 bits 10-31 the handler table, 1 KiB aligned, r6 stack top growing up, r7 locals, r8 constant pool, lr the bytecode). FW89's phoneME build uses the same registers with a stack that grows **down** (`ldr r2, [r6], #4` pops), which Jazelle cannot use. | el71 | EL71 A0A90C00-A0A90C80 (method entry), A0A945F8-A0A94618 | verified (static) |
| 3 | **The handler table** is in SDRAM at **0xA8F61C00** (1 KiB aligned; loaded into `r5` from the literal at A0A9469C by the code at A0A94600 and A0A9461C). Entries 0-0xFF are the software handlers (nop → A0A91300, aconst_null → A0A91320, in the Ghidra RAM snapshot); 0xFE → A0A95D98 (`pop {r9, pc}`), 0xFF → A0A95D64 (a `svc 0x9F0001` trap). The VM's globals follow at +0x420 (current thread +0x420, saved `sp` +0x45C, class list +0x460, ROM constant pool +0x47C, timer tick +0x484). | el71 | A0A94600-A0A9469C; RAM snapshot A8F61C00-A8F62080 in /es89/EL71 | verified (static, snapshot) |
| 4 | **Special handlers** (table +0x400 onward, Hackspire's layout): +0x400 null pointer → A0A95D68 and +0x404 array bounds → A0A95D6C, both a branch to A0A95D70; +0x408 → A0A95D64 (the trap); +0x40C (entered with JE = 0) → A0A95CE8; **+0x410 (configuration invalid) → A0A95D0C**; +0x414 (prefetch abort inside a bytecode) → A0A95D70; +0x418 and +0x41C 0. A0A95D70 runs the flush of fact 6, then re-dispatches the bytecode at `lr` in software (`ldr pc, [r5, r12, lsl #2]`). | el71 | RAM snapshot A8F62000-A8F6201C; A0A95D60-A0A95DA8 | verified (static) |
| 5 | **The configuration** (EL71 A0A95D0C, run by the configuration-invalid handler, so the hardware asks for it): fact 6's flush; **JMCR = 0x38000001** (`MCR p14, 7, r9, c2, c0, 0`: bit 0 JE = 1, bits 27-29 set); **c3 = 0x00001200** (array layout: bits 8-11 = 2, the first element at word 2 = byte 8; bits 12-15 = 1, the length at word 1 = byte 4; bit 16 = 0, added; shift 0; this is phoneME's array layout too); **c0 written with 0** (`MCR p14, 7, r9, c0, c0, 0`); then, when the word at 0xA8F62478 is not 0, the 12 words at A0A95DA8 (0x00002C04, 0x00007000, 0x00008000, 0x00005401, 0x00007402, 0x00005803, 0x00003406, 0x00003005, 0x00007800, 0x00005C01, 0x00007C02, 0x00006003, then 0) are written one by one to **c4** (`MCR p14, 7, lr, c4, c0, 0`); their meaning is not published (their second byte is a bytecode: aload_2, irem, ior, bastore, ineg, pop2, caload, faload, ishl, dup2, iushr, iadd). Then `bxj r12` re-enters. A0A95CD0 sets JMCR = 0x38000001, A0A95CDC JMCR = 0x38000000 (JE off); A0A95CE8 (JE = 0 entry) turns JE on around fact 6's flush, off again, and continues in software. The same writes: S75 A0A68934-A0A68A00, S68 A08CA0BC-A08CA188 (the same instruction sequence). **JOSCR is never written** in the EL71 and S68 images (only read, EL71 A30F3FD0); the S75 has generic accessors for c0-c3 at A0018BE8-A0018C30. | el71, s75, s68 | disassembly; register meanings from Hackspire's "Jazelle" page (public reverse engineering, the ARM manual DDI 0225A is not public) | values verified (static); bit meanings as published |
| 6 | **The flush** (A0A95D84): `bxj r9` with `lr` at A0A95D94, which holds the single bytecode 0xFE: in Jazelle state the hardware spills its stack cache and calls handler 0xFE, which returns (`pop {r9, pc}`). If BXJ does not enter Jazelle, it branches to A0A95D9C, which sets JMCR = 0x38000001 and tries again. | el71 | A0A95D84-A0A95DA4 | verified (static) |
| 7 | **Interrupts and exits:** nothing in the VM handles an interrupt in Jazelle state itself; the architecture saves the J bit in SPSR and `lr` points at the bytecode, so the OS's normal return resumes it. The VM leaves Jazelle through the software handlers (unhandled bytecodes, entries 0-0xFF, with the stack flushed to memory first) and the special handlers of fact 4. | el71 | fact 4; ARM architecture | inference |
| 8 | **Where things are:** the VM's code runs from NOR (A0A80000-A0AA0000, XIP through the cache), not TCM or SRAM: the only TCM region writes in the EL71 are generic accessors (A07FD21C-A07FD25C, A000B0F0/A000B104). The handler table and globals are in SDRAM (fact 3). Pointers in the VM's globals point into 0xAC800080-0xACB71080 (Ghidra's VMALLOC1 window); the heap's exact bounds and size were not established (the string "Free heap: MMI(%i bytes)" is the VM's). | el71 | as listed | partly verified |
| 9 | **No JIT found.** The VM's one I-cache routine (A0A94534: clean D line, invalidate I line per 32 bytes over a range, `svc 0x9F0002` instead when not in a privileged mode) has seven callers, all in the interpreter (A0A91490, A0A92CD8, A0A92D20, A0A92D64, A0A92DAC, A0A92DF8 with 3 bytes, A0A92E3C with 5): each flushes the instruction it has just rewritten at `lr` (bytecode quickening). Jazelle fetches bytecodes through the instruction side, which is why a rewrite needs it. The `-comp` and `-int` options in the usage text are the generic launcher's. | el71 | A0A94534-A0A94594 and callers | verified (static) |
| 10 | **The emulator has no Jazelle:** pmb887x-emu's QEMU translates BXJ as BX ("Trivial implementation equivalent to bx", target/arm/tcg/translate.c `trans_BXJ`), JIDR, JOSCR and JMCR are constants 0 (writes ignored), and c3/c4 are not defined (an access would be an undefined instruction). The stock never reaches facts 4-6 there: every bytecode runs in its software handler. A FW89 Jazelle back end cannot be tested in this emulator ([../emu-gaps/2026-12-11-no-jazelle.md](../emu-gaps/2026-12-11-no-jazelle.md)). | emulator | /workspace/pmb887x-emu/qemu/target/arm/helper.c `jazelle_regs`, tcg/translate.c | verified (source) |
| 11 | **JBenchmark 1.0.3 on the stock S75 in the emulator** (S75v40 copy with the jar put into FFS_0 `/Games/Arcade` by `sieffsimg`; Menu, Games, Arcade, JBenchmark): **default mode 3450 and 3451** (Text 1008, 2D Shapes 758, 3D Shapes 599, Fill Rate 457, Animation 628); **memory timing (`PMB887X_MEMORY_TIMING=1`) 2223** (756, 522, 258, 119, 568). The owner's phone scores 2500 (with Jazelle, fact 5). FW89 in the emulator's default mode: 1746-1769 (902, 100, 187, 250, 321; doc/java.md). | s75 | emulator runs 2026-12-11, screenshots in tmp/ (not committed) | verified (emulated) |
| 12 | **The stock S75 runs JBenchmark at 104 MHz:** from the launch to the results (about 75 s), CGU_CON1 is written only with 0x00220002 (AHB on the PLL, 104 MHz; 35 times) and 0x00020002 (the 6.5 MHz idle; 31 times), never PHASE2 (0x0042xxxx, 208 MHz). As the S68 (clocks.md fact 22). The EL71's clock under Java was not measured. | s75 | `emu.py start --device siemens-s75 --trace-io CGU --trace-time`, 2026-12-11 | verified (emulated) |
| 13 | **Graphics:** the MIDP classes are ROMized with the VM (names such as `fillRect` A03A20AA, `drawImage` A03A6942, `drawRGB` A03965F6, `flushGraphics` A039E712 in the ROM image); how a frame reaches the display (native blits, RGB565 conversion, DMA) was not traced. The scores of fact 11 show the stock's drawing far faster than FW89's per clock. | el71 | string scan | partly verified |
| 14 | **Local 0 in software:** the stock's software `iload_0` (EL71 A0A9153C) loads local 0 from `[r7]`, and its `istore_0` (A0A91838) stores to `[r7]` only, neither reads nor writes `r4` (Jazelle's copy of local 0), and both end in the `bxj` dispatch. So the hardware must take local 0 from memory when it enters Jazelle state, or the stock would run stale values after a software `istore_0`. | el71 | disassembly A0A9153C, A0A91838 | inference (static); `fw89 java jazelle tests` r4-load/r4-trip check it |
| 15 | **The S75's Jazelle answers FW89's probe** (FW89 2e4b099b, `fw89 java jazelle probe/run`, the owner's phone): JIDR **0x64100004**; JMCR 0x38000001 written and read back; `iload_0, iconst_3, iadd, impdep1` with local 0 = 0x10 ran in hardware and came back at the software handler of impdep1 (offset 3) with r0 = 0x13 and 0x13 flushed to memory (one stack word, r6 = base + 4), after one configuration-invalid call answered with fact 5's writes (no c4 words). The next run found **JOSCR = 0x00000002** (CV still set) and needed no configuration call. | s75 | JIDR: the owner's log (s75-jazelle.log line 72, not in the tree); the runs: the owner's report of 2026-12-11 | verified (hardware) |
| 16 | **S75 diagnostic run, 2026-12-13.** Local 0 loaded from memory with r4 preset to 0xDEADBEEF. Long constants, loads and stores used the expected low word first. The null and bounds probes exited at `iaload` offset 2 with r5 low bits 0x009. The later data abort had PC 0xA89B99A6, bytecode base 0xA89B99A0, r0 = 5, r1 = 0 and FAR 0x00000009. Only the old `cached` probe has an `iaload` at offset 6. It consumed 5 as the reference and read the length at 5 + 4. | s75 | Owner's RAM boot console, `fw89 java jazelle tests`, register dump and `platform/cpu/jazelle_tests.c` | verified on hardware for the original diagnostic, corrected probe pending |

## What this means for FW89

Ranked by how much of the JBenchmark gap each explains (emulator, default mode):

1. **Graphics** (fact 11): the stock's software path at half FW89's clock draws 2D shapes 7.6
   times, fills 1.8 times and animates 2 times as fast. FW89 draws everything in interpreted
   Java (doc/java.md); the stock's drawing is native.
2. **The interpreter per clock:** Text and 3D (mostly interpreted arithmetic) score 1.1 and 3.2
   times FW89's at half the clock.
3. **Jazelle** adds on the phone what the emulator cannot show. The emulator's memory-timing
   figure for the stock's software path (2223) is already close to the phone's 2500, so on this
   benchmark Jazelle accounts for little of the stock's lead.
4. **Clock:** none: the stock runs at 104 MHz, FW89 at 208.

A FW89 Jazelle back end would need: the VM's Java stack to grow up (phoneME's grows down,
fact 2), a 1 KiB-aligned handler table with the special handlers of fact 4, JMCR, c3 (phoneME's
array layout matches c3 = 0x1200) and a JOSCR.CV policy, I-cache flushes after bytecode
rewrites (fact 9), and hardware to test on (fact 10). It exists now, off by default
(../java.md "Jazelle", D82).

## Not established

- The meaning of JMCR bits 27-29, of the c0 write and of the c4 words (unpublished).
- Which bytecodes the ARM926EJ-S executes in hardware with this configuration (`fw89 java
  jazelle scan` answers it), the word order of longs, and whether a thread switch ever clears
  JOSCR.CV (fact 15 shows it kept between two probe runs).
- The Java heap's address range and size; the EL71's clock under Java; the display path of a
  MIDlet's frame.
