# Memory card: MMCI, SD protocol, card detect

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
FW89 follows those values and adds CMD8 and SDHC, multiple-block transfers and detection of
insertion and removal on both phones (D25).

Code: `hal/src/mmci/mmci.c` (`hal/include/hal/mmci.h`), `platform/sd/` (SD protocol, probe,
detect events; `platform/include/platform/sd.h`), `os/nuttx/boards/pmb887x/src/fw89_card.c`
(block driver `/dev/mmcsd0`), `services/storaged/` (mounts `/card`). Tests:
`test/hal/suites/mmci.c` (HAL), `test/host/platform/test_sd.c` (register parsing),
`test/emu/card_test.py` (acceptance, check.sh tier 4).

Unless stated otherwise, "stock trace" means a stock boot of EL71v45 or S75v40lg1 with a card
(`emu.py start --sdcard DIR --trace-io MCI,MMCI,CGU,GPIO,DMAC,SCU,CAPCOM0 --trace-time`, ONLINE
start, 40 s). Times are emulated seconds; the traces are not committed.

## Facts

### Clocks and controller set-up

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | MMCI clock on: CGU_OSC \|= PHASE4_POWER_UP \| PHASE4_BYPASS_N (0x00030101 → 0x00031111), CGU_CON3 MMCI_CLKSEL = PHASE4, MMCI_CLKDIV = DIV1 (0x10000302 → 0x10000202 with the DMA clock off, 0x00000202 with it on). Clock off: CGU_CON3 MMCI_CLKSEL = DISABLE (0x300) and the two CGU_OSC bits cleared. The stock switches it on and off around every card operation (a clock client "MMCI", 0x1000C, levels 6 and 0). | el71, s75 | stock trace el71 0.963436 s (PC A054EB60, A054E97C), 2.028252 s; Ghidra `/es89/EL71` FUN_a04e16c8 (clock_alloc_client), MMCI_Periph_Enable A04E1A80 | verified (emulator) |
| 2 | PLL phase 4 is 96 MHz (CGU_CON0 PHASE4 K1=2 K2=1, [clocks.md](clocks.md) fact 3). | el71, s75 | clocks.md | verified |
| 3 | MMCI_CLC (0xF7300000) = 0x400: RMC 4. With RMC 4 the MMCI divides its source by 4 (bsp's measured table: RMC 4 → /4, 5 → /5, every other value → /8), so MCLK = 96 / 4 = 24 MHz. | el71, s75 | stock trace el71 0.963438 s PC A04E1968, s75 0.916724 s PC A01D7DC8; bsp `unit/mmci/clock.c` `test_mmci_clc_divider` | verified (emulator, HAL suite `mmci` measures MCLK) |
| 4 | MCI_CLOCK after init = 0x277: CLKDIV 0x77, PWRSAVE, clock disabled. The card clock is MCLK / (2 × (CLKDIV + 1)). ENABLE (bit 8) is set only while the module is in use. | el71, s75 | stock trace PC A04E1974 (el71), A01D7DD4 (s75) | verified (emulator) |
| 5 | The stock's speed table (A080AA34, 18 pairs) maps a CSD TRAN_SPEED code to CLKDIV: 0x08 (100 kHz) → 0x77, 0x28 (200 kHz) → 0x3B, 0x48 (400 kHz) → 0x1D, 0x09 (1 MHz) → 0x0B, 0x29 (2 MHz) → 0x05, 0x69 (6 MHz) → 0x01, 0x12 (10 MHz) → 0x00. Every pair gives MCLK = 24 MHz. | el71 | Ghidra `/es89/EL71` A080AA34, FUN_a04e1118 | from stock code |
| 6 | Clocks in use: 100 kHz (0x77) for the power-up clocks, 200 kHz (0x3B) for identification, 12 MHz (0x00) for data after CMD7. PWRSAVE stays set except during the power-up clocks. BYPASS is never used. | el71, s75 | stock trace el71 2.028565–2.039139 s (PC A04E1E10, A04E2234) | verified (emulator) |
| 7 | MCI_DATATIMER is always 5000 ms worth of card clocks: 0x7A120 at 100 kHz, 0xF4240 at 200 kHz, 0x3938700 at 12 MHz. | el71, s75 | stock trace PC A04E13B0; Ghidra MMCI_SetDataTimeout called with 5000 (A04E1294) | verified (emulator) |
| 8 | Interrupts: MCI_INTR0 is VIC 148 (stock irq_handler_MCI_0x94, A04E13DC); MCI_INTR1 is VIC 149. Before each command the stock sets MCI_MASK0 to CMDSENT (no response) or CMDCRCFAIL \| CMDTIMEOUT \| CMDRESPEND, and clears it in the handler. MCI_CLEAR = 0x7FF before each command. | el71, s75 | stock trace PC A04E2684, A04E13E4; bsp `unit/mmci/interrupts.c` | verified (emulator) |

### Pins and power

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 9 | At 0.13 s the stock parks MMCI_CMD (104), MMCI_DAT0 (105), MMCI_CLK (106), MMCI_DAT2 (40), MMCI_DAT3 (41) and MMC_VCC_EN (58) as GPIO outputs, low (0x0500), and MMC_CD (77) as a GPIO input with ENAQ (0x8100). MMCI_DAT1 (39) is parked the same way on the S75; on the EL71 it is the slider input. | el71, s75 | stock trace el71 0.136165 s PC A04D1774, s75 0.133201 s PC A01CBADC | verified (emulator) |
| 10 | Power-on order: CMD, DAT0, CLK → 0x0011 (input and output ALT0, no pull); MMC_VCC_EN → high (0x0700); MCI_POWER = POWER_UP (2); after 0.3–4.6 ms MCI_POWER = POWER_ON (3); MCI_CLOCK = ENABLE with CLKDIV 0x77 and **without** PWRSAVE for 4.6 ms (≈ 460 card clocks), then PWRSAVE again. | el71, s75 | stock trace el71 2.028255–2.033181 s, s75 1.444083–1.453290 s | verified (emulator) |
| 11 | Power-off order: CMD and DAT0 → GPIO output low, MMC_VCC_EN low, MCI_POWER = 0, then (3 ms later) CLK → GPIO output low. The stock EL71 power-cycles the card once after its first identification (CMD7 deselect, CMD0, power off, on, identify again). | el71 | stock trace el71 2.039368–2.042747 s (PC A04D1B5C, A04D1B98, A04E1C9C) | verified (emulator) |
| 12 | The bsp's validated SD test enables pull-ups on CMD and DAT0 ("without these pull-ups block reads fail with DATACRCFAIL on the phone"); the stock firmware sets no pull on either phone. On the EL71 the IP4051 filter pulls CMD and DAT0 up to MMC_VCC ([board-el71.md](board-el71.md) fact 17); the S75 has only 0R resistors ([board-s75.md](board-s75.md) fact 9). FW89 follows the stock (no pull). | el71, s75 | bsp `unit/mmci/sdcard.c` `sd_power_on`; stock traces | from stock code; **open** on S75 hardware |
| 13 | Card detect, EL71: high with a powered card, low without a card or with the card unpowered (schematic, [board-el71.md](board-el71.md) facts 20–21). S75: low with a card, whatever the card's power ([board-s75.md](board-s75.md) fact 13). The emulator drives low with a card on both ([../emu-gaps/2026-12-06-el71-card-detect-polarity.md](../emu-gaps/2026-12-06-el71-card-detect-polarity.md)). The polarity is in the board overlay, `[card]` (boardgen: `FW89_BOARD_CARD_CD_ACTIVE_HIGH`, `FW89_BOARD_CARD_CD_NEEDS_POWER`). | el71, s75 | schematics | schematic |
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

## Sequence

FW89's sequence (`hal/src/mmci/mmci.c`, `platform/sd/sd.c`):

1. **Init:** pins parked as fact 9; MMC_CD to input ALT3 (CAPCOM0 CC1), CAPCOM0 enabled if it
   isn't, CCM0 MOD1 = both edges, CC1_SRC cleared; the MMCI clock stays off.
2. **Power on:** fact 1 (clock on), MMCI_CLC = 0x400, MCI_CLOCK = 0x277, pins and power in fact
   10's order, 10 ms in POWER_UP, power-up clocks for 5 ms at 100 kHz without PWRSAVE.
3. **Identify** at 200 kHz: CMD0; CMD8 (0x1AA); ACMD41 with 0x00030000 (+ HCS bit 30 when CMD8
   was answered) every 10 ms for up to 1 s; CMD2, CMD3, CMD9, CMD7; CMD16 = 512 for
   standard-capacity cards; then 12 MHz.
4. **Read:** DMA as fact 17 (on channel 0, set up once), CMD17 or CMD18 (up to 16 blocks, then
   CMD12), wait for DATAEND or an error by interrupt, then for the DMA channel.
5. **Write:** as fact 18, but DATACTRL is cleared only after DATAEND; CMD24 or CMD25 (then
   CMD12); CMD13 until READY_FOR_DATA and state TRAN.
6. **Power off:** fact 11's order, then the clock off (fact 1).

Card presence (D25): the card is probed at boot and after every MMC_CD edge (the CC1 interrupt,
debounced 100 ms); the pin's level is only logged. While FW89 powers the card up or down the CC1
interrupt is masked, because on the EL71 the detect level follows the card's power. On boards
whose detect needs card power (EL71, fact 13) MMC_VCC_EN stays on while the slot is empty, so an
inserted card can raise the line.

## Measured in the emulator

Both phones, FW89 debug image, `test/emu/card_test.py` and the HAL suite `mmci`:

- MCLK: 20000 card clocks of the data timer at CLKDIV 0x3B take 100.0 ms, so MCLK is 24 MHz
  (fact 3).
- Read throughput at 12 MHz on the 1-bit bus (at most 1.5 MB/s): 1427 KiB/s raw (`fw89 card raw
  8192`, 16 blocks per CMD18), 1122–1125 KiB/s through vfat (a 4 MiB file read in 32 KiB pieces);
  one CMD18 of 8 KiB takes 5.5 ms.
- Hot plug: removing the card gives a CAPCOM0 CC1 edge on both phones; storaged unmounts `/card`
  within the debounce (100 ms) and the failed CMD13; reinsertion mounts it again.
- SDHC: a 4 GiB image (the emulator makes cards over 2 GiB high capacity) answers CMD8 and
  ACMD41 with HCS (OCR 0xC0FFFF00); the HAL suite's block transfers and a `/card` write, check and
  `fsck.vfat -n` pass with block addressing (S75). The stock firmware can't use such a card
  (fact 15).
- Writes: see [../emu-gaps/2026-12-06-sd-card-programs-instantly.md](../emu-gaps/2026-12-06-sd-card-programs-instantly.md)
  (the emulated card is never busy).

## Open questions

- Pull-ups on CMD/DAT0 (fact 12): the bsp needed them on its test phone; the stock sets none.
  Check on S75 hardware (T7.4).
- MMC_CD on real hardware: the EL71's level with the regulator on and no card, and whether the
  CAPCOM capture sees the slow edge through R4807/C4806 (T7.4).
- The S75's socket takes RS-MMC cards, which speak the MMC protocol (CMD1), not SD. FW89 v1
  implements SD and SDHC only; an MMC card is reported as `card: probe failed`.
- Data timeouts follow the stock's 5 s; the SD specification's 100 ms (read) and 250 ms (write)
  would detect a dead card sooner.
