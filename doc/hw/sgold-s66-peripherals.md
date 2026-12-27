# S66 serial display and keys

How the stock S66 drives its serial display, keypad and pixel DMA, and how it switches the panel
off.

Source is the S66 Cingular original in [the stock audit](sgold-stock.md),
PMB8875 register names and the siemens-s66 → siemens-s65 → siemens-sgl-r65
wiring in the pinned BSP. Replay on a disposable copy with emu.py start,
device siemens-s66, no SIM, trace-time, trace-io GPIO,DIF,KEYPAD,I2C,PMIC
and trace-log GIMMICK,LCD0. Addresses below are stock guest PCs.
Observations are from the emulator. Physical timing remains unverified.

## Serial DIF

At A100A058 the stock configures output-low (0500) GPIO52 display reset,
27 bridge reset and 54/55 active-low bridge/display selects. GPIO26 secondary
select and 25 register select start high (0700). Serial clock and output
23/24 use 0210 and input 63 changes from 2 to 0204 at A100A210.
A0B311B4..A0B31454 selects DIF CLC 0100, CON 8000, LCD_UNK9C 0, TXFCON
0101, SYNC_CONFIG and PBCCON 0. A0B31604..A0B31764 sets CON 0, BR 1
and CON 000FC030 (16-bit, MSB first, master, phase). A0B30E38 writes
one word to TB then waits on CON.BSY. The stock bulk transfer uses DMA.

A100A308 releases bridge reset after 250 µs, pulses it low for another
250 µs and deasserts both selects. S1D13716 sees three individually selected
words, index 0 (RS low) and data 0014,1600 (RS high). Display select goes
low. RS pulses low for 18 ms and serial output changes to GPIO low then
high then serial again in 18 ms steps. Panel reset rises at 756 ms.

LR38826 commands are register/value pairs with RS high. At 789 ms it
receives FD=FD twice, 23 ms later bank EF=00, EE=04, 1B=04, FE=FE
twice, bank 90, 4A=04, 7F=3F, EE=04 and 43=06. After 9 ms bank 90
registers 08/09 and 0A/0B select inclusive columns 0..131 and rows
0..175. 05=00 selects horizontal stepping, 06/07 set the cursor to 0,0.
Bank 00 EE=0C, bank 90 00=80, bank B0 49=02 and bank 00 7F=01
precede power steps E1=81, E2=02, E2=76, E1=83, 80=01 with intervals
98, 73, 81 and 57 ms. After 204 ms bank 90 00=00 and a cursor reset
precede RGB565 words with RS low.

## Keys

GPIO 0..4 use A001 and 7..10 use 1010 (A100A058/A100A210).
A11D4E7C..A11D4E8C sets KEYPAD_CON to 0 then 0101, interrupt
sources 0 and 3 enabled, 1 and 2 disabled. The BSP maps the matrix
to four driven columns and ground. Its PMIC ON_OFF_OUT drives KP_IN1
for End. PMB8875 VIC sources are 108 and 111.

GPIO26 DISPLAY_CS1 is the panel's active-low select in addition to bridge
routing on GPIO55. A100A210 selects input 0300 during identification
(660..733 ms), then returns it to 0700. A100A308 pulses it high then low
before each A0B30E38 command word. It stays low through the pixel burst
and returns high at 1.362579 s. With GPIO26 held high the panel sees only CD
transitions and stays black.

## S66 pixel DMA

From stock runs of the Cingular input above (SHA-256 prefix `c965c3c0dee4e2fe`),
no SIM, `--trace-time --trace-io DMAC,DIF,GPIO --trace-log LCD0`, up to 35 s of
phone time. Ghidra (ARM little-endian v5T, ROM based at A0000000) confirms the register
offsets and ordering at A0B3200C, A0B328D8..A0B328E8,
A1131594..A11315B4, A1131704..A113170C and A15EF22C..A15EF244.
The register names and bit fields below use BSP `lib/gen/pmb8875_regs.h`.
All times are guest times. Physical throughput remains unmeasured.

### First full frame

1. A1130954 enables the controller at F3000030 with 1 during startup (reset first, D3 below).
   Channel 0 is separately active with peripheral F1300050. Channel 1
   carries the display traffic. The BSP assigns it VIC interrupt 37.
