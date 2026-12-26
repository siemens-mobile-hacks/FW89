# S75: no board with the Sharp LR38826A panel

- Phones: s75
- Status: open, seen in the source of 4338c1f979

## What happens

The emulator's S75 has the PCF8882 panel only. Its `lr38826` model can't take the panel's place: a board
file that extends `siemens-s75` with `[peripheral.LCD0] type = "lr38826"` ends with
`Device 'LCD0' has no property 'id'` (`hwdb/board/include/mixins/siemens-x75-w218x.toml`).

The model (`qemu/hw/lcd/lr38826/lr38826.c`) also handles window registers 08–0B and cursor 06/07,
while the S75's LR38826A uses 12/15, 13/16 and 14/17.

## What should happen

An S75 with the LR38826A gives a/b 01 and strap 010, and has the window and cursor registers of
[../hw/s75-s68-panels.md](../hw/s75-s68-panels.md).

## Minimal reproducer

```sh
cat >tmp/lr38826.toml <<TOML
[board]
extends = "$(realpath --relative-to=tmp /workspace/pmb887x-emu-latest)/hwdb/board/siemens-s75.toml"
[peripheral.LCD0]
type = "lr38826"
TOML
python3 tools/emu/emu.py start gap-lr38826 --battery 0 --device "$PWD/tmp/lr38826.toml" --flash <S75 debug fullflash>
```

## Effect on FW89

The Sharp module's detection, commands and frames can't be validated in the emulator. The PCF8882
module's can: FW89 reads strap 001 through the W2182.
