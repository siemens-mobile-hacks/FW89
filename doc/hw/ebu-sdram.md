# EBU: flash timings and SDRAM

## Summary

At the jump only CS0 (flash) is mapped, with the bootcore's slow asynchronous timings, and the
SDRAM controller is unconfigured ([boot-handover.md](boot-handover.md) facts 18–20). **FW89 sets
up SDRAM itself.**

The stock firmware does it in this order, after the EBU clock is at 104 MHz
([clocks.md](clocks.md)):
1. It moves code fetches from CS0 to an asynchronous alias of the same flash on CS4.
2. It initialises SDRAM on CS1: 16 MiB at 0xA8000000, 16 bit, CAS 3, burst 8.
3. It retimes CS0, then switches CS0 to synchronous burst mode, after programming the flash
   chip's read configuration register.
4. On the S75 it also maps the second flash chip on CS2. The timings below describe
   the Intel pair. For two Spansion dies see [S75 cold boot](s75-flash-boot.md).

Every EBU write that affects a chip select code may be fetched through runs from internal SRAM.
FW89 keeps that rule and runs all of it from SRAM.

Trace names are defined in [boot-handover.md](boot-handover.md#how-the-state-was-captured). Two
more runs were used here:
- **trace-ebuflash**: `--trace 'EBU,FLASH*' --trace-time`, both phones, 0.3 s.
- **gdb-post**: the handover script stopped at the first PM_WADOG write (el71 A04D1C44,
  s75 A01CBFAC), after the stock init. Output:
  [boot-handover.assets/dump-postinit-el71.txt](boot-handover.assets/dump-postinit-el71.txt),
  [boot-handover.assets/dump-postinit-s75.txt](boot-handover.assets/dump-postinit-s75.txt).
- **write list**: every EBU write (plus the SCU_EBUCLC1 handshake and STM_CLC) between the jump
  and the first PM_WADOG write, extracted from trace-el71. Each line gives the time, the
  register=value, the PC, and whether that PC is in NOR or SRAM:
  [boot-handover.assets/ebu-writes-el71.txt](boot-handover.assets/ebu-writes-el71.txt). The S75
  list is [boot-handover.assets/ebu-writes-s75.txt](boot-handover.assets/ebu-writes-s75.txt).
  Line numbers count data lines only.

Field names follow bsp `lib/gen/pmb8876_regs.h`.

## Facts: SDRAM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | SDRAM: CS1, SDRAM controller 0, ADDRSEL1 = 0xA8000031 (0xA8000000, 16 MiB), BUSCON1 = 0x30720200 (AGEN SDRAM0, 16-bit port, BCGEN DQM, DLOAD, AALIGN; WRITE (bit 31) clear), BUSAP1 = 0. | el71, s75 | gdb-post; write list lines 35–48 | verified |
| 2 | EBU_CON = 0x04000000 (SDCMSEL) while SDRAM is in use. The EBU clock handshake clears SDCMSEL ([clocks.md](clocks.md) fact 5); the SDRAM init sets it again, and the switch to the running clock ends with it clear (clocks.md fact 26). | el71, s75 | write list lines 3, 37, 55; Ghidra /es89/EL71 A054E58C–A054E594 | verified |
| 3 | SDRMOD0 = 0x00000033: burst length 8, CAS latency 3, burst type sequential, opmode 0. | el71, s75 | trace-el71 0.121199 s | verified |
| 4 | SDRMCON0 = 0x00D7A870: CRAS 0, CRFSH 7, CRSC 0, CRP 2, AWIDTH 2, CRCD 2, CRC 7, PAGEM 2 (page tag bits 26..10), BANKM 3 (bank tag bits 26..22), CRCE 0. | el71, s75 | trace-el71 0.121200 s; gdb-post | verified |
| 5 | After writing SDRMOD0, the stock polls SDRSTAT0 bit 1 (SDRM_BUSY) until it is clear before going on. The bsp's preloader does the same (`loaders/dwd-usb-preloader/src/sdram.c:36`). | el71 | Ghidra /es89/EL71 A0547D04–A0547D18 | from stock code |
| 6 | SDRMREF0 is written as 0x00000A19: REFRESHC 25, REFRESHR 0. Refresh comes every 25 × 64 = 1600 EBU clocks, which is 15.4 µs at 104 MHz, or 4096 rows in 63 ms. The value counts EBU clocks, so it is right only for the EBU clock it was chosen for. The bsp preloader uses 6 (384 clocks, 14.8 µs at 26 MHz). | el71, s75 | write list line 56; bsp `sdram.c:16,67`, `lib/gen/pmb8876_regs.h:420-428` | verified (value); periods computed |
| 6a | Bits 9 and 11 of that write (0xA00) are the self-refresh status flags SELFREXST and SELFRENST. The emulator always reads them as set (`qemu/hw/arm/pmb887x/ebu.c:182`), so the 0xA00 most likely comes from a read-modify-write. FW89 writes REFRESHC only (0x19). | el71, s75 | as above | inference |
| 7 | The stock writes the SDRAM sequence twice: once before and once after the flash retiming, with identical values. | el71, s75 | write list lines 35–56 and 118–139 | verified (emulated) |
| 8 | CS5 is set up as a second SDRAM view (ADDRSEL5 = 0xA8000030, BUSCON5 = 0x30420200) but never enabled during boot. | el71, s75 | gdb-post | verified |
| 9 | The stock waits for nothing between reset and the SDRAM mode-register write except the SDRSTAT busy poll. The SDRAM's power-up wait is covered by the time since reset (≥ 120 ms). | el71, s75 | trace-el71 | inference |
| 10 | The SDRAM size isn't probed by the stock firmware: 16 MiB is fixed by ADDRSEL1's mask. The bsp preloader probes AWIDTH and size instead (`sdram.c:59-93`). | el71, s75 | trace; bsp | from stock code |

The bootcore can probe two SDRAM geometries (EL71 FUN_a0002578, called only from
`cgu_initialize_early`, A0017744, on bootcore paths): SDRMCON0 0x208D1070 and 0x00891C70, SDRMOD0
0x23, test pattern 5555/CAFE. Some EL71 boards may therefore carry another SDRAM die (inference).

## Facts: flash timings

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | While retiming, the stock fetches code through **CS4**, an alias of the flash window. First CS4 gets the slowest async timing: BUSCON4 = 0x80520637, BUSAP4 = 0xFFFFFFFF. Then ADDRSEL4 is enabled and ADDRSEL0 disabled, then CS0 is reprogrammed, then the two swap back. The bsp uses 0xFFFFFFFF for "max delays" too (`loaders/flasher89/src/flash-ebu.c:10,19`). | el71, s75 | write list lines 26–34, 81–117 | verified |
| 12 | el71 CS0 intermediate async timing: BUSCON0 = 0x00522600 (async, 16 bit, CMULT 4, DLOAD, CTYPE 1), BUSAP0 = 0x44D15211 (ADDRC 1, CMDDELAY 2, WAITRDC 3, WAITWRC 2, BURSTC 1, DATAC 1, RDRECOVC 2, WRRECOVC 2, DTARDWR 1, DTACS 1). The bsp's async flash BUSCON is the same 0x00522600 (`flash-ebu.c:17-18`). | el71 | trace-el71 lines 87–90 | verified |
| 13 | s75 CS0 intermediate async timing: BUSCON0 = 0x00520600 (CMULT 1), BUSAP0 = 0x45F15222 (WAITRDC 7, WAITWRC 6, DTARDWR 2, DTACS 2, rest as el71). | s75 | trace-ebuflash (s75) | verified |
| 14 | Burst mode, both phones, in this order with CS0 disabled: BUSCON0 = 0x80522600 / 0x80520600 (el71 / s75); BUSCON0 AGEN = burst flash 0 (0xA052x600); CTYPE 3 (0xA052xE00); BFCON = 0x00000403; BUSCON0 = 0xA2520E00 (burst flash 0, WAIT synchronous, CMULT 1, 16 bit, DLOAD, write-protected); BUSAP0; BFCON twice; then the flash chip's **read configuration register** is programmed (command 0x60, then 0x03 at the RCR-coded address); then ADDRSEL0 is enabled. | el71, s75 | trace-ebuflash | verified |
| 15 | el71 final: BUSAP0 = 0x8CE11222 (ADDRC 2, CMDDELAY 6, WAITRDC 3, WAITWRC 4, BURSTC 1, RDRECOVC 2, WRRECOVC 2, DTARDWR 2, DTACS 2), BFCON = 0x00004D03 (FETBLEN0 8, DBA0, BFCMSEL, FDBKEN, DTALTNCY 4, external clock = EBU clock), flash RCR = **0x5003** (ST M58PR512LE). | el71 | gdb-post; trace-flash (`program read configuration register: 5003`) | verified |
| 16 | s75 final: BUSAP0 = 0x89221222 (CMDDELAY 4, WAITRDC 4, BURSTC 2, rest as el71), BFCON = 0x00004F43 (as el71 plus EBSE0, and **external clock = EBU/2**, 52 MHz), flash RCR = **0x20C3** (Intel 0x0089/0x880D). | s75 | gdb-post; trace-flash | verified |
| 17 | After init both CS0 (burst) and CS4 (async: el71 BUSCON4 = 0x80522600, BUSAP4 = 0x44D15211; s75 0x80520600 / 0x45F15222) stay enabled on the same window. Which one serves an access when both match is not established. In the emulator the lower chip-select number wins. | el71, s75 | gdb-post | verified (state); priority unknown |
| 18 | s75 second flash chip: ADDRSEL2 = 0xA2000021 (0xA2000000, 32 MiB), BUSCON2 = 0x00522601 (async, 16 bit, CMULT 4, MULTMAP 1, **writable**), BUSAP2 = 0x48D05211. It stays asynchronous (no burst). CS6 is its alias (ADDRSEL6 = 0xA2000020, slowest timing, disabled). The S75's CS0 window shrinks to 32 MiB (ADDRSEL0 = 0xA0000021). | s75 | gdb-post; trace-s75 | verified |
| 19 | Flash write protection: the stock sets BUSCON0 bit 31 (WRITE) on the burst window and clears it on the async alias only for the moment it writes (pairs of 0x00522600 → 0x80522600 writes at SRAM PC 0x8A134). Writes and flash commands therefore go through a window whose BUSCON WRITE bit is clear. | el71, s75 | trace-el71 lines 75–80, 95; [boot-handover.md](boot-handover.md) fact 18 | verified |
| 20 | The stock probes other chip selects for flash. On the EL71: CS2/CS6 at 0x90000000 and CS3/CSEMU at 0x80000000, with writes to +0xAAA: the CFI Query (0x98 at word 0x555), not an AMD command ([nor-flash.md](nor-flash.md) facts 22–24). Nothing answers, and the windows are disabled again. On the S75 the chip on CS2 answers through CS6 at 0x90000000 and is then mapped at 0xA2000000 (fact 18). | el71, s75 | trace (`write[2] undefined memory at 90000AAA [CS6]`); Ghidra `/es89/EL71` SRAM 0x8A680 | verified |
| 21 | CS3 ends up at 0xC0000000, 8 MiB, async (BUSCON3 = 0x00422670, BUSAP3 = 0x41F8FF00) on both phones. Which device sits there is not established; FW89 does not need it for boot. | el71, s75 | gdb-post | verified (state) |
| 21a | The RCR write (fact 14) is two 16-bit writes, 0x60 then 0x03, to the same address: `(window & 0xFFFE0001) \| (RCR << 1)`, i.e. the RCR value on address lines A1–A16. No read-array command (0xFF) follows. The emulator decodes the RCR the same way (`qemu/hw/block/cfi-flash/intel.c`, `cfi_intel_lock_command`). | el71 (s75 same trace) | Ghidra /es89/EL71: SRAM routine 0x8A938–0x8A964, copied from flash A12E079C (fact 22); trace-flash | from stock code; verified in emulator |

## Facts: what runs from SRAM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 22 | The stock copies 0x13C8 bytes from flash 0xA12DFE64 to SRAM 0x8A000 in `init_ram`, before any EBU change. | el71 | Ghidra /es89/EL71 A07FCAB8–A07FCAD0 (source A12DFE64, destination 0008A000..0008B3C8) | from stock code |
| 23 | Every write that enables or disables an ADDRSEL, writes BUSAP or BFCON, or writes SDRMOD/SDRMCON/SDRMREF comes from SRAM (PCs 0x8A0CC, 0x8A134, 0x8A298). Writes from NOR fall into three groups: the EBU clock handshake (A054E5xx, [clocks.md](clocks.md) fact 5); writes to chip selects that are disabled at the time; and rewrites of a register with the value it already holds (A0547xxx). | el71, s75 | write lists (PC column) | verified |
| 24 | The bsp runs its clock and EBU switches from SRAM too (`__SRAM` in `loaders/flasher89/src/clocks.c`) and puts SDRAM into self-refresh around any EBU clock change once SDRAM holds data (`clocks.c:21-59,114-142`). | — | bsp | verified (bsp, hardware) |

## Sequence

The stock order on both phones, after the clocks are at 104 MHz. Code runs from SRAM from step 2
on.

1. Clear CS1–CS6 and CSEMU: BUSCON = ADDRSEL = BUSAP = 0. These are not in use.
2. CS4 = slowest async alias of the flash window (BUSCON4 0x80520637, BUSAP4 0xFFFFFFFF).
   Enable CS4, disable CS0.
3. SDRAM:
   1. BUSCON1 = 0x30000000.
   2. EBU_CON = 0x04000000.
   3. ADDRSEL1 = 0xA8000030.
   4. BUSCON1 = 0x30720200, BUSAP1 = 0.
   5. ADDRSEL1 = 0xA8000031.
   6. SDRMOD0 = 0x33; wait until SDRSTAT0 bit 1 is clear.
   7. SDRMCON0 = 0x00D7A870.
   8. SDRMREF0 = 0x19 (the stock writes 0xA19, fact 6a).
4. Probe CS2/CS6 and CS3/CSEMU for more flash (EL71: none). On the S75, CS2 becomes the second
   chip in step 7.
5. CS0 async: BUSCON0 = 0x00522600 (el71) / 0x00520600 (s75), BUSAP0 as in facts 12–13.
   Enable CS0, disable CS4.
6. Give CS4 the same async timing, enable CS4, disable CS0. Program CS0 for burst (fact 14) and
   write the flash RCR (el71 0x5003, s75 0x20C3) through the async window. Enable CS0.
7. S75 only: map the second chip, CS2 = 0xA2000000, 32 MiB, async (fact 18).
8. Write the SDRAM block of step 3 again (same values).
9. CS3 = 0xC0000000 window (fact 21).

**For FW89:**
- The minimum to get working SDRAM is steps 2–3, from SRAM, after the EBU clock is final.
- Burst flash (steps 5–6) is a speed-up and can follow later. It needs the matching RCR write,
  or the flash and the EBU disagree about the read mode.
- On the S75, step 7 is needed before anything above 0xA2000000 is read.

### FW89's implementation

`hal/src/boot/ebu.c` writes steps 1–3 and 5–9 above with the recorded values, from SRAM, right
after the clock switch. It leaves out:
- intermediate values the stock builds field by field in a BUSCON while that chip select is
  disabled, and rewrites of a value a register already holds (fact 23);
- the stock's flash probe (step 4). FW89 runs its own read-only ID probe earlier, before the clock
  switch (`hal_boot_flash_probe_ids()`), and `hal_boot_ebu_select()` picks the timings from the dies
  found: the recorded values for the EL71's die and the S75's Intel pair, others for other dies
  ([flash-chips.md](flash-chips.md) fact 12). The EL71 therefore ends with CS2 and CS6
  cleared instead of the probe's disabled 0x90000000 windows; the slow alias timings the probe
  leaves in CS6 and CSEMU are written where the stock enables those aliases (steps 7 and 9).

It follows the stock order on the S75, where step 7 (CS2) comes after step 8 (the second SDRAM
block), and writes SDRMREF0 = 0x19 (fact 6a). In the emulator the register state at FW89's OS
entry equals gdb-post on the S75, and on the EL71 apart from the probe's CS2/CS6 leftovers:
[boot-handover.assets/fw89-postinit-el71.txt](boot-handover.assets/fw89-postinit-el71.txt),
[boot-handover.assets/fw89-postinit-s75.txt](boot-handover.assets/fw89-postinit-s75.txt) (gdb stop
at `fw89_os_start`; CGU differs only in CLK48M and the DMA clock, which FW89 keeps on,
[clocks.md](clocks.md)). SDRMREF0 reads back 0xA19 there after a write of 0x19, which supports
fact 6a. The emulator logs `program read configuration register: 5003` (el71) and `20C3` (s75).

**Deliberate deviation from fact 18:** FW89 sets BUSCON2's WRITE bit (fact 19) on
the Intel pair's asynchronous CS2, so BUSCON2 = 0x80522601 instead of the stock's writable
0x00522601 (and instead of the post-init dump above). The sequence is understood: every flash store
in FW89 goes through `hal_cfi_put()` (`hal/src/cfi/cfi_bus.c`), which clears WRITE on the window
it writes through (CS2 here, CS6 when CS2 is in burst) for that one store, as the stock does for
CS0 (fact 19) and as it does for CS6 on the Spansion pair
([s75-flash-boot.md](s75-flash-boot.md)); `read_id()` lifts it itself for the ID probe. A stray
store into the second die then goes nowhere, as one into the first die already did. The other
second-die profiles were protected already: the burst ones (880D pair, Spansion pair) end with
CS2 in burst (0xA2520E00) and CS6 at `async_buscon | WP`, and the slow asynchronous one uses
0x80520637. The RAM-boot path set `| WP` on CS2 from the start. pmb887x-emu discards stores
into a window whose BUSCON has WRITE set (`qemu/hw/arm/pmb887x/ebu.c`, `discard_writes`), so the
S75 emulator runs (default flash: the Intel pair) test this path; the owner's S75 has the Spansion
pair and never takes it.

## Compared with the bsp

| Point | Stock | bsp |
|---|---|---|
| SDRAM order | BUSCON1, ADDRSEL1, SDRMOD, poll busy, SDRMCON, SDRMREF | `dwd-usb-preloader/src/sdram.c`: BUSCON1, SDRMREF, ADDRSEL1, SDRMCON, SDRMOD, poll busy (lines 61–67, 32–37) |
| SDRMCON timings | tuned (0x00D7A870) | all timing fields at maximum, then AWIDTH/size probed (lines 18–25, 69–93) |
| SDRAM window | 0xA8000000, 16 MiB | 0xB0000000, size probed |
| Flash | async, then burst with RCR | async only: BUSCON 0x00522600, BUSAP 0xFFFFFFFF (`flasher89/src/flash-ebu.c:14-20`) |

## Emulator limits

The emulator maps SDRAM as soon as ADDRSEL1 is enabled. It ignores SDRMCON, SDRMOD and SDRMREF,
never reports SDRSTAT busy, and has no flash burst or wait-state timing. A wrong SDRAM init
therefore still passes in the emulator. Written up in
[../emu-gaps/2026-12-06-ebu-sdram-timing-not-modelled.md](../emu-gaps/2026-12-06-ebu-sdram-timing-not-modelled.md).

## Open questions

- Which of two enabled chip selects with the same window wins (fact 17).
- The bit meaning of the flash RCR values 0x5003 and 0x20C3 against the M58PR512LE and Intel
  datasheets (not in the repo). FW89 can use the values as they are.
- Why the stock writes the SDRAM block twice.
