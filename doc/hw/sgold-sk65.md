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
   which clears the request (A0979EAC), and one read of the events 25 us later. P3's function is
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
