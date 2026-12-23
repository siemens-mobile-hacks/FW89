# Further R65 display and input observations

Display bridge, panel, keypad and light start-up of the stock S65, CX65, CX70, C75 and ME75; the
S66's are in [sgold-s66-peripherals.md](sgold-s66-peripherals.md). Stock inputs are the [audited
originals](sgold-stock.md). Reproduce on individual disposable copies as in
[S66](sgold-s66-peripherals.md), with trace-io GPIO,DIF,KEYPAD,I2C,PMIC and trace-log GIMMICK,LCD0.
These are emulator results. Each table entry is the first guest PC writing the indicated register.
GPIO52 is the display reset pin.

| Phone | I²C RTB | Keypad CON | GPIO52 | DIF CLC | DIF TB |
|---|---|---|---|---|---|
| S65 | A12ACF14 | A12AD550 | A125D634 | A12AB090 | A12AAD14 |
| CX65 | A127239C | A12729D8 | A123A8EC | A12975E8 | A129726C |
| CX70 | A11ACC94 | A11AD2D0 | A11693B8 | A11CF814 | A11CF498 |
| C75 | A088C908 | A088CF44 | A07E4518 | A090D83C | A090D448 |
| ME75 | A088BE78 | A088C4B4 | A07E41F0 | A090C1D4 | A090BDE0 |

All five select the BSP's r65 wiring, S1D13716 and 0089:880D 32 MiB
device on CS0. They have 8 MiB on CS1. Model text at A0000210 and
bootcore at A0000870/A0000200 must match the [flash table](sgold-flash.md)
and the GPIO samples in the stock audit. BSP HWID comments are 323, 341,
322, 341 and 5004 respectively. CX65 and C75 share a hardware number.
Their straps, bootcore revisions and names differ. S65 has the same two
volume contacts as S66. The other four have 21 matrix contacts. All have
the End key through PMIC output ON_OFF_OUT to KP_IN1.

## S65 and CX65/CX70

S65 matches the S66 bridge and LR38826 setup. CX65 and CX70 start
DIF with 8-bit CON 0007C030. GPIO54 low brackets each byte.
GPIO25 low sends index 40, high sends 4C then 00. The next index is
80 with data 03. GPIO55 then goes low. After the same detection and
reset phases as S66, the CX65 selects CON 4000,4030,F4030,FC030 at
749 ms to use 16-bit words. At 770 ms GPIO26 pulses high and low
before each LR38826 word, beginning with FDFD twice. The same power,
bank and window settings as S66 follow on both phones.

## C75 and ME75

Both start with the CX65 bridge setup. On C75 at 659 ms GPIO26
switches to input with GPIO52 low, at 702 ms it returns to 0700 and
at 725 ms GPIO52 rises. After 11 ms GPIO26 goes low. GPIO25 low
selects an 8-bit SSD1286 command, high selects two big-endian data
bytes. The bridge inverts the LCD CD input on this path.

At 736 ms C75 writes 00=0001,10=1F92,11=0014 twice, then 28=0006,
02=0000,12=040B. Register 22 starts a white GRAM fill. At 813 ms
it writes 03=6830,01=31AF,07=0033,44=8300,45=AF00,2C=3000,2D=310F.
ME75 uses the same values at 727 and 804 ms. These match the existing
SSD1286 register settings. Each refresh selects 03=6830, inclusive
window registers 44/45, cursor 21 and data 22. CON switches from
0007C030 to 000FC030 for pixel words.

## Light control

All five PMICs read FC from register 00. All five stock startups
show 0C=06, 12=00, 13=00, 14=00, 14=20 and then 12=40, 13=40.
S65 later uses 28 and the other four 50 for both PWM values.
Only the observed display subset 0C=06, 12=00 or 40, 14=00 or 20
is needed for the display. FW89 writes 12 and 13 with the same level
(`sgold_light.c`).

In CX65/CX70 and C75/ME75 startup DIF_BR stays 1. The stock holds
GPIO27 low for 255 µs, then raises it before sending the bridge bytes.
On C75 GPIO26 stays low from 736 ms to 813 ms through panel setup
and for each complete refresh (e.g. 1941–1969 ms).
