# SGOLD startup on the S66

Evidence from the owner's 32 MiB Cingular S66 dump dated 2026-08-30 on the
`siemens-s66` profile of pmb887x-emu, 2026-12-13. Stock launch, no SIM, normal
data cable, trace time on. Two runs used `--trace-io SCU,EBU,GPIO,CGU,USART0`
and `--trace-io GPIO,STM,DMAC`. Addresses below are hexadecimal. The emulator
models the bus and timers but cannot qualify physical SDRAM timing.

1. A hardware breakpoint at A0080000 stopped with SP 00081EFC and CPSR A00001D3
   (ARM SVC, IRQ/FIQ masked). The first stock bus write at A009001C had LR
   A0000090. SCU_CHIPID at F4400060 read 1A05, CS0 F0000080 held A0000011 and
   CS1 F0000088 was disabled. The S66 BSP inherits the R65's PMB8875 revision 5,
   8 MiB CS1 and one Intel 0089:880D on CS0. The preserved bootcore has BC65
   at A0000870, version 0200 followed by LS at A0000200, and S66 followed by
   NUL at A0000210. The S75 and S68 retain D84's detection.
2. The strap reads at A100A320 and A100A2AC used GPIO 68,67,66,69,70 for mobile
   types 1–5 and 71,72,73 for RF, band and external step-up, respectively.
   Only 67,66 and 72 were high (bits 1,2 and 6, packed in that order). The
   registers run from F4300128 to F4300144. The S66 BSP labels that pattern
   hardware ID 333. The diagnostic checks the exact pattern, model, chip, NOR
   and bootcore. It does not extrapolate a hardware ID formula.
3. Common to both generated BSP register headers are the SCU watchdog registers,
   GPIO62, STM, the early EBU chip select registers, USART0 and pins 11/12.
   A08385E4 and A08385FC unlock and modify F4400024 around A0838554 writing
   8 to F4400028. A175C008 sets F4B00000 to 001A1A14 (1 MHz). A140C50C and
   A140C518 write 0D00 then 0F00 to F4300118. A140C558 toggles it after
   2.201, 4.402 and 6.604 seconds. See [watchdog.md](watchdog.md).
4. Clock setup uses CGU_OSC F45000A0 at A082DC4C/A082DC5C/A082D99C/A082D9B0
   (01070000, 00030000, 00030001, 00030101). CGU_CON2 F45000AC at A082DF44,
   A082DB18 and A082DAF4 passes through 20000000, 20000002 and 20000102.
   CGU_CON1 F45000A8 at A082DB9C and A082DB34 goes through 00200000,
   00200002, 00220002. CON2 then goes through 2000C102, 2000C122, 2000E122
   (A082DB18/A082DF44). The diagnostic stops there, before stock enables
   further peripherals. AHB is on the 104 MHz PLL, FPI1 on PLL/2, FPI2 on
   the oscillator. The stock DMA controller is still idle here. A1130954
   first enables DMAC_CONFIG at F3000030 around 0.65 s.
