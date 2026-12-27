# Sirius display and input observations

The CX75 and M75 (the bsp's "Sirius" boards): straps, display bridge, panels and SDRAM window.
Emulator only, [stock controls](sgold-stock.md) CX75 v25 and alternate M75. Trace GPIO, DIF, I2C,
KEYPAD and PMIC with GIMMICK and LCD0 transaction logs on disposable stock copies. Addresses below
are PCs in that order. All numbers in register descriptions are hexadecimal.

* BSP siemens-sgl-sirius and model overlays connect PMB8875 to 16 MiB
  SDRAM, 32 MiB CS0 0089:880D NOR and S1D13732. P68/67/66/69..72 read
  01 and 02 respectively, low bit first. P73 has a different purpose.
  CX75 has BSP HWID 5000. There is no verified numeric ID for this M75.
  Keep numeric zero as unknown and require exact straps, BC65 0200, flash
  ID and matching model string for both. The key scanner writes CON=0
  then 101 at A0ACD2F8 / A0AC8C0C. Use each BSP matrix and P1 End.
* GPIO setup A0A939B4 / A0A8F17C, subsequent changes A0A93C70 /
  A0A8F438. Keep AAC_CS P20 high on the shared serial bus. Start P52
  panel reset, P55 and P27 bridge reset low. DIF clock A0ACAB80 /
  A0AC6494, CON A0ACAB94 / A0AC64A8, TB A0ACA78C / A0AC60A0.
  Use the S66 wide serial mode and P27 pulse, leave P55 high after
  releasing P27. CX75 panel reset goes high, low, high with 150 us
  gaps, then 13.5 ms to first command. M75 releases P52 once and
  waits 9.5 ms. M75 uses the SSD1286 register interface.
* **The bridge runs at DIF_BR = 0**, 26 MHz, twice the other phones' rate: both stocks set it before
  the first register (0.220955 s on the CX75, A0ACB008) and use it for commands, register reads and
  pixels alike, so a frame takes 14.30 ms. DIF_BR = 4 with CON FC010 is the audio chip's on the same
  bus (P20 low); FW89 doesn't use that chip.
* P54 selects the bridge low. P25 low sends a command word, high sends
  data. A register write sends 0000, register, value. Clock setup
  0004=00C0, 0014=1211, 000C=1027, 000E=2840, 0010=0103, 0018=0,
  0012=0, 0014=0. SPI header 0060 starts at 00C0, CX75 switches to
  00E0 then 00C1. Both select the panel with 0060=0. DISP_CS1 is
  FPDAT0 on CX75 and FPDAT6 on M75. FPLINE provides LCD command selection.
* Single command bytes use 3000 plus byte shifted left four, data bytes
  1000 plus byte shifted left four. D000 enters data bypass. P25 high
  then accepts RGB565 pixels. The next bridge command leaves bypass.
  Stock CX75 PCF8882 uses D2=00, C9=00, D6=00, 2C, 26=04, 11, 122 ms,
  D2=01, 14 ms and 29. Format 3A=05, columns 2A=00,83 and rows
  2B=00,AF inclusive, 2C starts RAM write.
* P26 (DIF_CS) also drives DISP_CS1. Stock sets 0300, then 0700 during
  bridge configuration (A0A93B78 / A0A8F340). For the LCD itself P26
  goes to 0500 just before the first command at 1.053130 / 0.799526 s
  and back to 0700 after the burst (A0A93C70 / A0A8F438). Leaving this
  pin high throughout gave a black display on both profiles, with FPLINE
  transitions and no LCD0 data writes.
* In both stock EBU traces, SRAM PC 00087020 writes A8000031 to
  ADDRSEL1 at F0000088, enabling the 16 MiB CS1 window. The RAM loader
  measures the memory and leaves A8000031 too, with BANKM 3 in SDRMCON.
  After matching a Sirius descriptor the SRAM routine writes the same
  window before the MMU.
  Static data stays within the first 8 MiB. Map the second 8 MiB and
  extend the flat heap to A9000000 only on a matching 16 MiB board.

## Panels

Both stocks look for the panel on every start and accept three on either phone (CX75 A0AC51E0; table
A0CF8858). GPIO26 is an input while the SPI header selects one wire after the other, two ticks each.
The wire that answers is also the panel's select afterwards.

| Header 0060 | Wire | Code | Panel | FW89 |
|---|---|---|---|---|
| C0 | FPDAT6 | 31 | SSD1286 | the stock's words; the window takes 13 bytes |
| E0 | FPDAT5 | 30 | LR38826A | the stock's words; no picture in the emulator ([gap](../emu-gaps/2026-12-26-s1d13732-command-polarity.md)) |
| C1 | FPDAT0 | 32 | PCF8882 | the stock's words |

The LR38826A's 16-bit register words go as two single command words, with register 003C bit 7
(command and data polarity) set where the panel needs the line in the other state (CX75 A0B161D0,
A0B15C40, A0B15CC4, A0B15FDC, A0B162E8).
