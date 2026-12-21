# S66 RAM emulator remains alive after a D1094 power-off write

- Phone(s): S66
- Emulator: /workspace/pmb887x-emu-latest, dd0ab6e4fe, build/qemu-install/bin/qemu-system-arm
- Found by: FW89 GLM review follow-up on 1841015e
- Status: open

## What happens

Two consecutive RAM runs with a Cingular S66 image passed the application screens, idle
backlight check, shutdown cancellation and shutdown confirmation. The serial log reached
`ui: sync`, `power: flash writes stopped` and `power: off`. In the second run the trace recorded
the following write at 140.516 emulated seconds, then ended with a CPU register dump.

```
[PMIC] WRITE[1] 0E: 14 (PMIC_POWER): WDT_TIME(3S) | POWEROFF | UNK_4
CPU Exit (CPU 0)
```

The launcher PID still existed at the end of the 20-second exit check. It was sleeping in the
second run. Both runs were concurrent with other builds. The trace alone does not identify
whether QEMU or the launcher was waiting. The test stopped the instance during cleanup.

## What should happen

The launcher should terminate after the model cuts power. The S66 flash acceptance test
observed that behavior with the same emulator and stock input. This is an emulator lifecycle
expectation. No timing claim about physical hardware is inferred.

## Reproduce

With the usual S66 fullflash configured, use the default emulator and run

```sh
python3 tools/fw89.py build --board sgold-132x176 --ram
python3 test/emu/sgold_full.py --board s66 --ram --no-build --name s66-ram-off
```

Compare the PMIC write in `build/run/s66-ram-off/trace.log` with the launcher PID in
`build/run/s66-ram-off/pid` before the test cleans up. The observed failure was
`the emulator kept running after the switch-off request`.