5. SDRAM: the stock sets CS1 up twice, with a size probe in between, and
   picks the second setup by the probe's result. Corrected 2026-12-17 from
   the Ghidra project S66 (`s66.bin`; the names below are saved there). The
   emulator trace above showed only the probe's "16 MiB" branch; the first
   FW89 flash build copied that trace and failed on the owner's S66.
   1. The startup routine at A0837DE4 copies flash A00948E4–A0095347 to SRAM
      00087000–00087A63 (A0837DF4–A0837E0C), then calls
      `ebu_init_probe_sdram` (A082C37C) from A0837E34 and
      `ebu_init_final_call` (A082C53C) from A0837E40, which calls
      `ebu_init_final` (A0831DB0). The SRAM helpers below are named at
      their flash source (SRAM address − 00087000 + A00948E4).
   2. Both passes go through `ebu_configure_chip_selects` (A082C740), which
      looks up the CS descriptor's type byte in a 12-entry driver table at
      A0838F14 (`ebu_find_device_driver`, A082C56C). SDRAM types 80, 81 and
      82 use kind 3, `ebu_configure_sdram` (A08322E4), with operation tables
      at A0839B24, A0839B34 and A0839B2C: a geometry function and a
      timing-set function each.
   3. The provisional pass (A082C37C, mode 2) takes CS1's descriptor from
      A0838F94: type 82, base A8000000, 24 address bits (16 MiB).
   4. The geometry functions store a fixed answer, no measurement:
      `sdram_type80_geometry` (A083205C) and `sdram_type82_geometry`
      (A0832120) give SDRMCON geometry 00D02000 (AWIDTH 2, PAGEM 2, BANKM 3,
      literals A083208C and A083214C); `sdram_type81_geometry` (A0832208)
      gives 00881000 (AWIDTH 1, PAGEM 1, BANKM 2, literal A0832238). All give
      SDRMOD burst 3 (8 words); type 80 also sets SDRMOD bit 31.
   5. The timing sets of types 81 and 82 for mode 2 are the same
      (`sdram_type81_timing_mode2` A0832178, `sdram_type82_timing_mode2`
      A0832090): SDRMCON timing 20050070 (CRAS 0, CRFSH 7, CRSC 0, CRP 0,
      CRCD 0, CRC 5, bit 29), SDRMOD CAS 2 (20), BUSCON bits 00300000,
      SDRMREF 19, EBU_CON bits 24–26 = 5. The type 80 sets differ
      (A0831FB4). Both passes use mode 2: the final pass's mode is the low
      byte of the word at A083A9E8.
   6. `ebu_set_sdrmod_sdrmcon` (A082D6E8) writes SDRMOD = (geometry burst
      & 801F0007) | (timing & 70), waits for SDRSTAT bit 1 to clear, then
      SDRMCON = (timing & F007CFFF) | (geometry & 01F83000), under the
      write mask F1FFFFFF (literals A082D78C–A082D7A0). Type 82 thus gives
      20D52070 and type 81 208D1070.
   7. `ebu_set_addrsel` (A082D61C) writes CS1 and CS5 = base | ((1B − address
      bits) << 4), keeping each one's enable bit: 24 bits give A8000030,
      23 bits A8000040 (CS1 enabled: A8000041).
   8. `ebu_set_sdrmref_sram_src` (A0095280, SRAM 0008799C) writes only
      SDRMREF bits 0–8 (mask 1FF at A0094A00), hence 0A19 in the emulator,
      whose SDRMREF reads back the self-refresh status bits 9 and 11.
      `ebu_set_con_sdram_sram_src` (A0094A08, SRAM 00087124) writes EBU_CON
      bits 24–26. `ebu_sdram_timing_set_sram_src` (A00950C8, SRAM 000877E4)
      selects the timing set by mode.
   9. The probe, `ebu_sdram_size_probe` (A082C344, called from A082C3EC
      after the provisional pass): halfword 5555 to the CS1 base A8000000,
      halfword CAFE to base + 200, then one read of the base. The flag byte
      at SRAM 00081490 is set to 1 when it reads 5555 and to 0 otherwise.
      It writes only these two halfwords, with no retry and no wider scan.
   10. `ebu_sdram_type_from_probe` (A082C608, called from A0831DB0) turns the
       flag into CS1's final descriptor: 1 gives type 82 with 24 address bits
       (16 MiB), 0 gives type 81 with 23 address bits (8 MiB).
   11. On the owner's S66 the part has fewer column bits than AWIDTH 2: with
       20D52070 the word read at A8000000 is the one written at A8000200
       (diagnostic of 2026-12-17). The probe therefore reads CAFE, and the
       stock ends with type 81: SDRMCON 208D1070, SDRMOD 23, SDRMREF 19 (low
       bits), ADDRSEL1 A8000041. A FW89 build with SDRMCON 208D1070 on both
       controllers copied .sdram_text with 0 words different and booted fully
       on that phone (2026-12-17). In pmb887x-emu, whose SDRAM never folds an
       address, the probe reads 5555 and the stock keeps type 82, which is
       what the 2026-12-13 trace recorded
       ([emu gap](../emu-gaps/2026-12-17-sdram-geometry-never-aliases.md)).
   12. As traced: the provisional pass uses controller 0 (BUSCON1 30720200,
       AGEN 3) and the final one controller 1 (BUSCON1 40720200, AGEN 4);
       controller 0 keeps the provisional values. Each pass writes EBU_CON
       05000000, CS1/CS5 disabled, BUSCON1/5 30000000 then 30420200 (CS5)
       and 30720200 (CS1), BUSAP1 0, CS1 enabled, SDRMOD, SDRMCON, the bus
       settings and SDRMCON again, SDRMOD again, EBU_CON 05000000 and
       SDRMREF. Stock PCs A082D3CC, A082D664, A082D688, 00087020, 00087148.
   13. FW89's flash boot (`hal_sgold_start`, hal/src/boot/ebu.c) does the
       same: the type 82 pass on controller 0, the probe's two writes and
       read, then the probe's type on controller 1. Its timing fields
       (20050070, SDRMOD 23, SDRMREF 19) are the stock's mode-2 values, so a
       slow start does not come from them. The cable (RAM) boot keeps the bsp
       preloader's own setup (fact 6), which uses the slowest timing fields.
   The stock alias sequence F00000E0/F0000120/F00000A0 = 80520637/FFFFFFFF/
   A0000011 then F0000080 = A0000010 at 00087148 and 00087020 matches the
   existing SRAM probe in [nor-flash.md](nor-flash.md). It is only the
   probe's window: the stock then puts CS0 into burst mode (fact 9), which
   the FW89 flash boot did not do before 2026-12-17.
