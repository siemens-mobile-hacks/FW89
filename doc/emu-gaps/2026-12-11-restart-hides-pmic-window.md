# SCU reset bypasses the PMIC window and resets every emulated block

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the PMIC's watchdog is modelled now (qemu 4d69f11d20), but an SCU_RST_CON
  restart still resets the whole machine and the PMIC with it (`d1094xx_reset` deletes the watchdog
  timer), so the window can't trip across a restart (source). Filed on /workspace/pmb887x-emu,
  commit ef7555cf19, binary build-fresh/pmb887x-emu
- Found by: the EL71 restart task (2026-12-11)
- Status: partly fixed upstream: the watchdog exists, but the restart resets it

## What happens

A write of SCU_RST_CON with ENDINIT clear resets the whole emulated machine
(`qemu_system_reset_request`), including CGU, EBU, GPIO, the flash and the CPU.
The boot ROM and bootcore run again. Two uncertainties remain for a real phone.

1. The PMIC window watchdog isn't modelled (known: [2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md)).
   An edge on PM_WADOG at the reset (the pin going tristate while high) followed by the firmware's
   take-over edge 0.12 s later breaks the window's minimum; the D1094 would switch the phone off.
2. Which blocks a real RST_CON reset resets is unknown. The stock puts the clocks on the
   oscillator and the flash window back to asynchronous slow timing before it resets
   ([../hw/watchdog.md](../hw/watchdog.md) facts 29-30), as if it couldn't rely on it.

### Correction, 2026-12-13

The initial report also claimed END would be pressed again for five seconds.
In pmb887x-emu `1c52d6433a` (QEMU `8d09f959fd`), `qemu/hw/arm/pmb887x/board.c`
calls startup initialization once at machine creation (line 382). The CPU reset
handler (lines 72–77) does not repeat it. The activation and release timers in
`board/startup.c` (lines 26–40, 89–95) run once. Both RAM restart traces show
END released at the stock key check. The EL71 then requested power-off
([watchdog.md](../hw/watchdog.md) fact 33).

## What should happen

1. The PMIC switches the phone off (TURNOFF_REASON bit 2, "watchdog min", [../hw/pmic.md](../hw/pmic.md)
   fact 20) when PM_WADOG changes sooner than its window's minimum after the previous change,
   including across an SCU reset (the PMIC isn't reset by it).
2. Unknown for hardware: a datasheet or a bare-metal test on a phone (write CGU_CON1 to a PLL
   setting, reset through RST_CON, read CGU_CON1 in a payload loaded again by boot.sh) would settle
   it.

## Minimal reproducer

FW89 before the fix (main 96a8dad4, `hal_scu_reset()` without the stock's preparation) runs the
boot ROM, the bootcore and the stock again after its reset although it left the CPU at 208 MHz,
the EBU on the PLL and PM_WADOG wherever FW89's 1 s toggling had it; a toggle sooner than the
window's minimum, before or after the reset, never switches the emulated phone off:

```sh
git show 96a8dad4:hal/src/boot/wdt.c > hal/src/boot/wdt.c   # in a scratch worktree
git show 96a8dad4:platform/power/power.c > platform/power/power.c
python3 tools/fw89.py build --board el71 --ram --debug
python3 test/emu/restart_test.py --board el71 --mode ram --no-build
# the boot ROM runs (SCU_BOOT_FLAG 1) and the stock takes PM_WADOG over (0x0D00, 0x0F00 at
# A04D1C08); the test's sequence checks fail: no RF_CLK, BUSCON/BUSAP or CGU_CON1-3 = 0 writes.
# What follows is 2026-12-11-stock-stalls-after-scu-reset.md.
```

## Effect on FW89

The emulator can't show whether *Restart* works on a phone; `test/emu/restart_test.py` checks
instead that FW89 writes the stock's restart sequence (facts 27-31) before SCU_RST_CON. The
owner's run decides (tmp/NEXT-el71-restart.txt).
