# SK65 board facts

Flash, display, keypad expander, layouts and slider of the SK65 and SK65 RU, from the emulator only.
[Stock v50](sgold-stock.md), same 64 MiB base on siemens-sk65 and
siemens-sk65ru. Numbers below are hexadecimal unless noted.

1. Both BSP profiles have 16 MiB CS1, CS0 0089:880D and CS2 0089:881C
   (each 32 MiB). Stock BC65 0200, SK65 at 210, first four HW_DET
   inputs high (A0979264). Numeric HWID unknown. Do not infer layout
   from straps. EEPROM descriptors are in [the flash table](sgold-flash.md).
2. Serial DIF clock at A0A2AFA0, TB A0A2AC24. P23/24 = 0210, P25/26
   manual RS and CS (A0979278). P52 low, high at A0979528, 32 ms to
   the first FDFD. The LR38826 receives the same 16-bit command and
   RGB565 format as S66. The SK65 BSP routes the panel directly, with
   no S1D bridge. The earlier 8-bit TB traffic has no bridge recipient.
3. The COP8TAC5XLQ8 sits at I2C 51. P40 reset low (A09791AC), P7
   input 0003 and P40 high (A0979278), brief low-high at A0979528.
   I2C_BUSCON A0007E11 (A097B894). Stock starts with D0 status and
   reads 20 for events, writing 20A2 then repeating start with A3
   (A09E03F8, A09E017C). Read up to 16 bytes, zero ends valid data
   (A09DFD3C / A09DFE0C). The active-low P7 reports queued events.
4. Disposable stock capture with GPIO and I2C trace and keypad Center,
   Q, Up and F2. Press/release pairs F7/77, 83/03, 87/07, 88/08.
   The boot-time End key gives A9/29. Bit 7 marks a press. In BSP
   [out,in] coordinates bits 6..4 count rows starting at 2 modulo 8,
   low nibble counts columns starting at 1, ground contact uses 9.
   Both layouts are defined in the BSP, including different placements
   for Shift, punctuation and letters. Closed P3 and open P5 are inputs
   0003 (A0979278) from the two TLE4913 switches.
5. The RU BSP inherits SHIFT_LEFT at [0,0] and assigns SHIFT_RIGHT
   to that same contact. Report this as one Shift key, independently
   of which emulator key closes it. Reject any other duplicate.
   Volume uses BSP ground index 10. Each layout has 59 matrix
   contacts plus End. The user-selectable code set is larger than
   the matrix driver's 64-bit key mask. Keep the existing SDK IDs
   and pass expander events individually to the same input timers.
6. The diagnostic package may carry an eight-byte layout trailer right
   after the shared image, within its bounded firmware area. The bytes
   are SK65-US followed by zero, or SK65-RU followed by zero. The
   length at 5C refers to the shared image alone. Its SHA and CRCs
   remain intact. A plain shared payload defaults to the US layout.
7. In the cable package the trailer lies where BSS starts, so the layout is
   captured during early board detection into retained internal SRAM. The
   cable loader must pass the full package. Both Hall signals are active low. The emulator starts
   open (P3/P5 levels 1/0), moves through 1/1, then reaches 0/1 closed.
8. The stock never polls the expander or the switches (v50, a GPIO, SCU, CAPCOM and I2C trace with
   keys pressed). P7's function 0003 is EXTI1: SCU_EXTI_EDGE is set to its falling edge (A0979E2C), its
   SRC cleared (A0979858) and enabled (A0979D6C). Each press and each release gives one interrupt,
   which clears the request (A0979EAC), and 25 us later the reads of fact 14. P3's function is
   CAPCOM0 CC0 and P5's CAPCOM1 CC0, both on both edges (CCM0 mode 3, A0979E2C) from 0.35 s after the
   start, their requests enabled at 3.8 s (A0979D6C).
9. FW89 does the same. Its differences: the switches count from the start of the input service; after a
   read with P7 still low it reads again 10 ms later, and 100 ms after a failed read, so that no lost edge
   leaves the keypad silent. The stock's answer to either wasn't read.
10. **I2C receive bursts.** Stock v50 (`--trace-io I2C`, 0.250660–0.251253 s) reads D0 in one byte
    and 20 in four bursts of four bytes. A09DFDAC clears TRX. A09DFDD0 and A09DFDE4 set STP and
    ACKDIS on the final burst. For each burst, A09DFE08 sets CI to the burst length, then A09DFE0C
    reads RTB to reset the count and start the receive. At IRQD, A09DFD38 sets INT, A09DFD3C reads
    the bytes from RTB (first byte at bits 7:0), and A09DFD50 clears INT. A09E0050 checks BB,
    A09E0074 clears BUM if still busy, and A09E00A8 and A09E00BC clear IRQE, then IRQD. The D0
    response was 01 and the first 20 burst returned A9 00 00 00 (End held at boot).
11. **The stock's letter tables** (v50 lg4) are pairs of a 16-bit key code and a UTF-16 character from
    A09358EA on. The codes are of the contact, by the Latin keycaps: 50 Q, 56 W, 44 E, 51 R, 53 T, 58 Y,
    54 U, 48 I, 4E O, 4F P, 40 A, 52 S, 43 D, 45 F, 46 G, 47 H, 49 J, 4A K, 4B L, 59 Z, 57 X, 42 C, 55 V,
    41 B, 4D N, 4C M, 5C comma, 5D dot, 63 question mark, 61 and 62 the spaces, 5A Backspace, 5B the symbol
    key, 5F the right Shift. Capitals come first, then the small letters, for each layout.
12. **Russian** (A0935BD2, small letters A0935C52) has thirty letters and the dot: 50-4F йцукенгшзх,
    40-4B фывапролд with ж at 5A, 5B я, 59 ч, 57 с, 42 м, 55 и, 41 т, 4D ь, 4C б, 5C ю, 5F the dot. The Latin
    table with the same extra keys (A0935E3A) has 5A minus, 5B Z, 59 X, 57 C, 42 V, 55 B, 41 N, 4D M, 4C
    question mark, 5C comma: the Russian keycaps of fact 5. A09367AE on lists the letters that share a key:
    ж э, х ъ, ш щ, е ё.
13. **Symbols** (A0935DCE), one table for all layouts: 50 @, 56 $, 44 €, 51 £, 53 &, 58 #, 54 %, 48 /,
    4E *, 4F =, 40 ^, 52 §, 43 ~, 45 <, 46 >, 47 (, 49 ), 4A -, 4B +, 59 ", 57 ', 42 ¡, 55 ¿, 41 _, 4D ;,
    4C :, 63 !. Which key of the stock chooses them wasn't traced.
14. **The status read acknowledges.** At each edge stock v50 reads D0 (one byte), then 20 (`--trace-io I2C`,
    5.006947 s and 8.200381 s with a key pressed), as at its start. On a phone, without the D0 read
    before it, a read of 20 still gives the events, but P7 stays low after the first edge, so no other comes.
    The bytes after the zero that ends the events aren't zero there.
