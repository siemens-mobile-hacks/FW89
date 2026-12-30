# Memory card: MMCI, SD protocol, card detect

The memory card on the EL71, E71 and S75: the controller, the stock's register values and FW89's
sequence. The S66's card sits behind another controller ([sgold-s66-card.md](sgold-s66-card.md)).

## Summary

The card sits on the SGOLD2's MMCI, an ARM PL180 (MultiMedia Card Interface) behind an Infineon
clock-control register. Both phones wire only CMD, DAT0 and CLK to the socket, so the bus is
1-bit. Card power is an LP3985 regulator switched by `MMC_VCC_EN` (GPIO 58); card detect is
`MMC_CD` (GPIO 77), whose alternate input function is CAPCOM0 capture channel CC1, which gives an
interrupt on either edge.

The stock firmware of both phones clocks the MMCI from PLL phase 4 (96 MHz) divided by 4 in
`MMCI_CLC`: MCLK = 24 MHz. It identifies the card at 200 kHz (after the power-up clocks at
100 kHz), runs transfers at MCLK/2 = 12 MHz, moves every block by DMA and uses single-block
commands only. It initialises cards as SD 1.x (no CMD8), so it only knows standard-capacity
cards, and asks for the 2.8–3.0 V window (OCR 0x00030000), which matches the 2.9 V regulator.
A card that doesn't answer CMD55 is taken as MMC (RS-MMC, MMCmobile) and identified with CMD1
and RCA 1, at the same clocks and on the same 1-bit bus, in byte mode only (facts 21–27).
FW89 adds CMD8 and SDHC, a checked 24 MHz clock for SD, MMC sector mode (EXT_CSD), multiple-block
transfers and detection of insertion and removal on both phones ([D25, D32](../decisions.md)).

During [USB attachment](usb.md) the S75 keeps phase 4 at 96 MHz and
MCLK at 24 MHz. Only the USB branch is divided by two. On other
SGOLD2 phones FW89 switches phase 4 to 48 MHz under
the card lock, with the card clock stopped. RMC stays at 4, giving
12 MHz MCLK. The driver recalculates the divider for the requested
rate and restores 24 MHz MCLK on detach. A card inserted during USB
keeps its tested rate. On S75 and EL71 in the emulator the MMCI timer
test measured 100 ms for 20,000 cycles at 200 kHz before, during and
after the switch.