6. Cable boot uses the pinned BSP preloader (`loaders/preloader/src/sdram.c`,
   SDRAM_BASE, SDRAM_CS, sdram_get_addrsel and sdram_init). It measures CS1
   at B0000000 and configures controller 0. The window mask is 27 minus
   the number of address bits. A 23-bit window at A8000000 uses F0000088 =
   A8000041. The bare cable diagnostic retains that preloader's timing and
   clock. It neither reprograms SDRAM nor reads the 16 MiB card page list.

## S66 NuttX diagnostic sources

7. The pinned BSP's generated `pmb8875_regs.h` assigns 128 VIC slots, including
   the no-source slot 0. VIC at F2800000 has FIQ/IRQ ACK at +10/+14, CURRENT
   at +18/+1C and source controls from +30 at four-byte intervals. The priority
   occupies bits 3:0 and bit 8 selects FIQ, as on PMB8876. The external source
   test in the BSP's `unit/vic/test.c` uses SCU_EXTI0_SRC (F44000B8), VIC
   source 48. USART0 at F1000000 has TBUF source 5 and RX source 6.
8. The BSP's `unit/gptu/interrupts.c` and the PMB8875 header use GPTU0 at
   F4900000. T2CON is +18, T012RUN +60, SRSEL +DC and SRC6 +F8. Source
   6 is VIC 93. These registers, the T2A overflow selection and the
   reload setting agree with [timers.md](timers.md). The crystal is
   26 MHz. The NSH diagnostic measures GPTU0 against STM after the cable
   preloader, without a PLL change. The ARM926EJ-S CP15 wait-for-interrupt
   instruction (c7,c0,4) leaves the clocks and EBU untouched.

## S66 NOR burst and the CPU speed, 2026-12-17

