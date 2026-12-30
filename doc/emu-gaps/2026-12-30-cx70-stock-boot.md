# CX70 v56 stock stalls before display or radio initialization

- Phones: CX70
- Status: open, reproduced on 5ce5b26bc7 (qemu 09e814446e, hwdb 6f8befb)

## What happens

With the CX70 v56 fullflash, all four samples below have `R15=a0837480`. That instruction is
in a loop polling two words. The trace contains no display interface or DSP operations. The
processor also stays there with DISPLAY_CS1 low and no SIM, the setup for the panel comparison.
The reason the poll never completes is unknown.

## What should happen

Stock should initialize the display and start the radio. Panel 26 was seen on a physical CX70
and the stock panel probe is at A11A8F38 in [the panel notes](../hw/sgold-small-panels.md).
The [PMB6270 uplink measurement](2026-12-27-gsm-pmb627x-uplink-delay.md) also recorded access
bursts from CX70 v56 in the emulator.

## Minimal reproducer

Use the unmodified stock fullflash with the normal device profile.

```sh
python3 tools/emu/emu.py start cx70-boot --device siemens-cx70 --flash "$FW89_FULLFLASH_CX70" \
    --serial --accessory none --trace-io DIF,DSP,TPU,SCU --trace-time
for s in 1 2 3 6; do
    python3 tools/emu/emu.py wait cx70-boot --seconds "$s"
    python3 tools/emu/emu.py mon cx70-boot info registers | grep 'R15='
done
python3 tools/emu/emu.py stop cx70-boot
```

## Effect on FW89

The `cx70-low` case in `sgold-panels` stops before starting FW89 because the reference has
no panel commands. The other 21 cases pass. In `sgold-rf-cx70`, FW89 registers but stock sends
nothing in 70 guest seconds, so its radio sequence cannot be compared.
