# The EL71 memory-card boot hangs on the phone after FW89's banner; the emulator boots on

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the owner's EL71 card-boot log of 2026-12-11 (FW89 f108682)
- Status: closed 2026-12-12: not an emulator gap. The test card was SDSC; on an SDHC card
  image the emulator shows the phone's fault (Resolution, below)

## What happens

On the owner's EL71 (EL71v45, FW89-hw's card-boot `.vkp`, Evgr's patch 10541 "SDHC support") the
stock loads `fw89.img` from the card and hands over. The console shows only:

```
FW89 f1086826 board=el71 hwid=408 cpu=208 os=nuttx ram-boot (FFS read-write)
flash: cs0 64 MiB by id (e59f00f8 050c32c1 00000000)
flash id: cs0 0089:887e cfi 0200 64 MiB, cs2 none
```

and then nothing; the screen keeps the BenQ-Siemens logo with the backlight off. The S75's card
boot prints `tick: GPTU0 … Hz against the STM` next, and so does a cable RAM boot of the same
EL71. The lines up to there are polled UART writes, and so is every syslog line before the
console driver is registered (`fw89_syslog.c`, `pmb887x_serial.c` `up_putc`), so nothing was
buffered: FW89 stopped between the `flash id:` line and the `tick:` line, that is in
`pmb887x_fiq_init()`, NuttX's heap, file system and IRQ set-up, or `measure_gptu_hz()` (which
waited for an STM step without a bound).

The same flash in the emulator (EL71v45 + the card-boot `.vkp` + 10541, card with the same
payload) boots through: `test/emu/sdboot_test.py --board el71` passes, `tick: GPTU0 26000000 Hz
against the STM` follows the `flash id:` line.

## What should happen

The emulator should run into the same stop as the phone. What it doesn't model, of what this
path depends on (none of it is proven to be the cause):

- **The flash part.** The owner's EL71 has 0089:887E (an Intel/Numonyx M18 part), the emulator's
  EL71 an ST M58PR512LE (0020:8819). The patch's stage3 writes the ST part's reset read
  configuration (0xF907, asynchronous reads) to whichever part is fitted.
- **SDRAM self-refresh** around the patch's and FW89's clock switches
  ([2026-12-10-sdram-self-refresh.md](2026-12-10-sdram-self-refresh.md)).
- **Bus timing of a live stock state:** in the emulator the stock's last card read (DMA channel 1)
  has finished before the hand-over; on the phone, with a real card and the SDHC patch's driver,
  a transfer can still be pending behind the gated DMA clock (FW89 `doc/hw/boot-handover.md`
  fact 28).
- **PMIC watchdog timing** (not modelled, FW89-hw `vkp/NOTES.md` "Watchdog").
- **TLB and cache lockdown** (QEMU ignores CP15 c9/c10 lockdown); checked in the stock code: it
  locks nothing (FW89 `doc/hw/boot-handover.md` fact 31).

## Minimal reproducer

In a FW89 worktree, with the ram-debug payload built (`tools/fw89.py build --board el71 --ram
--debug`):

```sh
python3 /workspace/FW89-hw/vkp/build.py apply /workspace/FW89-hw/sdcard/el71/EL71v45-fw89-sdboot.vkp \
    /workspace/es89/EL71v45.bin tmp/el71-sdboot.bin
# then patch 10541 (the owner's copy, never committed) onto tmp/el71-sdboot.bin with any V_Klay
# applier, giving tmp/el71-sdboot-10541.bin; build.py apply doesn't parse its new-only lines
# (#pragma enable old_equal_ff) or its 0x… words. It overlaps nothing of the card-boot patch.
.venv/bin/python test/emu/sdboot_test.py --board el71 --flash tmp/el71-sdboot-10541.bin --name ec-sd10541
```

Result 2026-12-11: PASS; `build/run/ec-sd10541/serial.log` has the `tick:` line after
`flash id: cs0 0020:8819 cfi 0200 64 MiB, cs2 none`.

## Effect on FW89

The cause can't be found or the fix confirmed in the emulator. FW89 now stops every DMA channel
at start, clears the stock's GPTU0 input selections, bounds the wait for the STM and prints a
`boot: …` line per step in debug builds (`PMB887X_MARK`), so the owner's next log shows where it
stops (FW89 `tmp/NEXT-el71-card.txt`, the kit's EL71 card note).

## Resolution (2026-12-12)

The emulator models SDHC cards (QEMU `hw/sd/sd.c`, above 2 GiB). The tests here used SDSC cards,
on which Evgr's patch 10541 takes the stock's addressing. On a 4 GiB card image
(`test/fixtures/card/gen.py image --mib 4096`, `fw89.img` copied in with `mcopy`), the same flash
(EL71v45 + the kit's card-boot `.vkp` + 10541) loads the image with the last 512 bytes of every
64 KiB zeroed, and FW89 d5cb7fe's check a prints the phone's line exactly
(`the page CRC table at +0068f650 is damaged (crc 804b283c want 9ac39c98)`). The cause is 10541
with the stock's split of long reads (FW89 `doc/hw/boot-handover.md` fact 36), so the f108682 hang
and the f0f2ed1 data abort fit it too: code with 512-byte holes. The card-boot patch of
2026-12-12 reads 32 KiB at a time; with it the same card boots (fact 40).

```sh
python3 test/fixtures/card/gen.py image tmp/sdhc4g.img --mib 4096
mcopy -i tmp/sdhc4g.img@@1M fw89.img ::fw89.img
python3 tools/emu/emu.py start NAME --device siemens-el71 --flash tmp/el71-sdboot-10541.bin \
    --serial --sdcard tmp/sdhc4g.img
```