9. **The stock S66 reads its NOR in synchronous burst mode.** Ghidra project S66
   (`s66.bin`, names saved there) and an emulator trace of the stock
   (`tools/emu/emu.py start … --device siemens-s66 --trace-io EBU --trace 'FLASH*'
   --trace-time`, 2026-12-17, LRs and SRAM PCs below).
   1. `ebu_init_final` (A0831DB0) builds CS0's descriptor from the probed die:
      `ebu_flash_type_from_id` (A082C59C) looks the die's index in the stock's
      ID table up in the pairs at A0838F00 (type, index): 10/2, 11/3, 12/5,
      14/6, 13/7, 15/8, 30/9, 31/A, 33/B, 32/C. 0089:880D, the owner's die
      and the emulator's, is index 7, type 13: base A0000000, 25 address bits.
   2. `ebu_configure_chip_selects` (A082C740) dispatches on the driver table
      at A0838F14 (type, kind, ops): types 10, 12, 13, 14, 30, 31 are kind 1,
      `ebu_configure_burst_flash` (A08318CC); 02, 03, 15 kind 2
      (A11E8B58, asynchronous only); 80–82 the SDRAM of fact 5. Types 12, 13
      and 14 share the ops at A0839B14: A0831C40 (no function defined in
      Ghidra) and `flash_intel_timing_set` (A0831BF4), which picks
      `flash_intel_timing_mode1` (A0831C64) or `flash_intel_timing_mode2`
      (A0831C8C) by the clock mode, 2 here as for the SDRAM.
   3. The values are literals at A0831CBC–A0831CCF: 00400E00 (the burst
      BUSCON bits; A0831C48 derives 00400600 for the asynchronous ones),
      000020CF (the flash's read configuration register), 42510800 (mode 1
      BUSAP), 89321220 (mode 2 burst BUSAP), 89725220 (mode 2 asynchronous
      BUSAP). Mode 2 adds BFCON bits 4200 and 0940 to the fetch length 3.
   4. Written, in this order (0.120207–0.120220 s, LRs A0831888–A08319F8 in
      `ebu_configure_burst_flash`, stores at SRAM 00087020, 00087088,
      00087148): CS0 asynchronous with CS0 serving (BUSCON0 00520600, BUSAP0
      89725220, ADDRSEL0 A0000021, ADDRSEL4 A0000020); then CS4 the same
      timing and serving (BUSCON4 00520600, BUSAP4 89725220, ADDRSEL4
      A0000021, ADDRSEL0 A0000020); BUSCON0 80520600, A0520600, A0520E00;
      BFCON 00000003; BUSCON0 A2520E00 (burst flash 0, synchronous WAIT,
      write protected); BUSAP0 89321220; BUSCON4 00520600, BUSAP4 89725220;
      BFCON 00004203 then 00004B43 (fetch 8, external clock LMB/2, BFCMSEL,
      EBSE0, FDBKEN, latency 4; unlike the S75's 4F43, address wrapping
      stays enabled); a CFI query and the read configuration register 20CF
      (0x60, 0x03) through CS4; ADDRSEL0 A0000021 (enabled); BUSCON4
      80520600. CS4 stays enabled as the asynchronous, write-protected alias.
      This happens between the two SDRAM passes, before the final one.
   5. FW89's flash boot (`hal_sgold_start`) left every NOR read on CS4 with
      the probe's timing, BUSCON4 80520637 and BUSAP4 FFFFFFFF (each phase
      field at its maximum: ADDRC 3, AHOLDC 3, CMDDELAY 7, WAITRDC 7,
      DATAC 3, RDRECOVC 7), CS0 disabled, no BFCON write. Every I- and
      D-cache line fill from the code at A0840000 took 16 such 16-bit
      reads. The emulator trace of commit 232fa55d shows this state for the
      whole run.
   6. The rest matched the stock: CGU_CON1/CON2 00220002/2000E122 (CPU
      divider off, CPU = AHB = 104 MHz), SDRAM as fact 5, SCU_EBUCLC1/2
      untouched (the stock doesn't touch them either), the code cached
      (.text A0840000–A0CC8546 inside the A0800000 6 MiB cached section).
      The banner's `cpu=` is `hal_clock_cpu_hz()`, decoded from those
      registers, not measured.
   7. Since 2026-12-17 the flash boot does sub-fact 4, without the CFI
      query (as `hal_boot_ebu` on the SGOLD2), for a single
      0089:880D 32 MiB die (command set 0001) and nothing on CS2 and CS3;
      every other die keeps the slow asynchronous alias (superseded the same
      day by fact 10: every die the stocks drive). After the banner it
      prints `cpu: <MHz> MHz measured (<MHz> configured), line fill flash
      <ns> ns, sdram <ns> ns`: an 18-cycle loop (subs, 14 movs, a taken
      branch) run 20,000 times from the I-cache, and one word per 32-byte
      line read over 64 KiB of the image and of the unused heap, each timed
      by the STM. In the emulator with `PMB887X_MEMORY_TIMING=1` both images
      print 103.9 MHz, flash 89 ns and SDRAM 87 ns: its memory cost doesn't
      depend on BUSCON, BUSAP or burst mode
      ([emu gap](../emu-gaps/2026-12-17-nor-wait-states-not-modelled.md)).
      On the owner's S66 (hardware, build 90564586: main with fw89-s66-light
      and fw89-s66-speed, 2026-12-17) it prints `cpu: 104.0 MHz measured
      (104 configured), line fill flash 726 ns, sdram 770 ns`: the core
      runs at 104 MHz, and a 32-byte line from the burst NOR now fills
      about as fast as one from SDRAM. The owner reports the UI feels
      snappier. No figure from the slow-alias image was taken on hardware.

## Every die the SGOLD stocks drive, 2026-12-17

