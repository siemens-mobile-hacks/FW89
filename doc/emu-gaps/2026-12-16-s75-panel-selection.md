# S75 alternate LCD models return the same strap as the default

- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the panel profiles still read strap 000 (source).

Open, pmb887x-emu 9c9b5764b5, build-fresh/pmb887x-emu. Reproduced with
the installed 05095e97 debug image on a disposable S75v40 fullflash copy.

## Reproduce

From a worktree in /workspace/FW89-wt, set FLASH to a disposable installed
S75 flash image. Run once per panel with the serial console attached.

```sh
for panel in pcf8882 lr38826; do
    cat >"tmp/$panel.toml" <<EOF
[board]
extends = "../../../pmb887x-emu/bsp/lib/data/board/siemens-s75.toml"
[peripheral.LCD0]
type = "$panel"
EOF
    name="$(basename "$PWD")-$panel"
    python3 tools/emu/emu.py start "$name" --device "$PWD/tmp/$panel.toml" --flash "$FLASH" --serial
    python3 tools/emu/emu.py serial "$name" --expect 'display: panel strap' --timeout 45
    python3 tools/emu/emu.py stop "$name"
done
```

Both runs reported W2182 power-up -110, ID zero, then
`display: panel strap 000: unknown, ssd1286 as in stock`.
The S75 PCF8882 handset instead reports W2182 574B1002, a/b 00,
flash LED held off and strap 001. Sharp should give a/b 01 and strap 010.
The emulator cannot validate detection, the W2182 bypass, backlight enable
or frames on either alternate module. See [stock evidence](../hw/s75-s68-panels.md),
[missing W2182](2026-12-06-s75-w2182-missing.md) and
[direct strap](2026-12-06-s75-panel-strap.md).

The emulator's lr38826 model also handles window registers 08–0B and
cursor 06/07, while the S75 LR38826A uses 12/15, 13/16 and 14/17.
This is a source comparison. The strap failure prevents reaching those
writes in a normal boot. No firmware override or emulator change was made.
