# S66 serial display and keys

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
and returns high at 1.362579 s. The first diagnostic with GPIO26 held high
only saw CD transitions and a black panel.

## S66 pixel DMA

On 2026-12-13 two stock runs used the Cingular input above (SHA-256 prefix
`c965c3c0dee4e2fe`), no SIM, `--trace-time --trace-io DMAC,DIF,GPIO
--trace-log LCD0`. The longer run covered 35 s of phone time. Ghidra
(ARM little-endian v5T, ROM based at A0000000) confirmed the register
offsets and ordering at A0B3200C, A0B328D8..A0B328E8,
A1131594..A11315B4, A1131704..A113170C and A15EF22C..A15EF244.
The register names and bit fields below use BSP `lib/gen/pmb8875_regs.h`.
All times are guest times. Physical throughput remains unmeasured.

### First full frame

1. A1130954 enables the controller at F3000030 with 1 during startup.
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

For a future FW89 experiment, start with a contiguous, word-aligned full
frame, account for cache coherency of both pixels and descriptors, and
keep the buffer stable until completion. Preserve the command path and
the existing per-word path for noncontiguous or odd-sized updates.
Bound the wait and handle errors. Compare a known pattern with CPU output
and measure CPU occupancy separately from elapsed time. The serial wire
time still applies to DMA. These observations cover S66 only.

## Switch-off

Both stocks switch the LR38826 off before the PMIC's POWER write (2026-12-18, S66v34 and
S65v58 in pmb887x-emu 2f6ddc8e2e, End held 7.2 s at the idle screen, `--trace-io
DIF,GPIO,PMIC,I2C,KEYPAD --trace-time`). Times are before 0E = 14 (pmic-stock-writes.md
"SGOLD user-requested switch-off") on the S66; the S65's are the same to about 20 µs.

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

## RAM UI

Emulator S66 at 26 MHz, fixed nine-item diagnostic launcher, no animation.
The RAM UI sends the screen by serial DIF polling into a single 46,464-byte
screen-sized partial-render buffer, keeps the scrollbar layer stable,
averages four-pixel RGB565 thumbnails and reuses launcher tiles. The app
build uses the same buffer and launcher code with a different menu.

Retained tiles belong to the current launcher only. The app table bounds
their number. A list rebuild or screen teardown releases them. First wrap
still creates the previously unseen rows. Leaving Home still takes a
switcher preview. The compact preview uses the same rounded box filter
without integer division. A six-cycle RAM shell run with all 24 keys
passed pixel comparisons and heap recovery, with at least 7,341,368 bytes
free and peak UI stack 6,268 of 16,336 bytes.
