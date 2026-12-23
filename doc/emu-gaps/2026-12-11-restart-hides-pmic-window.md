# An SCU reset resets the PMIC and every other emulated block

- Phones: el71, s75, s68
- Status: open, seen in the source of 631b8405c5

## What happens

A write of SCU_RST_CON with ENDINIT clear resets the whole emulated machine
(`qemu_system_reset_request`): CGU, EBU, GPIO, the flash, the CPU and the PMIC, whose reset deletes
its watchdog timer (`d1094xx_reset`). The PM_WADOG window therefore can't trip across a restart.

## What should happen

1. The PMIC isn't reset by an SCU reset. It switches the phone off (TURNOFF_REASON bit 2, "watchdog
   min", [../hw/pmic.md](../hw/pmic.md) fact 20) when PM_WADOG changes sooner than its window's
   minimum after the previous change. An edge at the reset (the pin going tristate while high)
   followed by the firmware's take-over edge 0.12 s later breaks that minimum.
2. Which blocks a real RST_CON reset resets isn't known. The stock puts the clocks on the oscillator
   and the flash window back to asynchronous slow timing before it resets
   ([../hw/watchdog.md](../hw/watchdog.md) facts 29–30), as if it couldn't rely on the reset for
   that. A bare-metal test on a phone would settle it: write CGU_CON1 to a PLL setting, reset
   through RST_CON, read CGU_CON1 in a payload loaded again by boot.sh.

## Minimal reproducer

Make `hal_scu_reset()` write SCU_RST_CON without the stock's preparation and run
`python3 test/emu/restart_test.py --board el71 --mode ram`. The boot ROM, the bootcore and the stock
run again although the CPU was at 208 MHz, the EBU on the PLL and PM_WADOG anywhere in its cycle;
only the test's sequence checks fail (no RF_CLK, BUSCON/BUSAP or CGU_CON1–3 = 0 writes).

## Effect on FW89

The emulator can't show whether *Restart* works on a phone. `test/emu/restart_test.py` checks
instead that FW89 writes the stock's restart sequence (watchdog.md facts 27–31) before SCU_RST_CON.
