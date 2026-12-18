# Serial port speed changes on the stock firmware

## Summary

The stock phones of both families start USART0 autobauding and take a fixed speed for the data
cable from `AT+IPR=<n>`. The answer goes out at the old speed and the new speed follows about
44 ms later. The setting holds through an OBEX session (`AT^SQWE=3`). It goes back to autobauding
on the `+++` escape, a cable change, a restart, and an `AT^SQWE=0` that changes the mode from 2.
The stock never falls back by itself: a speed the cable can't carry leaves it deaf until the
cable is replugged or the phone restarts. No other speed command answers on the EL71. The BFB
speed frame can't be reached on a stock phone, because `AT^SBFB=1` puts it in BFC mode
([../obex.md](../obex.md)). FW89 copies this behaviour, adds a fallback, and offers the same
lists; [../obex.md](../obex.md#speed) describes FW89's side and D126 the decision.

## How the facts were found

Copies of the stock fullflashes EL71v45, E71v45, S75v40lg1, S68v52 (NewSGold, PMB8876), S65v58,
S66v34 and CX70v56lg3 (SGOLD, PMB8875) were booted in pmb887x-emu (commit 2f6ddc8e2e, binary
build-fresh, 2026-12-18) with `tools/emu/emu.py start NAME --device siemens-<phone> --flash <copy>
--serial`. AT lines were written to `build/run/NAME/serial.pty`, with 0.3 s after each answer and
1 s after a switch. Switch timing comes from `--trace-io USART0 --trace-time` runs. Cable
changes were made with `emu.py mon NAME qom-set /machine/peripheral/IO_CONNECTOR accessory
none|data-cable`. Restarts are `--rw` copies, saved after 30 s and booted again. The S65 and
S66 stocks stop with a data abort about 10 s after boot in this emulator
([../emu-gaps/2026-12-18-s65-s66-stock-data-abort.md](../emu-gaps/2026-12-18-s65-s66-stock-data-abort.md)).
Their lists and first answers were read before the abort; CX70v56 (also PMB8875, the same
platform build) stands in for SGOLD everywhere else. No EGOLD phone could be run: pmb887x-emu
has PMB8875 and PMB8876 boards only, and no EGOLD dump is on hand.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **List.** `AT+IPR=?` answers `+IPR: (0,1200,2400,4800,9600,19200,38400,57600,115200,200000,230400,400000,460800,526600,614400,737300,812500,921600)` on NewSGold, and the same list up to 460800 on SGOLD. 0 means autobauding. | el71, e71, s75, s68; s65, s66, cx70 | probe runs 2026-12-18 | verified (emulated) |
| 2 | **Start.** After a start `AT+IPR?` is `+IPR: 0` and `AT^SQWE?` is `^SQWE: 2`. | all seven | probe runs | verified (emulated) |
| 3 | **Refusals.** `AT+IPR=12345` and `AT+IPR=1000000` are ERROR, as is `AT+IPR=921600` on the CX70. `AT+IPR=` is OK and changes nothing. On the EL71, `AT&V`, `AT+ICF?`, `AT+IFC?`, `AT+CBAUD=?` and `AT^SCFG=?` are ERROR: there is no other speed or framing command. | el71; cx70 | probe runs | verified (emulated) |
| 4 | **Switch timing (EL71v45).** After `AT+IPR=460800` the echo and `\r\nOK\r\n` go out and the transmitter drains. The stock then turns RX off and re-arms autobauding (BG 0, FDV 0xDA, ABCON = ABDETEN, WHBABCON = SETABEN, PCs A04C1944–A04C1964). About 44 ms later it clears ABEN and writes BG 5 (A04C1A28), RX back on, then BG 2 and FDV 0x1B3 (PCs A04C391C, A04C3924). | el71 | USART0 trace, 2026-12-18 (`AT+IPR=460800` drained at 6.364 s) | verified (emulated) |
| 5 | **Dividers.** The stock clocks USART0 at FPI1/2 = 26 MHz (CLC RMC 2). Its dividers are 115200 BG 9 / FDV 0x16B, 230400 BG 4 / FDV 0x16B, 460800 BG 2 / FDV 0x1B3 (460,205 baud) and 921600 BG 0 / FDV 0x122 (920,410 baud, −0.13 %). | el71, cx70 | USART0 traces (EL71 PC A04C391C/A04C3924; CX70 PCs in A1242xxx–A1243940) | verified (emulated) |
| 6 | **SGOLD switch.** CX70v56 writes the same dividers about 43 ms after its answer (BG 4 / FDV 0x16B for 230400 at PCs A1243938/A1243940). | cx70 | USART0 trace, 2026-12-18 (13.264 s) | verified (emulated) |
| 7 | **Too early.** While IPR is 0 the stock re-arms autobauding after every answer. A command sent less than about 20 ms after the switch arrived garbled (`\r\nA`, a lost `^` or `+`). A client has to wait after the answer; 100 ms and more always worked. | el71 | probe runs | verified (emulated) |
| 8 | **Session.** With `AT^SQWE=0`, `AT+IPR=460800`, `AT^SQWE=0`, `AT^SQWE=3`, the OBEX CONNECT is answered at 460800. No divider is written during the session. | el71, e71, s75, s68, cx70 | probe runs; EL71 USART0 trace | verified (emulated) |
| 9 | **`AT^SQWE=0` resets the speed only when it changes the mode.** From mode 2 (after a start or a cable change) it brings autobauding back (`+IPR: 0`). From mode 0 (after `+++` or an earlier `AT^SQWE=0`) the speed stays. | el71, e71, s75, s68, cx70 | probe runs | verified (emulated) |
| 10 | **Escape.** `+++` with the guards ends the session and re-arms autobauding: afterwards `+IPR: 0` and `^SQWE: 0`. | el71, e71, s75, s68, cx70 | probe runs; EL71 USART0 trace (escape at 10.433 s, autobauding at 11.33 s) | verified (emulated) |
| 11 | **ATZ and AT&F** keep the speed. | el71 | probe runs | verified (emulated) |
| 12 | **Not kept across a restart.** After a speed was set, the copy saved after 30 s (the stock had written about 238 KB to it) starts with `+IPR: 0`, `^SQWE: 2`. | el71, e71, s75, s68, cx70 | `--rw` copies booted again | verified (emulated) |
| 13 | **A cable change** (`accessory none`, then `data-cable`) brings back autobauding and mode 2: `+IPR: 0`, `^SQWE: 2`. | el71, e71, s75, s68, cx70 | probe runs with `qom-set` | verified (emulated) |
| 14 | **No way back of its own.** Only facts 9, 10, 12 and 13 leave a fixed speed. A phone switched to a speed its cable can't carry stays there until the cable is replugged or the phone restarts. | all | facts 9–13 | inference |
| 15 | **BFB/BFC.** `AT^SBFB=?` is `^SBFB: (0-3,5)`. `AT^SBFB=1` and `AT^SQWE=1` put the stock into BFC mode, which has its own speed change (node-sie-serial: 115200, 230400, 921600). There is no AT way back from BFC ([../obex.md](../obex.md)), so a PC tool that must not strand the phone can't use either path. | el71, s75 | probe runs; doc/obex.md | verified (emulated) |
| 16 | **Autobauding hardware.** The bsp's `unit/usart/autobaud.c` (validated on hardware) only covers the fixed standard rates up to 230400, from an 11.0592 MHz divider. A fixed speed above 230400 is therefore reached only through BG/FDV (facts 4–6). | — | bsp test | from bsp |

## For FW89

- The two lists (fact 1) are offered by family; FW89's own dividers at 52 MHz are in
  [../obex.md](../obex.md#speed).
- FW89 answers first and switches after its answer has drained, as in fact 4.
- FW89 has a fallback the stock lacks (fact 14), for the console's sake: input that makes no
  sense within 3 s, the escape, `AT^SQWE=0` from mode 2, and the cable (D126).