2. After the panel commands, A100A308 drives GPIO25 (RS), GPIO26
   (DISPLAY_CS1) and GPIO58 low in that order at 1.333507..1.333509 s.
   GPIO58's electrical role is unknown. At A0B3200C stock writes 0101
   to DIF_TXFCON (F1B00034).
3. Five consecutive 32-bit channel writes set up the transfer.

| Guest PC | Register | First value |
|---|---|---|
| A1131594 | F3000120 source | A8458C4C |
| A113159C | F3000124 destination | F1B00020 (DIF_TB) |
| A11315A4 | F3000128 next descriptor | 00088220 |
| A11315AC | F300012C control | 14281FF0 |
| A11315B4 | F3000130 configuration | 0000C900 |

4. A0B328E0 writes 1 to DIF_DMAE (F1B0005C), then A0B328E4 writes
   1 to DIF_ISR (F1B00058) to set the transmit request. A1131704 reads
   the channel configuration and A113170C writes 0000C901 at 1.333519346 s.
   Destination peripheral 4 uses memory-to-peripheral flow with DMA
   controlling the transfer. Both error and terminal-count interrupts
   are unmasked. The trace shows halfword writes at DIF_TB.
5. A15EF22C reads DMAC_TC_CLEAR at F3000008 and A15EF244 writes 2 at
   1.362111212 s. A100A308 then drives GPIO26 and GPIO58 high within
   1.3 µs. No CPU read of DIF_CON appears between that acknowledgement
   and deselection. The next observed DIF_CON read at A0B311D8 is part
   of clock shutdown. Verify physical FIFO drain before relying on this
   timing. The per-word BSY polling at A0B30E3C applies to commands.

### Chaining and transfer size

A later full frame starts at A844C6B4. An emulator monitor read
(`xp /12xw 0x88220`) after that transfer showed the following layout.
These are stock addresses, private to that run.

| Entry | Source | Destination | Next | Control |
|---|---|---|---|---|
| Channel registers | A844C6B4 | F1B00020 | 00088220 | 14281FF0 |
| 00088220 | A8450674 | F1B00020 | 00088230 | 14281FF0 |
| 00088230 | A8454634 | F1B00020 | 00088240 | 94281D80 |
| 00088240 | 0 | 0 | 00088250 | 0 |

The control uses an incrementing 32-bit source in bursts of four, a fixed
16-bit destination in singles, AHB1 on each side and protection value 1.
Only the last payload descriptor requests a terminal-count interrupt.
The low 12 bits count source words. 4080 + 4080 + 3456 words give 46,464
bytes, exactly 132 × 176 RGB565 pixels. The last payload points to a
zero-count entry. The snapshot does not establish whether the controller
fetched it.

Across 30 full frames the gap from enabling channel 1 to clearing its
terminal count was 28.592–28.595 ms. A short update at 34.116755019 s
used control 942813DE with next descriptor zero and finished in 2.436 ms.
Its 990 words fit 15 rows of 132 pixels. The preceding cursor commands
were 0600 and 0702. There is no evidence here for odd pixel counts,
unaligned source addresses or a programmable source stride.

### All 16 phones

Every stock sends its frames this way. `tools/re/stock_frame.py` records each transfer with the
accesses around it; 28 to 32 s of each stock in the emulator, no SIM. The M65's (v58) and SP65's stop
in the emulator before their first display access; for them the code below was read instead.

