# S66: EBU_CON after the cable boot is 00000068 on the phone, 00000000 in the emulator

- Phones: s66
- Status: open, seen in the source of 631b8405c5

## What happens

After the boot ROM and the bsp preloader have loaded a payload, the emulator's EBU_CON (F0000010)
reads 0. All other checked CGU, EBU and SDRAM values match the phone.

## What should happen

The owner's S66 (hwid 333) reports 00000068 on every cable boot (three logged sessions). Which of
the boot ROM, the preloader or the reset state sets it isn't known. The stock writes EBU_CON at PC
00087148 ([../hw/sgold-s66-clocks.md](../hw/sgold-s66-clocks.md)), so the cable-boot value is not
the stock's.

## Minimal reproducer

```sh
python3 test/emu/sgold_audio.py --board s66 --name s66-ebu --ram --no-build
grep -a 'S66 cs0' build/run/s66-ebu/*.log    # emulator: ebu=00000000, phone: 00000068
```

## Effect on FW89

`hal_s66_ram_ready()` accepts EBU_CON values with SDCMSEL and BUSCLK clear, 68 included. The
emulator can't test the phone's value without a test-only preset.
