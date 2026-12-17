# The RTC is reseeded from the host's clock at every reset, so a set time never survives

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T3.5
- Status: fixed in pmb887x-emu 2f6ddc8e2e (qemu 8016c441f0, "pmb887x: rtc: retain registers
  across chip resets"). With it, `test/emu/power_test.py --board el71` sets the time 30 days
  ahead and reads it back after `system_reset` (2026-12-17: set 1800141625, after the reset
  1800141627, one `CNT` write in two starts).

## What happens

`qemu/hw/arm/pmb887x/rtc.c` `rtc_reset()` runs at machine start and at every system reset (and
on the SCU's RTC reset line). It sets `CNT` from the host's clock (`qemu_get_timedate()`, Unix
seconds for the Siemens boards), `CON` = RUN | PRE, `CTRL` = 0, `ALARM` = 0xFFFFFFFF and the
module clock off. So:

- a time the firmware wrote into `CNT` is gone after `mon system_reset` (FW89 `fw89 time set`,
  reset, `fw89 time`: the host's time again);
- `CTRL` = 0 means "32 kHz oscillator off" at every start, so a firmware that follows the stock
  sequence (doc/hw/rtc.md facts 2–3) waits 700 ms for the oscillator at every start;
- `ALARM`, which the stock firmware uses as its "time set" marker (0xFFFFAD00 / 0xFFFFADAD), is
  lost as well.

## What should happen

The RTC sits in the PMB8876's always-on domain, powered from VDD_RTC (the backup capacitor or the
battery) while the phone is off; a reset of the CPU or a power cycle of the phone keeps the
counter, the oscillator and `ALARM`. That is the point of the stock firmware's RTCBAD and
oscillator checks at start (Ghidra /es89/EL71 FUN_a04d15dc, FUN_a057bd50): they skip the 700 ms
start-up and keep the time unless the RTC lost power. Expected: seed from the host only at the
first start (power-on of the backup domain), keep the registers across system resets.

## Minimal reproducer

```sh
FW89_FULLFLASH_EL71=... test/emu/power_test.py --board el71 --name emu-rtc
# prints "set: CLOCK_REALTIME <host + 30 days>", then after the reset
# "after reset: CLOCK_REALTIME <host>"; or by hand on a debug build:
E="python3 tools/emu/emu.py"
$E serial emu-rtc --send 'fw89 time set 1900000000\r' --expect 'time: set'
$E mon emu-rtc system_reset
$E wait emu-rtc --serial 'fw89_main: dsp' --timeout 90
$E serial emu-rtc --send 'fw89 time\r' --expect 'time: now=[0-9]+'   # the host's time
```

## Effect on FW89

"Time survives a reboot" (T3.5) can be checked only indirectly: after a reset FW89 reads the
counter into `CLOCK_REALTIME` and never writes it at start (the RTC trace shows one `CNT` write in
two starts, the one from `fw89 time set`). Every emulated start pays the 700 ms oscillator wait.
