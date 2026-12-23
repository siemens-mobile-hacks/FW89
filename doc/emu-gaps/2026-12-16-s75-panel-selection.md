# S75: the other panel models return the same strap as the default

- Phones: s75
- Status: open, seen in the source of 631b8405c5

## What happens

With the board's LCD0 replaced by `pcf8882` or `lr38826`, FW89 logs W2182 power-up −110, ID zero,
then `display: panel strap 000: unknown, ssd1286 as in stock`.

The emulator's `lr38826` model also handles window registers 08–0B and cursor 06/07, while the S75's
LR38826A uses 12/15, 13/16 and 14/17 (a source comparison: the strap keeps a normal boot from
reaching those writes).

## What should happen

The S75's PCF8882 phone reports W2182 574B1002, a/b 00, the flash LED held off and strap 001. The
Sharp LR38826A should give a/b 01 and strap 010
([../hw/s75-s68-panels.md](../hw/s75-s68-panels.md)).

## Minimal reproducer

```sh
for panel in pcf8882 lr38826; do
    cat >"tmp/$panel.toml" <<TOML
[board]
extends = "/workspace/pmb887x-emu-latest/hwdb/board/siemens-s75.toml"
[peripheral.LCD0]
type = "$panel"
TOML
    python3 tools/emu/emu.py start "gap-$panel" --device "$PWD/tmp/$panel.toml" --flash <S75 debug fullflash> --serial
    python3 tools/emu/emu.py serial "gap-$panel" --expect 'display: panel strap' --timeout 45
    python3 tools/emu/emu.py stop "gap-$panel"
done
```

## Effect on FW89

Detection, the W2182 bypass, the backlight enable and frames on either alternate module can't be
validated in the emulator. See also
[2026-12-06-s75-w2182-missing.md](2026-12-06-s75-w2182-missing.md) and
[2026-12-06-s75-panel-strap.md](2026-12-06-s75-panel-strap.md).
