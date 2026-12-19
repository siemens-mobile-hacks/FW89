# Memory card: a written block is programmed at once, the card is never busy

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `hw/sd/sd.c` unchanged: writes still program at once. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T3.4
- Status: open

## What happens

QEMU's card (`qemu/hw/sd/sd.c`, `sd_write_byte`, CMD24 and CMD25 at lines 2718–2760) writes a
block to the image as its last byte arrives and goes straight from "programming" back to
"transfer" ("Bzzzzzzztt .... Operation complete"). The MCI model (`qemu/hw/arm/pmb887x/mci.c`,
`mci_send_word`, lines 461–475) ends each sent block after the CRC and the 8-cycle CRC status
token, then raises DATABLOCKEND/DATAEND; nothing holds DAT0 low afterwards. So the first CMD13
after a write already answers READY_FOR_DATA in the transfer state, and a CMD12 that stops a
multiple-block write (R1b) is never followed by busy.

## What should happen

A real card holds DAT0 low (busy) while it programs, and CMD13 reports the "programming" state
(7) without READY_FOR_DATA until it is done: typically 0.5–5 ms per block or per multiple-block
write, up to 250 ms (standard capacity) or 500 ms (SDHC) by the SD specification. The stock
firmware polls CMD13 after every write until READY_FOR_DATA and state transfer
([../hw/mmci.md](../hw/mmci.md) fact 18), which only makes sense because of that.

## Minimal reproducer

```sh
.venv/bin/python test/fixtures/card/gen.py image tmp/card.img
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite mmci --sdcard tmp/card.img
# ok … - mmci: card is back in TRAN after the write   (the first CMD13 already says ready)
```

## Effect on FW89

`platform/sd`'s wait for the end of programming (CMD13 polling, 1 s limit, "card gone" after three
silent polls) runs one iteration in the emulator; its longer paths are untested until hardware
(T7.4). Write throughput measured in the emulator is the bus rate only. Not worked around (D13).
