# The host side of the serial port has no speed: a host and phone at different speeds still talk

- Phone(s): every phone (USART0 through any chardev: the bridge's pty and sockets, tcp, unix)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the host side still has no speed (source). Filed on /workspace/pmb887x-emu,
  commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu (qemu/hw/arm/pmb887x/usart.c,
  `usart_uart_receive`)
- Found by: fw89-obex-speed
- Status: open

## What happens
- The emulator paces the phone's side at the speed BG and FDV give: TX and RX frames take their
  time in virtual time.
- Bytes from the host arrive as `UART_BAUD_AUTO`, so `usart_uart_receive` skips its rate check
  (5 %, then FE). A pty's termios speed and a socket carry no speed at all.
- After `AT+IPR=921600` the phone runs at 921600, and a host still "at 115200" goes on talking to
  it without one framing error.
- Autobauding is modelled with a fixed `USART_AUTOBAUD_RATE` of 115200, whatever the host sends.

## What should happen
At different speeds the phone receives garbage, framing errors and breaks, and the host receives
garbage. Examples:
- On the stock, a command sent within about 20 ms of the switch arrives garbled
  (hw/usart-speed.md fact 7). In the emulator that comes from the autobaud window, not from the
  speeds.
- The owner's S66 cable works at 460800 and not at 921600.
- Autobauding on hardware measures the host's rate (bsp `unit/usart/autobaud.c`, up to 230400).

## Minimal reproducer
```
tools/emu/emu.py start spd --device siemens-el71 --flash <copy of EL71v45> --serial
tools/emu/emu.py wait spd --seconds 20
tools/emu/emu.py serial spd --send 'AT+IPR=921600\r' --expect OK
tools/emu/emu.py serial spd --send 'AT+IPR?\r' --expect '\+IPR: 921600'
# answered: the bridge's side has no speed, so nothing tells 921600 from 115200
tools/emu/emu.py stop spd
```

## Effect on FW89
None of these can be made in the emulator:
- a switch the cable can't carry;
- FW89's fallback after input that makes no sense at the new speed;
- sieobex stepping down after a failed confirm;
- a stock phone left deaf at a speed.

They are covered by host tests instead: lib/obex's test_obex feeds the link noise at the new
speed, and sieobex's unit tests use a fake phone with a cable limit. The emulator test
(test/emu/obex_speed_test.py) checks the fallback with silence. Transfer times in the emulator
reflect the phone's side only.