10. **The stocks' NOR set-up per die, and FW89's copy of it.** Ghidra
    project S66 (`s66.bin`, read-only queries on a copy while another agent
    held the project; undefined SRAM routine sources disassembled with
    `tools/re/ghidra_facts.sh … code ADDR`, nothing saved) and
    `tools/re/sgold_ebu.py --check` over the 108 distinct SGOLD dumps of
    /workspace/fullflashes, fullflashes-untracked and es89.
    1. Before the driver table (S66 A0838F14) the (type, index) pairs of
       fact 9 sub-fact 1 map the ID table's index to a type; layout B stocks
       add 40/0D (00EC:22FC:0400). Driver kinds: 1 burst
       (`ebu_configure_burst_flash` A08318CC), 2 asynchronous (A11E8B58),
       3 SDRAM. Types 10 (8864), 12 (880C), 13 (880D), 14 (880F), 30
       (227E:2204), 31 (227E:2218), 32 (227E:2230, only in some stocks) and
       40 are kind 1; 15 (881C) kind 2; 11 (8866), 33, 22FD and 880B have no
       driver, and the stock stops (`ebu_configure_chip_selects` A082C740
       returns 10).
    2. Each kind 1 type's ops are a geometry function (S66 A0831D1C for 10,
       A0831C40 for 12/13/14, A0831B6C for 30, A0831A8C for 31) storing
       burst BUSCON bits, the fetch length, asynchronous BUSCON bits, a byte
       and the configuration value, and a timing function storing, per
       clock mode 1 or 2, burst BUSCON bits, burst BUSAP, BFCON bits, alias
       BUSCON bits, alias BUSAP, more BFCON bits. Kind 2 (881C, S66 ops
       A0CB8CF8): BUSCON bits 00400600 (A128678C), timing 0010206F and BUSAP
       42D84911 (A128677C). The startup passes the clock mode, 2 in every
       stock of an FW89 board (S66 A0837E38: the low byte of A083A9E8).
    3. Mode 2 values, the same in every stock that has the die (fetch 3,
       burst bits 00400E00, alias bits 00400600, BFCON bits 4200 and 940,
       alias BUSCON bits 00100000 unless noted):
       8864 fetch 0, RCR 21C7, BUSAP 89321220, alias 89725220;
       880C/880D/880F RCR 20CF, 89321220, 89725220;
       2218 AMD 63000, 89321220, 89725220;
       2204 AMD 32000, burst bits 01100000, BUSAP 80928911, BFCON bits 4000,
       alias bits and BUSAP 0;
       2230 AMD 17C0 (layout A) or 1FC0 (layout B v22-v25; older layout B
       stocks such as CX75v13 write 17C0), 81B21220, 89725220;
       22FC:0400 AMD 61000, C7221222, 89795222 (older layout B stocks: 17C0,
       D7221222).
    4. The composition (field masks of the SRAM routine sources): BUSCON
       timing bits through mask 0330E07F (A0094910, mask A009494C), geometry
       bits through 00C90E00 and DLOAD 20000 (A082D690 with A082D778/A082D77C),
       AGEN 2 for burst (A082D2B8), WRITE (bit 31) set at the end; BFCON fetch
       length through 43F (A082D6CC; the CS2 record's shift byte is 0 for
       flash, A082D534), timing bits through F200 (A009498C) and 9C0
       (A00951D4); BUSAP whole. The configuration write (A0094AA8) by the
       CFI command set: 1 or 3 Intel, 0x60 and 0x03 at the address carrying
       the value (A009500C); 2 AMD (A0094B9C): AA 55 90, F0, AA 55, then for
       227E:2230 D0, the value, F0, for any other C0 at halfword (value |
       555); any other command set stops the stock. Kind 2 (A11E8B58):
       BUSCON bits, DLOAD, timing, WRITE clear, BUSAP, alias off, enabled.
    5. Pairs (`ebu_init_final` A0831DB0): CS0 880D gets 32 MiB, 880F and
       2218 16 MiB. CS2 is mapped only for 880C after 880F and 2218 after
       2218 (A1000000, 16 MiB), 880C or 2218 after 880D (A2000000, 16 MiB),
       881C after 880D (A2000000, 32 MiB); any other second die is left
       unmapped. Both flash descriptors point at the constant 0 at A0838FB0,
       so the burst part runs for CS2 too.
    6. Since 2026-12-17 `hal_sgold_start` (hal/src/boot/ebu.c) writes this
       for the dies found, from `hal/src/boot/sgold_flash.h` (the table,
       checked against every stock by `tools/re/sgold_ebu.py --check`, and
       the composition, host test `hal.test_sgold_flash`): CS0 in burst
       when the stocks drive its die with kind 1, CS2 per sub-fact 5 after
       the second SDRAM pass, in the stocks' order; otherwise NOR stays on
       the slow alias, as the stocks stop there. A die the emulator lacks
       (880C, 880F, 8864, 2204, 2218, 22FC) is set up from the table alone.
    7. Emulator traces of FW89's shell image (pmb887x-emu 2f6ddc8e2e) match
       the stocks: S65v58 and S66 (880D) as fact 9 sub-fact 4; SK65v50
       (880D + 881C) also CS2 A2000021, BUSCON2 0052266F, BUSAP2 42D84911,
       CS6 off.
    8. Named in the S66 project: `ebu_configure_async_flash` A11E8B58,
       `flash_write_config` A0094AA8, `flash_amd_write_config` A0094B9C,
       `flash_intel_write_rcr` A009500C (SRAM routine sources),
       `ebu_set_burst_agen` A082D2B8, `ebu_set_geometry_bits` A082D690,
       `ebu_set_fetch_length` A082D6CC.

