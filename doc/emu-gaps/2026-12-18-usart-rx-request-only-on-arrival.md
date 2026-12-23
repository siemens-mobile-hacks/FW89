# USART RX requests come only when a byte arrives, so a late stock handler leaves bytes behind

- Phones: cx70 (SGOLD stocks, PMB8875); the S65 and S66 stocks share the platform but abort first
- Status: open, seen in the source of 631b8405c5. The hardware's behaviour is inferred from the
  stock's handler, not measured

## What happens

CX70v56 at a fixed speed (`AT+IPR=460800`, also 230400) answers the first commands at once. After a
while each answer is held back until the next line arrives, and a sieobex PUT stops after about 18 s
with an OBEX response timeout (three of three runs at 460800, one at 230400). At 115200 with
autobauding the same push completes.
[trace-excerpt.log](2026-12-18-usart-rx-request-only-on-arrival.assets/trace-excerpt.log) shows why:

- The stock's RX handler (ICR RX at PC A125EAD8, FSTAT and RXB at A125EB48/A125EB2C) reads exactly
  one byte per RX request.
- When the first request of a burst is taken late, the FIFO already holds 3 bytes. The handler reads
  one and leaves 2.
- The emulator raises RX again only when the next byte arrives (`usart_receive_complete`). Reading
  RXB raises nothing unless RXFCON.RXTMEN is set, and the stock runs RXFCON 0x101 (RXFEN, RXFITL 1).
  The FIFO stays 2 bytes behind for the rest of the line.
- The timeout request comes (ICR TMO at A125F8BC), but that handler reads nothing. The line's last 2
  bytes (`?` and CR) stay until the next line's first byte raises RX.

The first request is late only when the guest runs slowly against virtual time: under a trace, or
with other jobs on the host. sieobex's `tests/hw/stock-s66.sh` on the CX70 then steps its speed
down, misses `AT^SQWE=3`, or leaves the phone in OBEX mode because the last two `+` of the escape
stayed in the FIFO.

## What should happen

A stock that reads one byte per request works only if the request comes again while the FIFO still
holds RXFITL bytes or more. Otherwise any interrupt latency of two characters (43 µs at 460800)
would strand bytes. The Siemens PC suites used OBEX at 460800, so the hardware must work with this
handler. No datasheet line for the PMB8875 USART's RX request in non-transparent FIFO mode is at
hand.

## Minimal reproducer

```
tools/emu/emu.py start rx --device siemens-cx70 --flash <copy of CX70v56> --serial --trace-io USART0 --trace-time
tools/emu/emu.py wait rx --seconds 15
doc/emu-gaps/2026-12-18-usart-rx-request-only-on-arrival.assets/reproduce.py rx 460800
# from the second long command on, every other answer takes 5.00 s (it comes with the next line)
tools/emu/emu.py stop rx
```

## Effect on FW89

FW89's own driver reads until the FIFO is empty. sieobex's transfer speed on stock SGOLD phones
can't be checked in the emulator, only on a phone.