Code: `hal/src/mmci/mmci.c` (`hal/include/hal/mmci.h`), `platform/sd/` (SD protocol, probe,
detect events; `platform/include/platform/sd.h`), `os/nuttx/boards/pmb887x/src/fw89_card.c`
(block driver `/dev/mmcsd0`), `services/storaged/` (mounts `/card`). Tests:
`test/hal/suites/mmci.c` (HAL), `test/host/hal/fake/test_mmci_clock.c` (phase-4 startup),
`test/host/platform/test_sd.c` (register parsing),
`test/host/platform/test_sd_card.c` (the SD and MMC protocol against a scripted card,
`fake_card.c`), `test/emu/card_test.py` (acceptance; steps `mmc` and `mmchc` use
QEMU's eMMC model),
`test/emu/ramboot_test.py --card mmc` (an MMC card in a RAM boot).

Unless stated otherwise, "stock trace" means a stock boot of EL71v45 or S75v40lg1 with a card
(`emu.py start --sdcard DIR --trace-io MCI,MMCI,CGU,GPIO,DMAC,SCU,CAPCOM0 --trace-time`, ONLINE
start, 40 s). "Stock MMC trace" is the same with an MMC card: no `--sdcard`, and QEMU's eMMC
model on the MCI's card bus (`-- -drive if=none,id=mmc0,format=raw,file=IMG -device
emmc,drive=mmc0,bus=CARD`, a 128 MiB FAT32 image from `test/fixtures/card/gen.py`), `--trace-io
MCI,MMCI`. Times are emulated seconds; the traces are not committed.

The Ghidra program `/es89/EL71` carries a community SDHC patch: at 0xA04DEC64 the identification
routine branches to 0xA13D2ED0 (CMD8, ACMD41 with HCS). The stock EL71v45 has `mov r0, r4` there
(fullflash offset 0x4DEC64). Facts here come from the unpatched bytes and the stock traces.

## Facts

### Clocks and controller set-up

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | MMCI clock on: CGU_OSC \|= PHASE4_POWER_UP \| PHASE4_BYPASS_N (0x00030101 → 0x00031111), CGU_CON3 MMCI_CLKSEL = PHASE4, MMCI_CLKDIV = DIV1 (0x10000302 → 0x10000202 with the DMA clock off, 0x00000202 with it on). See fact 29 for the wait before selecting phase 4. Clock off: CGU_CON3 MMCI_CLKSEL = DISABLE (0x300) and the two CGU_OSC bits cleared. The stock switches it on and off around every card operation (a clock client "MMCI", 0x1000C, levels 6 and 0). | el71, s75 | stock trace el71 0.963436 s (PC A054EB60, A054E97C), 2.028252 s; Ghidra `/es89/EL71` MMCI_Init A04E16C8, MMCI_Periph_Enable A04E1A64 | verified (emulator) |
| 2 | PLL phase 4 is 96 MHz (CGU_CON0 PHASE4 K1=2 K2=1, [clocks.md](clocks.md) fact 3). | el71, s75 | clocks.md | verified |
| 3 | MMCI_CLC (0xF7300000) = 0x400: RMC 4. With RMC 4 the MMCI divides its source by 4 (bsp's measured table: RMC 4 → /4, 5 → /5, every other value → /8), so MCLK = 96 / 4 = 24 MHz. | el71, s75 | stock trace el71 0.963438 s PC A04E1968, s75 0.916724 s PC A01D7DC8; bsp `unit/mmci/clock.c` `test_mmci_clc_divider` | verified (emulator, HAL suite `mmci` measures MCLK) |
| 4 | MCI_CLOCK after init = 0x277: CLKDIV 0x77, PWRSAVE, clock disabled. The card clock is MCLK / (2 × (CLKDIV + 1)). ENABLE (bit 8) is set only while the module is in use. | el71, s75 | stock trace PC A04E1974 (el71), A01D7DD4 (s75) | verified (emulator) |
| 5 | The stock's speed table (A080AA34, 18 pairs) maps a CSD TRAN_SPEED code to CLKDIV: 0x08 (100 kHz) → 0x77, 0x28 (200 kHz) → 0x3B, 0x48 (400 kHz) → 0x1D, 0x09 (1 MHz) → 0x0B, 0x29 (2 MHz) → 0x05, 0x69 (6 MHz) → 0x01, 0x12 (12 MHz: unit 10 Mbit/s × 1.2) → 0x00. Every pair gives MCLK = 24 MHz. The same 18 codes, in rising order, are the host's speed list (A080AA22). The S75 has identical tables. | el71, s75 | Ghidra `/es89/EL71` A080AA22, A080AA34, FUN_a04e1118; S75v40lg1 A03F44CA, A03F44DC | from stock code |
| 6 | Clocks in use: 100 kHz (0x77) for the power-up clocks, 200 kHz (0x3B) for identification, 12 MHz (0x00) for data after CMD7. PWRSAVE stays set except during the power-up clocks. BYPASS is never used. | el71, s75 | stock trace el71 2.028565–2.039139 s (PC A04E1E10, A04E2234) | verified (emulator) |
| 7 | MCI_DATATIMER is always 5000 ms worth of card clocks: 0x7A120 at 100 kHz, 0xF4240 at 200 kHz, 0x3938700 at 12 MHz. | el71, s75 | stock trace PC A04E13B0; Ghidra MMCI_SetDataTimeout called with 5000 (A04E1294) | verified (emulator) |
| 8 | Interrupts: MCI_INTR0 is VIC 148 (stock irq_handler_MCI_0x94, A04E13DC); MCI_INTR1 is VIC 149. Before each command the stock sets MCI_MASK0 to CMDSENT (no response) or CMDCRCFAIL \| CMDTIMEOUT \| CMDRESPEND, and clears it in the handler. MCI_CLEAR = 0x7FF before each command. | el71, s75 | stock trace PC A04E2684, A04E13E4; bsp `unit/mmci/interrupts.c` | verified (emulator) |

### Pins and power

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 9 | At 0.13 s the stock parks MMCI_CMD (104), MMCI_DAT0 (105), MMCI_CLK (106), MMCI_DAT2 (40), MMCI_DAT3 (41) and MMC_VCC_EN (58) as GPIO outputs, low (0x0500), and MMC_CD (77) as a GPIO input with ENAQ (0x8100). MMCI_DAT1 (39) is parked the same way on the S75; on the EL71 it is the slider input. | el71, s75 | stock trace el71 0.136165 s PC A04D1774, s75 0.133201 s PC A01CBADC | verified (emulator) |
| 10 | Power-on order: CMD, DAT0, CLK → 0x0011 (input and output ALT0, no pull); MMC_VCC_EN → high (0x0700); MCI_POWER = POWER_UP (2); after 0.3–4.6 ms MCI_POWER = POWER_ON (3); MCI_CLOCK = ENABLE with CLKDIV 0x77 and **without** PWRSAVE for 4.6 ms (≈ 460 card clocks), then PWRSAVE again. | el71, s75 | stock trace el71 2.028255–2.033181 s, s75 1.444083–1.453290 s | verified (emulator) |
| 11 | Power-off order: CMD and DAT0 → GPIO output low, MMC_VCC_EN low, MCI_POWER = 0, then (3 ms later) CLK → GPIO output low. The stock EL71 power-cycles the card once after its first identification (CMD7 deselect, CMD0, power off, on, identify again); the S75 does the same with an MMC card. | el71, s75 | stock trace el71 2.039368–2.042747 s (PC A04D1B5C, A04D1B98, A04E1C9C); stock MMC trace s75 1.459133–1.802817 s | verified (emulator) |
| 12 | The bsp's validated SD test enables pull-ups on CMD and DAT0 ("without these pull-ups block reads fail with DATACRCFAIL on the phone"); the stock firmware sets no pull on either phone. On the EL71 the IP4051 filter pulls CMD and DAT0 up to MMC_VCC ([board-el71.md](board-el71.md) fact 17); the S75 has only 0R resistors ([board-s75.md](board-s75.md) fact 9). FW89 follows the stock (no pull). | el71, s75 | bsp `unit/mmci/sdcard.c` `sd_power_on`; stock traces | from stock code; **open** on S75 hardware |
| 13 | Card detect, EL71: high with a powered card, low without a card or with the card unpowered (schematic, [board-el71.md](board-el71.md) facts 20–21). S75: low with a card, whatever the card's power ([board-s75.md](board-s75.md) fact 13). The polarity is in the board overlay, `[card]` (boardgen: `FW89_BOARD_CARD_CD_ACTIVE_HIGH`, `FW89_BOARD_CARD_CD_NEEDS_POWER`). | el71, s75 | schematics | schematic |
| 14 | MMC_CD's input function ALT3 is CAPCOM0 CC1 (the bsp's `pmb8876.cfg`: FCDP_RB ALT3_IS=CAPCOM0:CC1); it has no SCU external-interrupt function. The stock S75 sets pin 77 to 0x0004 (input ALT3), CAPCOM0_CCM0 MOD1 = both edges (0x30), CC1_SRC CLRR then SRE; VIC source CAPCOM0_CC1 is 75. CAPCOM0_CLC is RMC 1, enabled (0x100), set earlier by other stock code. The stock EL71 never does this: its card-detect set-up runs only for other board types, so pin 77 stays a plain input that nothing reads. | s75 (stock); el71, s75 (pin function) | stock trace s75 0.916706 s PC A01CBBEC, 0.916712 s PC A0231034, 0.916729 s PC A023105C; Ghidra `/es89/EL71` FUN_a04e16c8 (the conditional EXTI/irq set-up); bsp `lib/data/pmb8876.cfg:203` | verified (emulator) |

### Commands and data

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | Stock identification: CMD0; CMD55 + ACMD41 with argument 0 (reads the OCR: 0x00FFFF00 in the emulator, CMDCRCFAIL because R3 has no CRC); CMD55 + ACMD41 with 0x00030000 until bit 31; CMD2; CMD3 (RCA in bits 31:16); CMD9 with the RCA; CMD13; CMD7 select; CMD16 = 512 before reads. No CMD8: SD 2.0 cards answer as 1.x and SDHC cards can't be used. | el71, s75 | stock trace el71 2.033219–2.039216 s | verified (emulator) |
| 16 | R3 (ACMD41) and R2 (CMD2, CMD9) responses end with CMDCRCFAIL resp. RESPCMD 0x3F; the PL180 checks no CRC for R3. | el71, s75 | stock trace; bsp `unit/mmci/sdcard.c` | verified (emulator) |
| 17 | Single-block read: DMA channel set up first (source MCI_FIFO 0xF7301080, not incremented; 32-bit; source burst 8, destination burst 1; 128 words; flow control PER2MEM by the peripheral; SCU_DMARS bit 6 set for request 6), then MCI_DATALENGTH = 512, MCI_DATACTRL = 0x9B (ENABLE, READ, DMA, block size 2^9), then CMD17. After the block: MCI_DATACTRL = 0, SCU_DMARS bit 6 cleared. | el71, s75 | stock trace el71 2.057708–2.058141 s (PC A04D1020–A04D1040, A04E25B0, A04E263C, A04E27E0, A0547218) | verified (emulator) |
| 18 | Single-block write: SCU_DMARS bit 13 set (request 13), DMA memory → MCI_FIFO (32-bit, source burst 1, destination burst 8, source incremented, MEM2PER by the peripheral), MCI_DATALENGTH = 512, MCI_DATACTRL = 0x98 (armed **without** ENABLE), CMD24; after its response MCI_DATACTRL = 0x99. The stock clears DATACTRL as soon as its DMA channel completes, before DATAEND (the emulator's `sync_on_datactrl` quirk models that the FIFO still drains); then it polls CMD13 until READY_FOR_DATA. | el71, s75 | stock trace el71 2.229414–2.229873 s (PC A0547218, A04D1020, A04E1450, A04E27E0); pmb887x-emu `qemu/hw/arm/pmb887x/mci.c` `mci_datactrl_write` | verified (emulator) |
| 19 | The stock uses DMA channel 1 for card transfers, the channel it also uses for the display. FW89 gives the card channel 0 (the display keeps channel 1, [display.md](display.md)). | el71, s75 | stock trace | verified (emulator) |
| 20 | The bsp's DMA routing for the MCI: RX request 6 select 1 (AHB2 source), TX request 13 select 1 (AHB2 destination). MCI_DATALENGTH has 16 bits; a DMA channel moves at most 4095 transfers per descriptor. | el71, s75 | bsp `lib/gen/pmb8876_regs.h:264-269, 4751`; PL080 TRM | verified (bsp) |

### MMC and RS-MMC cards

The S75's socket takes RS-MMC cards ([board-s75.md](board-s75.md) fact 8); the stock firmware of
both phones calls them "MMC/RSMMC card" (EL71v45 string 0xA08511EF). "S75 v47" below is the
owner's own S75 firmware (SW v47, not in the repository); its
card code and tables are byte-identical to S75v40lg1's at the addresses given.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 21 | The MMCI driver registers itself with the card protocol layer with one voltage code, 0x0C (→ OCR bits 16–17, 0x00030000, 2.8–3.0 V), and the 18 speed codes of fact 5. The protocol layer keeps them in one host structure that every SD and MMC step uses. | el71, s75 | Ghidra `/es89/EL71` FUN_a04e1020 → FUN_a04e0898 (voltage list A080AA17, count 1; speeds A080AA22, count 0x12); S75v40lg1 call at A01D7500 (literals A03F44BF, A03F44CA at A01D765C, A01D7658); S75 v47 tables at A03F3BCF, A03F3BDA, A03F3BEC | from stock code |
| 22 | **Identification of an MMC card.** At 200 kHz: CMD0; CMD55 with RCA 0. If CMD55 times out the card is taken as MMC: CMD0; CMD1 with argument 0 (inquiry, answer 0x00FFFF00 in the emulator); CMD1 with 0x00030000, repeated **without a delay** while OCR bit 31 is clear, for at most 5 s (5,000,000 µs); CMD2; **CMD3 with argument 0x00010000: the host gives the card RCA 1**, and the answer must have no error bit (mask 0xFDFF0088 on the EL71, 0xFDFF0008 on the S75) and state 2 (ident); CMD9 with RCA 1. Then the path shared with SD: CMD13, CMD7 with RCA 1, the data clock (fact 23). An SD card goes on with ACMD41 (fact 15) instead. A CMD1 answer is an R3 and ends with CMDCRCFAIL like ACMD41's (fact 16). | el71, s75 | Ghidra `/es89/EL71` FUN_a04dec48 MMC branch A04DEE28–A04DEF4C (CMD1 FUN_a04e0cd0, CMD2 FUN_a04e0c84, timeout literal A04DE79C, mask A04DE790), caller FUN_a04defbc; S75v40lg1 A01D5BF4–A01D5D10 (literals A01D5574, A01D5568); S75 v47 the same code from A01D74F4 (CMD3 argument at A01D7794); stock MMC traces el71 2.033220–2.038429 s, s75 1.453328–1.458538 s | verified (emulator) |
| 23 | **Clock for an MMC card:** the highest of the 18 speed codes that is not above the CSD's TRAN_SPEED byte (compared by unit, then by multiplier index), mapped to CLKDIV by fact 5. The top code is 0x12, CLKDIV 0, so every MMC card (20, 26 or 52 MHz) runs at MCLK / 2 = **12 MHz**, the same as SD cards; identification runs at 200 kHz (CLKDIV 0x3B). In the traces MCI_CLOCK is 0x33B/0x23B (200 kHz, enabled/idle) until CMD7 and 0x300/0x200 (12 MHz) afterwards; QEMU's card says 100 MHz (TRAN_SPEED 0x0B). | el71, s75 | Ghidra `/es89/EL71` FUN_a04dec48 A04DEF68–A04DEFB0 with comparator FUN_a04de238, FUN_a04defbc (clock call after CMD7); S75v40lg1 A01D5D2C–A01D5D74; stock MMC traces | verified (emulator) |
| 24 | **Bus width 1 bit, default timing:** neither phone sets MCI_CLOCK WIDEBUS (bit 11) or sends CMD6 (SWITCH: bus width, HS_TIMING) or CMD8 (SEND_EXT_CSD) to an MMC card. Only DAT0 is wired anyway ([board-s75.md](board-s75.md) fact 9, [board-el71.md](board-el71.md) fact 16). | el71, s75 | stock MMC traces (every MCI_CLOCK value and every command over 40 s); identification code of fact 22 | verified (emulator) |
| 25 | **Capacity and addressing:** the stock takes an MMC card's size from the CSD alone: CSD_STRUCTURE 1 is read as SD 2.0, every other value with C_SIZE, C_SIZE_MULT and READ_BL_LEN. It never sets the sector-mode bit in CMD1 nor reads EXT_CSD, and addresses blocks in bytes (CMD17 arguments 0x0, 0x100000, 0x200, … in the traces). So it handles MMC cards in byte mode, up to 2 GB; a card over 2 GB (sector mode, C_SIZE 0xFFF) can't be used. | el71, s75 | Ghidra `/es89/EL71` FUN_a04df33c (CSD decoding); stock MMC traces | from stock code; verified (emulator) |
| 26 | **Data with an MMC card:** as with SD (facts 15, 17, 18): CMD16 = 512 before every read, single-block CMD17 and CMD24 with byte addresses, CMD13 polling. In its first 40 s the stock wrote 22–24 blocks to the card (its folders). | el71, s75 | stock MMC traces: el71 1039 CMD16, 1015 CMD17, 24 CMD24; s75 1061 CMD16, 1039 CMD17, 22 CMD24 | verified (emulator) |
| 27 | **FW89's MMC sequence** keeps every stock value of facts 22–24 (200 kHz identification, voltage window 0x00030000, RCA 1, 12 MHz at most, 1-bit bus, no CMD6) and differs in: CMD8 (0x1AA) is sent before CMD55, because FW89 probes for SD 2.0 first (an MMC card in the idle state treats CMD8 as an illegal command and doesn't answer, JESD84 command classes; the owner's RS-MMC got it in the first hardware run); CMD1 carries bit 30 (0x40030000: the host supports sector mode, JESD84 OCR access mode) so a card over 2 GB answers in sector mode; a card in sector mode gets CMD8 (SEND_EXT_CSD, one 512-byte read at 12 MHz after CMD7) for SEC_COUNT; CMD1 is repeated every 10 ms for up to 5 s (stock: no delay); multiple-block transfers as for SD. FW89 trace of a 128 MiB card: CMD0, CMD8, CMD55, CMD0, CMD1 0, CMD1 0x40030000, CMD2, CMD3 0x00010000, CMD9, CMD7, MCI_CLOCK 0x300, CMD16 0x200, CMD17 0. | el71, s75 | `platform/sd/sd.c` `identify_mmc`; FW89 MMC trace s75 0.871528–0.877546 s | verified (emulator) |
| 28 | **The stock's time limits for a card:** 5,000,000 µs for ACMD41 and CMD1 until the card is ready, and 5,000,000 µs for the CMD13 polling after each read and write. | el71 | Ghidra `/EL71` mmc_card_identify A04DEC48, mmc_read_blocks A04DE7A0, mmc_write_blocks A04DE2D0 | from stock code |

### EL71 phase-4 startup

29. `clock_enable_mmc_usif_96mhz` calls `CGU_Enable_PLL1_PLL3` at A054E968. When phase 4 is
    off, the helper sets `CGU_OSC` bits `0x1010` at A054EB60 and waits one STM tick via
    the thunk at A01D4C60 (branch from A054EB68). The caller then selects phase 4 with
    `MMCI_CLKDIV = DIV1` at A054E97C. The clock domain is enabled before `MMCI_Init`
    sets `MMCI_CLC = 0x400` at A04E1968 and before `MMCI_Periph_Enable` sets
    `MCI_CLOCK.ENABLE` at A04E1AC4. Ghidra `EL71` project, `/es89/EL71` program.

## Sequence

FW89's sequence (`hal/src/mmci/mmci.c`, `platform/sd/sd.c`):

1. **Init:** CMD, DAT0, CLK and MMC_VCC_EN parked as fact 9; MMC_CD to input ALT3 (CAPCOM0 CC1),
   CAPCOM0 enabled if it isn't, CCM0 MOD1 = both edges, CC1_SRC cleared; the MMCI clock stays off.
2. **Power on:** wait for phase 4 when turning it on, then select it for MMCI (facts 1 and 29).
   Set MMCI_CLC = 0x400 and MCI_CLOCK = 0x277, then set the pins and power in fact 10's order.
   Allow 10 ms in POWER_UP and 5 ms of power-up clocks without PWRSAVE, at 100 kHz with
   the normal phase-4 rate. The same phase-4 wait applies when restarting the bus after idle.
3. **Identify** at 200 kHz: CMD0; CMD8 (0x1AA); ACMD41 with 0x00030000 (+ HCS bit 30 when CMD8 was
   answered) every 10 ms for up to 5 s (fact 28); CMD2, CMD3, CMD9, CMD7; then at most 12 MHz; CMD16 = 512 for
   standard-capacity cards. When SD TRAN_SPEED permits 24 MHz, read block 0 at 12 MHz and again with
   MCI_CLOCK.BYPASS (bit 10, MCLK directly, bsp `unit/mmci/clock.c` and `lib/gen/pmb8876_regs.h`).
   Only use 24 MHz if the full blocks match. This follows [Recovery89's clock
   check](https://github.com/siemens-mobile-hacks/recovery89/blob/91444ed/src/sd.c#L278-L291). FW89
   already uses the 24 MHz module clock, so only the PL180 divider changes. A transfer error at 24
   MHz restores 12 MHz before recovery and retries. This lower rate stays in effect until the next
   probe. **MMC** (CMD55 not answered, no CMD8 answer either), fact 27: CMD0; CMD1 0 (refused with
   -EMEDIUMTYPE if the card has no 2.8–3.0 V bit); CMD1 0x40030000 every 10 ms for up to 5 s; CMD2;
   CMD3 with RCA 1; CMD9 (MMC CSD); CMD7; 12 MHz at most; CMD16 = 512 in byte mode, or EXT_CSD's
   SEC_COUNT in sector mode (MMC 4.x only).
4. **Read:** take the request line, which USART1's transmitter shares ([dma.md](dma.md)); DMA as
   fact 17 (on channel 0, both bursts 8), CMD17 or CMD18 (up to 31 blocks, then
   CMD12), wait for DATAEND or an error by interrupt, then for the DMA channel. Each block
   takes 128 words, so 31 fit in the 4095-word descriptor (fact 20) for both reads and writes.
5. **Write:** as fact 18, but DATACTRL is cleared only after DATAEND; CMD24 or CMD25 (then
   CMD12); CMD13 until READY_FOR_DATA and state TRAN, for up to 5 s while the card programs (fact
   28), then the write fails without another attempt: a busy card takes no data command. In any other
   state it gets 1 s, then CMD12 and the write again.
6. **Power off:** fact 11's order, then the clock off (fact 1).
7. **Between operations** the clocks stop as in the stock (fact 1), but 100 ms after the last one, so
   that a file copy doesn't switch them for each block: MCI_CLOCK.ENABLE cleared, MMCI_CLKSEL
   disabled, phase 4 off unless the camera's CLKOUT2 or USB's CLK48M uses it. The next operation
   starts them in the opposite order. The card keeps its power and state; a write's programming has
   ended before (step 5), so a stopped clock never meets a busy card.

Card presence: the card is probed at boot and after every MMC_CD edge (the CC1 interrupt,
debounced 100 ms); the pin's level is only logged. While FW89 powers the card up or down the CC1
interrupt is masked, because on the EL71 the detect level follows the card's power, and edges from
that time are dropped. A card that stops answering during a transfer (three CMD13 timeouts) is also
reported to storaged, which probes again. On boards
whose detect needs card power (EL71, fact 13) MMC_VCC_EN stays on while the slot is empty, so an
inserted card can raise the line.

## Measured on hardware

- **24 MHz on the owner's EL71** (RAM boot, a 30250 MiB SDHC card, CID AD LS USD00). The probe's
  check chose 24 MHz (`storaged: … sdhc clock 24000000`).
  - `fw89 card raw 8192` gave 2712, 2712 and 2730 KiB/s, about the emulator's 2767 KiB/s.
  - `fw89 card sum` read a 125,822,593-byte MP3 at 2049–2051 KiB/s through vfat, twice, both
    times with CRC-32 E35DB644: the same as the PC's copy of the file.
  - After about 250 MB read, `card info` still showed clock 24000000, retries 0 and errors 0.

  So the 24 MHz clock is confirmed on this phone and card; writes at 24 MHz weren't tested.

## Measured in the emulator

Both phones, FW89 image, `test/emu/card_test.py` and the HAL suite `mmci`:

- MCLK: 20000 card clocks of the data timer at CLKDIV 0x3B take 100.0 ms, so MCLK is 24 MHz
  (fact 3).
- Read throughput in KiB/s, 4 MiB reads of a directory card with 31-block DMA, by the phone's
  clock. For the EL71 on hardware, see "Measured on hardware" above.

  | Board | FAT at 12 MHz | FAT at 24 MHz | Raw at 12 MHz | Raw at 24 MHz |
  |---|---:|---:|---:|---:|
  | EL71 | 1,201 | 2,178 | 1,374 | 2,767 |
  | S75 | 1,204 | 2,190 | 1,383 | 2,748 |

- Hot plug: removing the card gives a CAPCOM0 CC1 edge on both phones; storaged unmounts `/card`
  within the debounce (100 ms) and the failed CMD13; reinsertion mounts it again.
- SDHC: a 4 GiB image (the emulator makes cards over 2 GiB high capacity) answers CMD8 and
  ACMD41 with HCS (OCR 0xC0FFFF00); the HAL suite's block transfers and a `/card` write, check and
  `fsck.vfat -n` pass with block addressing (S75). The stock firmware can't use such a card
  (fact 15).
- MMC (QEMU's eMMC model): a 128 MiB card is
  identified as `mmc` (byte mode) and a 4 GiB card as `mmchc` (sector mode, 8388608 blocks from
  EXT_CSD), both at 12 MHz with RCA 1, on both phones; each mounts, lists, takes a 5 MiB and a
  Cyrillic-named file, reads them back after a reboot and passes `fsck.vfat -n`
  (`test/emu/card_test.py` steps `mmc`, `mmchc`).

## To test on a phone

- **The clock between transfers:** with a card in, play a song from it for a few minutes, record a
  video to it, copy a folder to it over USB, and leave the phone alone for ten minutes between them.
  The log must have no `storaged: removed /card` and no `sd:` error lines, and the card's files must
  open. A card that is lost after a pause points at this. The battery log's current at rest with a
  card in should be no higher than without one.

## Open questions

- A card swapped while `sd_probe()` runs can be missed, because the card detect is masked then.
- What keeping the EL71's card regulator on costs in current, and whether an empty slot's DAT3 line
  floats, are unmeasured.
- FW89 powers the card down only to probe or release it. If it ever does so when the card is idle,
  it has to compare the CID before using the card again.
- Pull-ups on CMD/DAT0 (fact 12): the bsp needed them on its test phone; the stock sets none.
  Check on S75 hardware.
- MMC_CD on real hardware: the EL71's level with the regulator on and no card, and whether the
  CAPCOM capture sees the slow edge through R4807/C4806.
- MMC on hardware: the owner's S75 detected an RS-MMC card as MMC, but no log shows one mounted.
  Not seen in the emulator: an MMC
  3.x card without EXT_CSD (the emulated card is MMC 4.5), how long a real card's CMD1 stays busy,
  MMC hot plug, and the programming time after writes.
- Data timeouts follow the stock's 5 s; the SD specification's 100 ms (read) and 250 ms (write)
  would detect a dead card sooner.
