# The S1D13716's register number is ORed, never replaced

- Phones: cx65, cx70, m65, sl65, c65, c6v, c72, c75, me75, cf75
- Status: open, seen in the source of 4338c1f979

## What happens

After command 40, `s1d13716_transfer()` (`qemu/hw/gpu/s1d13716/s1d13716.c`) does `s->reg |= in` for both bytes and nothing
clears `reg`. After a few accesses every one of them goes to register FFFF or near it, for the stock and for FW89.

## What should happen

The two bytes after command 40 are the register's number (CX65v50 A128D8E8 writes them before every access).

## Minimal reproducer

Select register 0001, write 55; select 0002, write AA; select 0001 and read: it gives AA, from register 0003.

## Effect on FW89

What the chip's registers read back says nothing: the memory card's start and the camera's detection behind this
chip can't be tested. The panel's bypass doesn't use the registers.
