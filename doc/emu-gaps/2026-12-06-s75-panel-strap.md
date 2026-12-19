# S75: the panel module's strap on DIF_CS1 reads low in every step

- Phone(s): s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the panel strap is still not modelled (DIF_CS1 reads low; source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task H1 (first hardware run)
- Status: open

## What happens

The stock S75 firmware tells its panels apart by a strap: with DIF_CS1 (GPIO 26) as an input
it drives DIF_CD (25) and DIF_D0 (24) and reads CS1 three times
([../hw/display.md](../hw/display.md) fact 40). In the emulator CS1 reads 0 in all three steps
(strap 000). The stock S75 v40 and v47 then log "Unknown display detected" and fall back to the
SSD1286, which is also the emulator's panel, so the picture is right for the wrong reason.

## What should happen

For the emulated SSD1286 module CS1 should read 1 in all three steps (strap 111), the value the
stock firmware takes as "ALPS_SOLOMON_SSD1286". The evidence is the stock firmware's decision
(fact 40), not a measurement: no real S75's strap value is known yet (the next hardware run logs
it, `display: panel strap abc: …`).

## Minimal reproducer

```sh
FW89_FULLFLASH_S75=… python3 test/emu/display_test.py --board s75
# panel: ssd1286 132x176 id 0x0000 unread detected unknown
# serial.log: display: panel strap 000: unknown, ssd1286 as in stock
FW89_FULLFLASH_S75=… python3 tools/emu/haltest.py --board s75 --suite dif   # "strap 0"
```

The stock firmware's own decision shows in a `--trace-io GPIO` run of an S75 fullflash: the pin
writes of fact 40 at 0.92–1.00 s and no further panel-specific branch.

## Effect on FW89

FW89 follows the stock decision (unknown → SSD1286 with a warning), so the S75 tests run on the
fallback path only; the SSD1286 path (strap 111) and the refusal of the LR38826A (a = 0, b = 1)
and PCF8882 (a = 0, b = 0, c = 1) are covered by the host test `test_panel_detect` only.
