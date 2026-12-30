# S75 and S68 display variants

How the stock S75 and S68 pick their panel driver, and the command sequences of the S75's panels.
From Ghidra S75v47 and S68v52, ARM little endian. Values are hexadecimal except times,
counts and coordinates. See [display facts 39–41](display.md) and [W2182 facts 38 and 42](w2182.md)
for detection and the v40 bus trace.

## Selection

* S75 HWID 400 is PCB 0x20. With W2182, a/b = 11 selects SSD1286, 01
  LR38826A, 00 PCF8882. FW89 prints the equivalent direct-bus bits in
  measurement order, respectively 111, 010 and 001. An unknown defaults to
  SSD1286. A second S75's log shows W2182 ID 574B1002, a/b 00, bypass
  enabled and display 001: it has the PCF8882. That build had no driver for
  it and stopped with ENODEV before switching the light on.
* The main table A041C910 has a 96-byte stride. A02B0600 and A02B0650
  use the pointer at A02B0878. The dispatchers at A02B0614 and A02B0664
  use the separate table A041CA90 at A02B087C. A name in the second table
  does not identify a module on PCB 0x20. The fixed Epson route belongs to
  PCB 0x2E. There is no matching board descriptor for that PCB in this image.
* S68 HWID 404 is PCB 0x24. A0210A2C reads the PCB halfword. A02843EC
  calls it, A02843F8–A0284430 selects zero and skips the strap path for
  0x24. Both A03E4BF0 and A03E4D50 have Epson L2F50333T at index zero,
  LCD_L2F50333T_Reset A030C8CC and LCD_L2F50333T_ColdStart A030C998.
  See [S68 facts 5–11](board-s68.md). Its single and dual flash layouts
  use this same selection. The S68 stock's second table also names an EPSON
  L2F50126T at index 1 (A03E4DA8), which this selection never reaches.

## W2182 frame transport

With the PCF8882 selected, the v40 stock trace writes panel commands through the pin bypass.
Between those sessions, v40 sends frame rows through the W2182 host interface at
A03F1230–A03F12D8. With the SSD1286 selected, the v47 stock trace stays in pin bypass after
set-up and draws frames directly through the DIF. FW89 uses pin bypass for frames on all three
panels, with the RGB565 byte order and polarity of each panel. See
[W2182 facts 40, 42 and 64–65](w2182.md) for the two traces.

## SSD1286 power modes

The first panel descriptor at A041C910 uses A031CABC to prepare its command lists. A031CAEC
calls A031C034, which builds the sleep-in list `07=0000, 10=1F93` with no delay entries.
A031CAF0 calls A031C0A8, which builds a normal-mode list that clears the sleep bit in register
10 and restores the rest of the panel state. Its register order matches the direct-DIF normal
mode below, using `03=4830` and ending with GRAM command 22.

A02B0728 dispatches the mode argument through descriptor slot +0x48. The SSD1286's pointer at
A041C958 leads to A031CFB8. Mode 0 branches at A031CFCC to A031D274–A031D464, which clears the
reduced-mode state and restores the normal panel registers.

| Registers | Values |
|---|---|
| 00, 10, 11, 28 | 0001, 1F92, 0014, 0006 |
| 00, 10, 11, 02, 12 | 0001, 1F92, 0014, 0000, 040B |
| 03, 01, 07 | 6830 in RGB565 mode (A031D358–A031D370), 31AF, 0033 |
| 42, 21, 44, 45 | AF00, 0000, 8300, AF00 |
| 2C, 29, 13, 2D | 3000, 0000, 3000, 310F |

This branch contains no explicit delay, hardware reset or pixel fill. FW89 uses it for wake-up,
with register 03 keeping the configured mirror mode. The fake DIF bus in `platform.test_ssd1286`
checks the sleep and wake sequences.

## PCF8882

Table A041C9D0. LCD_PCF8882_Reset A031BA08 drives logical pin D low for
one 4.615 ms tick, then high. LCD_PCF8882_ColdStart A031BA98 sets up DIF,
waits two ticks, sends 2C and 132 × 176 white RGB666 pixels (three FF
bytes each), 26 with 04, 11, then waits 26 ticks. LCD_PCF8882_DisplayOn
A031BB34 sends 29 and 3A with 05. LCD_PCF8882_Frame A031BB58 selects
05 for mode 4 and 07 for mode 5. A031B7D0 builds 2A and 2B with one
byte each for the inclusive start and end, then 2C. A031B898 builds 28,
C8 with 00 00, 2C. A031B84C builds a 350 ms wait, 10 and 15 ms wait
(literals A031BF84 and A031BF8C). The v40 stock trace includes an
intermediate RGB666 frame. FW89 sends a black RGB565 frame after setup.

## LR38826A

Table A041C970. LCD_LR38826A_Reset A031AED4 holds reset low three ticks.
LCD_LR38826A_ColdStart A031AFE0 sets the format state to 80, constructs
power lists, sends four FD bytes, waits two ticks and calls A031AB74(1)
and A031ABF8. A031AB74 selects EF=00, pulses 01=10 then 00 four ticks
apart on cold start, then 1B=04, FE FE twice and one tick. A031ABF8
in the initial state uses EF=00, EC=04, ED=3F, EE=04,06 then five ticks,
EE=0C then two ticks. A031B064–A031B108 sets 10=0C, full window, 18=00,
clears three bytes per pixel with CD set, and calls A031AB74(0).

LCD_LR38826A_Wake A031B10C runs LCD_LR38826A_PowerUp A031ACE4 and
A031AB74(0). Power-up selects B0, 60=00, bank 00, 7F=01, waits two
ticks, sets 7E=0C, E1=A0, 7F=01, waits two ticks, E1=A1, waits 19 ticks.
E2=0A,0E,7E then E1=A3 and 80=01 each get 13 ticks. Bank B0 60=20
then bank 00 7F=01 gets 13 ticks. B0 60=60 then bank 00 E1=83 7F=01
gets 13 ticks. Finish with 7E=8D, 7F=01. A031A388–A031A690 constructs
the shutdown list, with delay literals at A031AB48 and A031AB4C. It starts
with EF=00, 1B=04 and FE FE twice. 7E=0C, B0 5A=0A, B0 64=FF 65=00
each settle for 60 ms, E2=6A for 90 ms. B0 60=20 then 00 each settle
for 60 ms. E2=0A, E2=00 and 80=00 take 30 ms each, E2=04 and E2=00
20 ms each, and E1=00 60 ms. Each B0 group returns to EF=00 and 7F=01.

LCD_LR38826A_Frame A031B12C, mode 4 at A031B1A4, selects 10=0C,
7E=8D. A031B224–A031B2A4 sets 12/15 to first/last column, 13/16 to
first/last row and 14/17 to the starting address. The stock writes
whole rows. Registers and values use A02AFA50 (CD clear), pixels use
A02AFA14 (CD set), high byte first at A031B3D8–A031B420. For DMA
A031B3C4 calls LCD_SetCDPolarity A02AEB20(1), setting DIF_PERREG bit 6
with RUNCTRL stopped. A031B15C calls it with 0 before the next window.
FW89 restores normal polarity on transfer completion.
