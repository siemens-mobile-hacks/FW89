# Memory card: a written block is programmed at once, the card is never busy

- Phones: el71, s75
- Status: open, seen in the source of 631b8405c5

## What happens

QEMU's card (`qemu/hw/sd/sd.c`) writes a block to the image as its last byte arrives and goes
straight from "programming" back to "transfer". The MCI model ends each sent block after the CRC and
the CRC status token and raises DATABLOCKEND/DATAEND; nothing holds DAT0 low afterwards. The first
CMD13 after a write already answers READY_FOR_DATA in the transfer state, and a CMD12 that stops a
multiple-block write (R1b) is never followed by busy.

## What should happen

A real card holds DAT0 low while it programs, and CMD13 reports state 7 without READY_FOR_DATA until
it is done: typically 0.5–5 ms per block or per multiple-block write, up to 250 ms (standard
capacity) or 500 ms (SDHC) by the SD specification. The stock polls CMD13 after every write until
READY_FOR_DATA and state transfer ([../hw/mmci.md](../hw/mmci.md) fact 18).

## Minimal reproducer

```sh
.venv/bin/python test/fixtures/card/gen.py image tmp/card.img
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite mmci --sdcard tmp/card.img
# ok … - mmci: card is back in TRAN after the write   (the first CMD13 already says ready)
```

## Effect on FW89

`platform/sd`'s wait for the end of programming (CMD13 polling, 1 s limit, "card gone" after three
silent polls) runs one iteration in the emulator. Write throughput measured there is the bus rate
only.
