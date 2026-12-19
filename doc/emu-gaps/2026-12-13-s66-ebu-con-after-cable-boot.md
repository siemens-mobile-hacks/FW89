# S66: EBU_CON after the cable boot is 00000068 on the phone, 00000000 in the emulator

- Phone(s): s66
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: no EBU or boot ROM change for it since it was filed (source). Filed on
  /workspace/pmb887x-emu-bt, commit b843c39334 (qemu 650b85d36e, bsp 7a6bccba5d), binary
  /workspace/pmb887x-emu-bt/build/pmb887x-emu
- Found by: S66 RAM hardware sessions (`FW89-hw/logs/s66-music.log`, `s66-keys-before-after.log`,
  `s66-diag-1.log`)
- Status: open (guard relaxed in FW89, see doc/hw/sgold-s66-clocks.md)

## What happens

`hal_s66_ram_ready()` (hal/src/boot/sgold.c) reads EBU_CON (F0000010) after the BootROM and bsp
preloader have loaded the payload. The owner's S66 (hwid 333) reports `ebu!00000068` on every
cable boot. The emulator reports 0, and all other checked CGU, EBU and SDRAM values match the
phone. FW89 switches to 104 MHz only when EBU_CON is 0. On the phone it therefore keeps the
26 MHz cable clock and Settings offers no faster speed. The emulator reaches 104 MHz.

## What should happen

The emulator should present the EBU_CON value that the BootROM and preloader leave on real
hardware, or document the difference. Evidence: the three hardware logs above. Which of the
BootROM, the preloader or reset state sets 0x68 is unknown. The stock firmware writes EBU_CON at
PC 00087148 (doc/hw/sgold-s66-clocks.md), so the cable-boot value is not the stock one.

## Minimal reproducer

```sh
python3 test/emu/sgold_audio.py --board s66 --name s66-ebu --ram --no-build
grep -a 'S66 cs0' build/run/s66-ebu/*.log    # emulator: ebu=00000000, phone: ebu!00000068
```

## Effect on FW89

- Emulator S66 RAM runs use 104 MHz, but the handset stays at 26 MHz. Real-time playback of
  44.1/48 kHz stereo files and the clock menu can't be judged from the emulator.
- FW89 now accepts EBU_CON values with SDCMSEL and BUSCLK clear. The emulator still cannot test the handset value without a test-only preset.