| # | Fact | Source |
|---|---|---|
| D1 | One sequence on every phone: TXFCON 0101, channel 1's source, F1B00020, next, control 14281FF0, configuration C900, DIF_DMAE 1, DIF_ISR 1, configuration C901. Nothing else is written to the DIF or the controller until the terminal count is cleared. | recordings of 14 stocks, 194 to 510 frames each |
| D2 | The controller's set-up, the split into descriptors, the start and the acknowledgement are the same code in all 16 (table below), and so is the client table (S66 A0A63D60, 22 entries of eight bytes). | byte comparison, branches and literal loads masked |
| D3 | **Before its first use the stock resets the controller:** SCU_RST_REQ (F4400018) bit 11 (DMA1) set, then cleared. The first channel allocated sets DMAC_CONFIG bit 0. | S66 A1130774, A1130780; A1130954 |
| D4 | **Any pixel count and address goes by DMA.** Under 256 bytes: one descriptor with 16-bit source items. Otherwise a source that isn't a multiple of 4 starts with a descriptor of 16-bit items up to one, 32-bit descriptors of at most 4080 items follow, and one of 16-bit items ends an odd rest. | S66 A1130A68, A1546DE8, A1130E34 |
| D5 | The terminal count's handler writes the channel's bit to DMAC_TC_CLEAR and the display's callback deselects the panel. Nothing reads DIF_CON or DIF_FSTAT in between. | S66 A15EF220; recordings |
| D6 | **While a channel runs the idle wait divides the CPU by 2, not 4:** CGU_CON2 bits 12 and 9-8 are 1100, not 1300. The count of running channels is the word at 00088000. | S66 A14B78B0; CX75 A0093B64; the same pair of values in the other 14 |
| D7 | An aborted channel has its enable bit cleared, then its halt bit; the DIF's part is DIF_DMAE = 0. | S66 A12BF45C, A0B30FB4 |

| Phone | Set-up | Split | Start | Acknowledge | Idle values | Frame |
|---|---|---|---|---|---|---|
| S66 v34 | A1130764 | A1130E34 | A1131620 | A15EF220 | A14B78C8 | 28.59 ms |
| S65 | A125BFAC | A125C67C | A125CE68 | A12B3518 | A12AE0BC | 28.59 ms |
| SP65 | A1254F5C | A125562C | A1255E18 | A12ADA54 | A12A85FC | read only |
| CX65 | A1239264 | A1239934 | A123A120 | A1278990 | A1273538 | 28.59 ms |
| CX70 | A1167D30 | A1168400 | A1168BEC | A11AD8B4 | A125D13C | 28.59 ms |
| M65 v58 | A1239B14 | A123A1E4 | A123A9D0 | A1279260 | A1273E04 | read only |
| C65 v56 | A1156AA8 | A1157178 | A1157964 | A119F5EC | A119A190 | 41.60 ms |
| C6V | A1002D00 | A10033D0 | A1003BBC | A135245C | A134D030 | 41.60 ms |
| C72 | A116053C | A1160C0C | A11613FC | A11A6DFC | A009394C | 41.60 ms |
| SL65 | A124210C | A12427DC | A1242FC8 | A1284230 | A127EDD8 | 31.20 ms |
| C75 | A07E2E8C | A07E355C | A07E3D4C | A08932D0 | A009394C | 28.59 ms |
| ME75 | A07E2B64 | A07E3234 | A07E3A24 | A0892840 | A0093950 | 28.59 ms |
| CF75 | A07EA3B8 | A07EAA88 | A07EB278 | A0898340 | A0093950 | 37.81 ms |
| CX75 v25 | A0A92328 | A0A929F8 | A0A931E8 | A0AD3684 | A0093B80 | 14.30 ms |
| M75 | A0A914E4 | A0A91BB4 | A0A923A4 | A0AD2D30 | A0093B80 | 14.30 ms |
| SK65 | A0977BE4 | A09782B4 | A0978AA0 | A09E69EC | A09E1594 | 28.59 ms |

The accesses around a transfer that differ, in the order the stock makes them:

| Phones | Before | After |
|---|---|---|
| S66 S65 CX65 CX70 SK65, C65 C6V C72 | GPIO26 and GPIO58 high, RS low, both low | GPIO26 and GPIO58 high |
| SL65, CF75 | RS high, DIF_CON 4000, 4030, F4030, FC030 | GPIO26 and GPIO58 high, DIF_CON 4030, 74030, 7C030 |
| C75 ME75 | RS high, DIF_CON as above | DIF_CON 4030, 74030, 7C030, then GPIO26 and GPIO58 high |
| CX75 M75 | bridge word D000, RS high | RS low with the next bridge word |

### FW89

`hal/src/dif/sgold_display.c` starts the same sequence for every area the UI, a video or a game draws,
and the thread that drew it sleeps or goes on meanwhile. `hal/src/dma/dma.c` resets and enables the
controller (D3) and `hal_clock_wait()` keeps to D6. The differences from the stock:

- The interrupt waits until the DIF's FIFO is empty and BSY is clear before it deselects the panel,
  2 ms at most: the terminal count means that the last word is in the FIFO, not on the wire.