## S66 cable strap sampling, 2026-12-13

The owner's physical S66 BSP test printed MANID 1823 and CHIPID 1A05.
The e2eea5d0 bare test found Intel 0089:880D 32 MiB on CS0, BC65 0200 and straps 7
(hex). That last value indicates DATA high on 68, 67 and 66. It was
sampled without pin setup. It cannot identify the board as HWID 333.
The known 46 pattern requires 67, 66 and 72 high.

The Cingular S66 GPIO trace around 0.152314096–0.152358470 s shows stock
reading the eight pins in fact 2 at A100A044, setting ENAQ (bit 15) at
A100A04C and writing 0100 at A100A058. This selects input, manual control,
no pull. Initial C100/C300 values contained a pull-down. Stock configures
all eight before taking the first DATA sample at A100A320, 2.749 us after
the final 0100 write. It reads each pin a second time ~3.95 us later at
A100A2AC, then sets ENAQ at A100A2B4, leaving 8100/8300. The emulator's
externally supplied DATA bits did not change, so it cannot predict how
the physical pins settle. The cable diagnostic uses at least 4 us before
the first sample and between paired reads. Disagreement fails closed.
The original bootcore model, hardware ID, chip, NOR and bootcore checks
remain mandatory. Superseded 2026-12-16: every SGOLD build sets the pins up this way, and a
board matches on the stock's mobile type, not the exact pattern ([sgold-hwid.md](sgold-hwid.md)).

The S66 stock caller at A140C068 checks an override at A0080210 (FFFF
in this control). A140C0C0 configures the pins and A140C0CC–A140C108
packs DATA in the above order. The result at A8721C58 was 46 in stock
RAM. A140BFB8 uses bits 0–4. Mobile type 6 maps to base 323 and type 7
to 327 (A140C120/A140C124). Band bit 40 is separate. A140BF60–A140BF8C
requires type 6. The S66 BSP identifies the combined profile as 333.
The C65 BSP has 07, so accepting that value risks a model collision.

The physical retry at dd451c95 on the same S66 confirmed the distinction.
The initial sample was 07 and both configured samples were 46. The board
matched as HWID 333, CS2 and CS3 absent, with the same chip, CS0 and BC65
0200. Image checks a and b covered 22,452 bytes in six pages at 26 MHz
in 14,795 and 14,798 us, respectively. The cable memory test reported
7 whole MiB available to test from the 8 MiB board. See the
[physical log summary](../spikes/sgold-bare.md#revised-kit-and-physical-s66-observations).

## S66 password loader and transfer errors, 2026-12-17

These observations apply to the specific S66 Test.bin traced in the
emulator. Password boot reached the command loop on the recovered FW89
snapshot at 230400 baud. The dispatcher at 0x20d0–0x2118 recognizes
`A H I Q T R F C .` and ignored `W`. There is no `G` command either.
This prevents using that loader to launch the [UART probe](../uart-probe.md).

The receive loop for `F` at 0x21f4–0x2238 stores bytes starting at
0xa8000000 and accumulates their XOR in a register as they arrive.
The UART routine at 0x2564–0x2588 polls the receive flag, clears it
and reads USART0_RXB. It reports no framing or overrun details. If the
received trailer differs from the XOR, the loader sends `BB BB` and
returns to dispatch before erase or programming. Sieflasher displays
“Sent data CRC error” for this response. It is a one-byte XOR check
on the incoming transfer, independent of a later flash readback.

In an emulator-only fault injection on a disposable 32 MiB copy, one
bit at byte offset 404 of the 128 KiB startup payload was changed after
computing the trailer (0x9a). The loader rejected the transfer and
remained responsive. The startup sector and full flash both matched
their initial bytes. Reading 128 KiB at 0xa8000000 through the loader
after rejection returned all zeros. The reason is unresolved, so that
read cannot identify a damaged byte. This test establishes the rejection
path. It cannot tell whether the physical failures involved payload
bytes, the trailer, or a timing problem. Never repeat the fault injection
on hardware.
