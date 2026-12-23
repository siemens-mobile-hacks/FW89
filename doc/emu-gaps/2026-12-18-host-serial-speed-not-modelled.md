# The host side of the serial port has no speed: a host and phone at different speeds still talk

- Phones: all (USART0 through any chardev: the bridge's pty and sockets, tcp, unix)
- Status: open, seen in the source of 631b8405c5

## What happens

- The emulator paces the phone's side at the speed BG and FDV give.
- Bytes from the host arrive as `UART_BAUD_AUTO`, so the receive path skips its rate check. A pty's
  termios speed and a socket carry no speed. After `AT+IPR=921600` a host still "at 115200" goes on
  talking without a framing error.
- Autobauding finds a fixed `USART_AUTOBAUD_RATE` of 115200, whatever the host sends.

## What should happen

At different speeds both sides receive garbage, framing errors and breaks. On the stock a command
sent within about 20 ms of the switch arrives garbled ([../hw/usart-speed.md](../hw/usart-speed.md)
fact 7; in the emulator that comes from the autobaud window); the owner's S66 cable works at 460800
and not at 921600; autobauding on hardware measures the host's rate (bsp `unit/usart/autobaud.c`, up
to 230400).

## Minimal reproducer

```
tools/emu/emu.py start spd --device siemens-el71 --flash <copy of EL71v45> --serial
tools/emu/emu.py wait spd --seconds 20
tools/emu/emu.py serial spd --send 'AT+IPR=921600\r' --expect OK
tools/emu/emu.py serial spd --send 'AT+IPR?\r' --expect '\+IPR: 921600'   # answered
tools/emu/emu.py stop spd
```

## Effect on FW89

Not testable here: a switch the cable can't carry, the fallback after input that makes no sense at
the new speed, sieobex stepping down after a failed confirm, a stock phone left deaf at a speed.
Host tests cover them (lib/obex's `test_obex` feeds noise at the new speed, sieobex's unit tests use
a fake phone with a cable limit); `test/emu/obex_speed_test.py` checks the fallback with silence.
Transfer times in the emulator reflect the phone's side only.
