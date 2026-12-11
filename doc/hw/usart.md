# USART0 interrupts (serial console)

## Summary

USART0 (0xF1000000) is the console on the accessory connector. hal/src/usart sets up the line;
the NuttX driver adds interrupts on two VIC lines: RX (receive FIFO at or above its level) and
TBUF (transmit FIFO drained to its level). TB is an event, not a level, so the driver fills the
FIFO itself when it enables TB.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | FIFOs are 8 deep. RXFCON.RXFITL and TXFCON.TXFITL set the levels; FSTAT.RXFFL and TXFFL give the fill levels. | el71, s75 | emulator `qemu/hw/arm/pmb887x/usart.c:210-232`; bsp `unit/usart/rx-level.c` | verified (emulator) |
| 2 | Interrupt registers: IMSC (enable), RIS (raw), MIS (masked), ICR (clear by writing 1), ISR (writing 1 raises the event by software). | el71, s75 | emulator `usart.c:759`, `:877-878`; bsp `unit/usart/irq-rx.c` | verified (emulator) |
| 3 | VIC lines: USART0 TX 4, TBUF 5, RX 6, ERR 7, TMO 11 (bsp `lib/gen` names VIC_USART0_*_IRQ). | el71, s75 | bsp `lib/gen`; FW89 NSH console | verified (emulator) |
| 4 | TB is raised when the TX FIFO level falls to TXFITL or below as characters leave; RX when the RX FIFO level reaches RXFITL. With RXFITL = 1 and TXFITL = 2, NSH runs interactively and ostest's output (about 870 lines) comes through complete. | el71, s75 | emulator `usart.c:200-232`; `test/emu/nuttx_nsh.py --ostest`, [../tasks/T2.1-nuttx-port.assets/](../tasks/T2.1-nuttx-port.assets/) | verified (emulator) |
| 5 | Reprogramming the line (hal_usart0_init) flushes the FIFOs, so the driver waits for TXFFL = 0 plus about one character time before it does so; RIS.TX can't be relied on to wait for, since nothing may have set it. | el71, s75 | `os/nuttx/arch/pmb887x/pmb887x_serial.c` | verified (emulator) |
| 6 | With the FIFOs enabled, the emulator raises RIS.TX when the TX FIFO level falls to max(1, TXFITL) as a frame starts, not when the last frame has left the shift register. `hal_usart0_flush` (TXFFL = 0, then RIS.TX) can therefore return while its last character is still being sent: the S75 HAL test looped that character (a `\n`) back when it switched loopback on right after the flush. Waiting two character times after the flush avoids it. A second flush with nothing sent in between waits for an RIS.TX that never comes (from the emulator code). | el71, s75 | emulator `usart.c:217-226`, `:606-611`; `test/hal/suites/usart.c` | verified (emulator) |
| 7 | **The stock leaves autobaud detection on.** The S75 v47 stock (the card-boot flash, in the emulator) sets USART0 up with BG 0, FDV 0xDA, ABCON = ABDETEN and WHBABCON = SETABEN at 1.904 s (PCs A01BCDA8 to A01BCDBC), and nothing clears ABEN before the memory card boot's hand-over: neither the card-boot patch (which only rewrites CLC, CON, BG and FDV for 115200 at 26 MHz) nor FW89 before this fix. With ABEN set the hardware waits for an "at"/"AT" frame and then loads BG with the rate it measured, clearing ABEN (bsp `unit/usart/autobaud.c`). On the owner's S75 a card boot's console was unreadable for about 45 s (77 KB of a repeating 5-byte pattern at the host's 115200), then switched once to clean 115200 text, starting with `tetetetete`, and the next typed command arrived as `^fw89`. The emulator doesn't model autobaud, so it ran at the dividers' 115200 throughout. Inference: until the detector saw a frame from the host, the line didn't run at the dividers' rate; the host's keystrokes completed a detection at 115200. `hal_usart0_init()` now clears ABEN (WHBABCON.CLRABEN), ABCON and the detection flags, and a RAM-boot image keeps the measured rate only while ABEN was clear (`hal_usart0_console_baud()`), else 115200. `test/emu/sdboot_test.py` checks the rate and ABEN at FW89's banner. The EL71 v45 stock does the same (BG 0, FDV 0xDA, ABCON = ABDETEN, WHBABCON = SETABEN at 2.122 s and again at 2.133 s, PCs A04C1944 to A04C1964) and leaves ABEN on at its card boot's hand-over; `sdboot_test.py --board el71` sees FW89 at 115200 with autobaud off at its banner. | s75, el71 | emulator traces `--trace-io USART0,CGU` of the card boot; FW89-hw `s75-card.log` (2026-12-11) | trace (emulator); hardware cause: inference |

## Open questions

- When does real hardware raise RIS.TX with the FIFO enabled (fact 6): at the FIFO level, or
  once the shift register is empty? `hal_usart0_flush` assumes the latter.
- Does real hardware drive TXD in loopback mode (CON.LB)? The emulator does: looped-back bytes
  also reach the console.
- What exactly does the line do while ABEN is set and no frame came (fact 7): transmit at a
  detector clock, or something else? The owner's next card boot with the fix tells whether
  clearing ABEN is enough.