- The idle wait looks at the controller's enable bits, not at a count: a wait that begins between a
  channel's last item and its interrupt divides by 4 already.
- The descriptors are in cached SDRAM, cleaned before the start; the stock's are in internal RAM.
- Pixels outside the SDRAM (pictures in the flash) and areas narrower than their picture go by the CPU
  through the same FIFO. A flash being programmed answers a DMA read with its status.
- A transfer that hasn't ended after 100 ms is stopped as in D7, with the controller's and the DIF's
  registers in the log (`display: DMA timeout`), and the UI draws the whole screen again. The stock
  waits forever.
- Around the change to or from 208 MHz, which reprograms the SDRAM's controller and which no stock has,
  running channels are halted, and the change waits until none holds data.
- The updater sends its pixels by the CPU.

## Switch-off

Both stocks switch the LR38826 off before the PMIC's POWER write (S66v34 and S65v58 in pmb887x-emu
2f6ddc8e2e, End held 7.2 s at the idle screen, `--trace-io DIF,GPIO,PMIC,I2C,KEYPAD --trace-time`).
Times are before 0E = 14 (pmic-stock-writes.md "SGOLD user-requested switch-off") on the S66; the
S65's are the same to about 20 µs.

| Before 0E = 14 | What |
|---|---|
| 484.4 ms | DIF_CLC = 0100, DIF_CON = 000FC030; RS high for every word that follows |
| 484.3 ms | EF00, 7E04 |
| 426.2 ms | EFB0, 5A48, EF00, 7F01 |
| 366.2 ms | EFB0, 64FF, 6500, EF00, 7F01 |
| 306.2 ms | E262 |
| 213.9 ms | E202 |
| 153.1 ms | EFB0, BC02, EF00, 7F01 |
| 135.4 ms | E200 |
| 117.0 ms | 8000, E204 |
| 98.5 ms | E200 |
| 80.0 ms | E100 |
| 61.6 ms | EFB0, BC00, EF00, 7F01 |
| 1.56 ms | GPIO52 (panel reset) low, GPIO26 and GPIO58 high (A100A308) |

Each word is framed as at start (`command()`): GPIO26 and GPIO58 go high and low before it. The
bridge (GPIO54, GPIO27), GPIO55 and the backlight (PMIC 0C, 12–14) are not touched: the light
stays as it was, and on these stocks the switch-off tune runs from 4.07 s to 0.93 s before. The
power-on words of the same table at start are E181, E202, E276, E183, 8001 (FW89's init). The
S66v34 code: `lr38826_power_off` A1286C34–A1286E54 (delays through A082AF1C in 4.615 ms ticks,
the reset through A0B31D64(8, 0)), in a panel-driver table at A16334FC whose entries (stride
0x38) hold `lr38826_init` A1286E58 at +0 and the power-off at +8; the words at
A1287418–A1287438. The S65v58's: A12CD9CC (pointer at A13124F4), the words out at PC A12AAD14,
the GPIO writes at A125D8F0. The Cingular S66 draws nothing new after the key (its last frames,
the wallpaper without status bar and soft keys, 5.5 s before); the S65 shows its switch-off
animation (frames about every 0.19 s to 6 s before) and a "www.siemens-mobile.com" screen
whose last frame is 1.81 s before.

FW89 (`hal_sgold_display_off()`, `display_off()` from `power_off()` on the LR38826 boards, after
the backlight off): a black frame, the same words with the same waits (58, 60, 60, 92, 60, 18 ms
…), panel reset low and GPIO26/58 high, then `hal_sgold_power_off()`. The display refuses
writes afterwards. `test/emu/sgold_click_off.py` checks the black frame, the words and their
waits, the reset and then 0E = 14. What the panel shows after its reset falls can't be seen in
the emulator, which stops at POWEROFF; on hardware the screen should go dark before the supply
drops, instead of the last picture fading out.

## On hardware

On the owner's S66 the panel shows FW89's picture. The light needs the PMIC's transfer handshake and
the stock's order for both PWM channels ([pmic-stock-writes.md](pmic-stock-writes.md)).

## FW89's drawing

FW89 renders into one 46,464-byte screen-sized buffer and sends it through the serial
DIF's transmit FIFO, filled by the CPU without DMA.
