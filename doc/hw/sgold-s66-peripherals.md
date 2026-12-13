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
