# Serial input waits while the UART has no clock, instead of being lost

- Phones: all (USART0 through any chardev)
- Status: open, seen in the source of qemu 0a9c588e71 (`hw/char/uart-chardev.c`, `hw/ifx/usart/usart.c`)

## What happens

- `uart_chardev_accept_input()` paces the PC's characters by the phone's own frame time. While the USART
  has no clock (SCCU sleep, CLC off) that time is 0 and the character waits; it arrives whole when the
  clock is back.
- A character being sent when the clock changes or stops is finished with its old value.
- AC_RX's pin level is the accessory's fixed one. It doesn't follow the characters.

## What should happen

A PC doesn't wait. Its characters are lost while the clock is off, one half received at the wake-up is
damaged, and one being sent is cut. On the owner's EL71 the console's lines came with bytes missing or
replaced around each sleep. AC_RX reads low during the low bits of a character.

## Minimal reproducer

```
tools/emu/emu.py start gap --device siemens-el71 --flash <FW89 debug flash> --serial --accessory none
tools/emu/emu.py serial gap --send 'fw89 radio off\r' --expect 'radio: off'
tools/emu/emu.py wait gap --seconds 10
tools/emu/emu.py serial gap --send 'fw89 sleep\r' --expect 'sleeps='   # every character arrives
tools/emu/emu.py stop gap
```

## Effect on FW89

A phone that sleeps during a PC's session works in the emulator and fails on the desk.
`test/emu/obex_session_test.py` therefore counts the sleeps during a session instead.
