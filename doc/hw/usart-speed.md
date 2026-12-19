# Serial port speed changes on the stock firmware

## Summary

The stock phones of both families start USART0 autobauding and take a fixed speed for the data
cable from `AT+IPR=<n>`. The answer goes out at the old speed and the new speed follows about
44 ms later. The setting holds through an OBEX session (`AT^SQWE=3`). It goes back to autobauding
on the `+++` escape, a cable change, a restart, and an `AT^SQWE=0` that changes the mode from 2.
The stock never falls back by itself: a speed the cable can't carry leaves it deaf until the
cable is replugged or the phone restarts. No other speed command answers on the EL71. The BFB
speed frame can't be reached on a stock phone, because `AT^SBFB=1` puts it in BFC mode
([../obex.md](../obex.md)). Nothing in the stock firmware goes above 921600: AT, BFC and the CMUX
all set the port through one speed-code table that ends there, and the bootcore's service table
ends there too (facts 17-25). The rates service tools use above it (1228800, 1600000, 1625000,
3250000) belong to RAM loaders started through the boot mode. FW89 copies the stock's behaviour,
adds a fallback, and offers the stock NewSGold list plus faster speeds its 52 MHz clock makes;
[../obex.md](../obex.md#speed) describes FW89's side, D126 and D127 the decisions.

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

Facts 17-25 (2026-12-18, second pass): the EL71v45 functions were read in the es89 Ghidra project
(the analysed EL71 fullflash with a RAM image; names below are the project's). The S75v47 and S66
Ghidra projects couldn't be used: the S75v47 project folder is empty and no S75v47 dump is on
hand, and the Ghidra server is bound to the es89 project. Instead, copies of EL71v45, E71v45,
S75v40lg1, S75v52, S68v52, S66v34, S65v58, C65v56, C72v22, CF75v23 and SL65v53 were scanned
read-only for the speed constants (a script in the worktree's tmp/). `AT+IPR=<n>` above 921600
was sent to EL71v45 and CX70v56lg3 in the emulator, and the BFC set-speed command (node-sie-serial
`BFC`, channel 1 command 2 with the rate in ASCII) to EL71v45 after `AT^SBFB=1`.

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
| 17 | **Speed codes.** The port driver works in speed codes, not rates. `baud_rate_to_sdev_index` (A0540F80) maps 0 → 0 (autobaud), 1200 → 1, 2400 → 2, 4800 → 3, 9600 → 4, 19200 → 5, 38400 → 6, 115200 → 8, 200000 → 9, 230400 → 10, 400000 → 11, 460800 → 12, 526600 → 13, 614400 → 15, 737300 → 17, 812500 → 19, 921600 → 20, and **every other rate to 7 (57600)**. | el71 | es89 Ghidra, A0540F80 | from firmware code |
| 18 | **One divider table, ending at 921600.** The USART0 speed setter (A04C38DC, part of the `SetBaudRate` entry A053CDC4) turns code 0 into autobauding (`usart0_configure_baud_rate(1)`, A04C1864) and any other code into an (FDV, BG) pair from a table in RAM at A8D87720 (pointer at A04C3890), written to BG and FDV at A04C391C/A04C3924 and read back. At 26 MHz the pairs give fact 1's list: codes 1-8 FDV 0x16B with BG 959, 479, 239, 119, 59, 29, 19, 9; 9 (0xBD, 2) 199,951; 10 (0x16B, 4); 11 (0x17A, 2) 399,902; 12 (0x1B3, 2); 13 (0x14C, 1) 526,855; 15 (0x183, 1) 614,136; 17 (0x1D1, 1) 737,865; 19 (0, 1) 812,500; 20 (0x122, 0) 920,410. Codes 14, 16, 18 and everything after 20 are empty. | el71 | es89 Ghidra (RAM image), A04C38DC-A04C3950 | from firmware code |
| 19 | **The lists.** `GetBaudrateList` of USART0 (FUN_A053D980, in the `SApp_IO` table that FUN_A053D598 fills) returns the 18 entries of fact 1, 0 to 921600; `AT+IPR=?` gets them through `GetAvailableSpeedsForAT` (A08C2972) → FUN_A0965C04. USART1 has the same pair (FUN_A053E5EC opens it, FUN_A053E3CC and FUN_A053E074 set its speed through the same code table). | el71 | es89 Ghidra | from firmware code |
| 20 | **Every port user goes through it.** The `SDEV_USART0` methods (FUN_A053D598: `OpenIO` FUN_A053D428, `ChangeComHandle` FUN_A053D184) and the `SetBaudRate` entry call `baud_rate_to_sdev_index`; the AT interpreter, BFC (`bfc_connect`, A053EED8, connects the serial device to the BFC handler with `ConnSDevSApp`) and the CMUX layer (FUN_A04C94CC, "Set baudrate failed", its own code table at A081EADC) all set the port through them. So no stock application can set a rate that fact 18 doesn't have. | el71 | es89 Ghidra | from firmware code (BFC's own set-speed handler wasn't located; fact 22 covers its behaviour) |
| 21 | **AT refuses everything above.** `AT+IPR=1228800`, `1500000`, `1600000`, `1625000` and `3250000` are ERROR on the EL71, `AT+IPR=921600`, `1228800` and `1625000` on the CX70; `AT+IPR?` stays 0. | el71, cx70 | emulator probe runs 2026-12-18 | verified (emulated) |
| 22 | **BFC refuses them too.** After `AT^SBFB=1`, the BFC set-speed command answers `02 EE` (refused) to 12345 and `02 EE EE` to 1228800, 1625000 and 3250000, and echoes 921600 (`02` + "921600", accepted). Fact 17's fallback to 57600 is therefore not reachable through BFC with these rates. Whether the phone then runs at 921600 can't be seen in the emulator ([../emu-gaps/2026-12-18-host-serial-speed-not-modelled.md](../emu-gaps/2026-12-18-host-serial-speed-not-modelled.md)). BFC stays unusable for a PC tool that must not strand the phone (fact 15). | el71 | emulator run 2026-12-18 | verified (emulated) |
| 23 | **The bootcore's service table.** In the bootcore (A0000000-A001FFFF), the service command handler FUN_A00160A8 (case 8) and FUN_A0015EB0/FUN_A0015E30 check a requested rate with `is_baudrate_valid` (A0002044) against `usart_speeds` at A0016784: 115200, 921600, 460800, 406000, 230400, 203000, 101500, 57600, 28800, 19200, 9600. The same table is in every dump scanned (E71v45 A0016784, S75v40/S75v52 A0018C44, S68v52 A0015194, S66v34/S65v58 A0005F4C, C65v56 A0006224, C72v22 A00065C8, CF75v23 A000642C, SL65v53 A00063FC). It is reached only by the boot-mode handshake at power-on ([uart-boot.md](uart-boot.md) fact 21), not from a running phone. | el71; scan of 11 dumps | es89 Ghidra; dump scan | from firmware code |
| 24 | **No dump has a faster rate.** Each NewSGold dump (EL71v45, E71v45, S75v40, S75v52, S68v52) has fact 19's list twice (USART0 and USART1, e.g. EL71v45 A053DD18 and A053EDE4); the SGOLD dumps (S65v58, S66v34, C65v56, C72v22, CF75v23, SL65v53) have no 526600 next to 400000, as their shorter list says. None has 1228800, 1500000, 1600000, 1625000, 1843200, 2000000, 3000000 or 3250000 next to a speed constant. | 11 dumps | dump scan | from firmware data |
| 25 | **Where the service tools' rates come from.** node-sie-serial's `ChaosLoader` (a RAM loader started through the boot mode) has set-speed codes for 57600 to 3250000 (1228800 = 6, 1600000 and 1625000 = 7, 1500000 = 8, 3250000 = 9), and the bsp's preloader defaults to 1625000 ([uart-boot.md](uart-boot.md) facts 11, 16). They program the USART themselves; the stock firmware has no part in it. | — | node-sie-serial `src/ChaosLoader.ts`; uart-boot.md | from library code |
| 26 | **What the USART can make above 921600.** baud = FPI1 / 16 × FDV / 512 / (BG + 1). At the stock's 26 MHz the ceiling is 1,625,000 (BG 0, FDV 0): 1228800 (FDV 0x183, −0.04 %), 1500000 (0x1D9, +0.08 %), 1600000 (0x1F8, −0.02 %) and 1625000 (exact) are within reach, 2000000 and above are not. At FW89's 52 MHz the ceiling is 3,250,000: 1228800 (BG 1, FDV 0x183, −0.04 %), 1500000 (1, 0x1D9, +0.08 %), 1600000 (1, 0x1F8, −0.02 %), 1625000 (1, 0, exact), 2000000 (0, 0x13B, −0.02 %), 3000000 (0, 0x1D9, +0.08 %), 3250000 (0, 0, exact). | — | arithmetic (`hal_usart0_set_baud`) | from datasheet (arithmetic) |
| 27 | **What the adapters make.** An FTDI FT232R makes 3 MHz / n (n ≥ 2 in 1/8 steps, plus 2 and 3 MBd): 1500000, 2000000 and 3000000 exactly, 1228800 only as 1.2 or 1.263 MBd (−2.3 %, +2.8 %; unusable on the owner's S75, [uart-boot.md](uart-boot.md) fact 18), 1600000 and 1625000 only as 1.5 MBd, 3250000 only as 3 MBd. The owner's EL71 cable (PL2303) ran 1625000 ([../hardware-bringup.md](../hardware-bringup.md)). | s75, el71 | uart-boot.md facts 15-18; FTDI AN232B-05 | verified (hardware) for the rates named; the rest arithmetic |

## For FW89

- FW89 offers fact 1's NewSGold list on both families, then 1228800, 1500000, 1625000, 2000000,
  3000000 and 3250000 (D127): fact 26's rates at its 52 MHz clock, picked so that every common
  adapter has some of them (fact 27). Its dividers are in [../obex.md](../obex.md#speed).
- FW89 answers first and switches after its answer has drained, as in fact 4.
- FW89 has a fallback the stock lacks (fact 14), for the console's sake: input that makes no
  sense within 3 s, the escape, `AT^SQWE=0` from mode 2, and the cable (D126).
- A PC tool can't take a stock phone above 921600 (facts 18-22). sieobex doesn't use BFC.
