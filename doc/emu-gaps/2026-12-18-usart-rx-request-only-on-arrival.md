# USART RX requests come only when a byte arrives, so a late stock handler leaves bytes behind

- Phone(s): cx70 (SGOLD stocks, PMB8875); the S65 and S66 stocks share the platform but abort
  first ([2026-12-18-s65-s66-stock-data-abort.md](2026-12-18-s65-s66-stock-data-abort.md))
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the USART's RX request is still raised only on arrival (source). Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu
  (qemu/hw/arm/pmb887x/usart.c)
- Found by: fw89-obex-speed (sieobex speed negotiation against stock firmware)
- Status: open; hardware behaviour inferred from the stock's handler, not measured

## What happens
CX70v56 at a fixed speed (`AT+IPR=460800`, also 230400) answers the first commands at once.
After a while, each answer is held back until the next line arrives. A sieobex PUT stops after
about 18 s with an OBEX response timeout (three of three runs at 460800, one at 230400). At
115200 with autobauding (IPR 0) the same push completes.

The trace (assets/trace-excerpt.log) shows why:
- The stock's RX handler (ICR RX at PC A125EAD8, FSTAT and RXB at A125EB48/A125EB2C) reads
  exactly one byte per RX request.
- When the first request of a burst is taken late, the FIFO already holds 3 bytes (FSTAT RXFFL 3).
  The handler reads one and leaves 2.
- The emulator raises RX again only when the next byte arrives (`usart_receive_complete`).
  Reading RXB raises nothing unless RXFCON.RXTMEN is set, and the stock runs RXFCON 0x101
  (RXFEN, RXFITL 1). So the FIFO stays 2 bytes behind for the rest of the line.
- The line's last 2 bytes (`?` and CR) stay in the FIFO.
- The timeout request does come (ICR TMO at A125F8BC), but that handler reads nothing.
- The command is complete only when the next line's first byte raises RX (5 s later in the
  excerpt).

The first request is late only when the guest runs slowly against virtual time: under the trace,
or with other jobs on the host. That's why the reproducer below uses `--trace-io`.

With other emulators on the host (load 7-10), the same delay reaches AT mode and the escape. Three
fresh-boot runs of sieobex's `tests/hw/stock-s66.sh` on the CX70 at 460800 showed it; the script
had passed twice earlier the same day at lower load. The symptoms:
- the long answer that confirms `AT+IPR=460800` came only with the next line, so the negotiation
  took the link for "short lines only" and stepped down;
- `AT^SQWE=3` at 460800 went unanswered for 10 s;
- after a complete session at 460800, the phone took no AT at any speed. Its last output was OBEX
  responses, so most likely the last two `+` of the `+++` escape stayed in the FIFO and the phone
  stayed in OBEX mode.
One run in three got through the transfer at 460800.

## What should happen
On hardware a stock that reads one byte per request works only if the request comes again while
the FIFO still holds RXFITL bytes or more (level-triggered, or re-raised after each RXB read).
Otherwise any interrupt latency of two characters (43 µs at 460800, during flash writes much
more) would strand bytes in the same way. The SGOLD stocks' OBEX at 460800 is the speed the
Siemens PC suites used, so the hardware must work with this handler. No datasheet line for the
PMB8875 USART's RX request in non-transparent FIFO mode is at hand. Evidence: the stock handler's
design (trace above); not measured on hardware.

## Minimal reproducer
```
tools/emu/emu.py start rx --device siemens-cx70 --flash <copy of CX70v56> --serial \
    --trace-io USART0 --trace-time
tools/emu/emu.py wait rx --seconds 15
doc/emu-gaps/2026-12-18-usart-rx-request-only-on-arrival.assets/reproduce.py rx 460800
# from the second long command on, every other answer takes 5.00 s (it comes with the next line)
tools/emu/emu.py stop rx
```

## Effect on FW89
FW89's own driver reads until the FIFO is empty, so FW89 is not affected. The cost is in testing:
sieobex's speed negotiation on stock SGOLD phones can't be checked in the emulator. The
negotiation itself works (the speed is set and the session opens at 460800); what fails is the
transfer after it. So no stock-SGOLD speed gain could be measured, and the owner checks it on the
S66 instead.
