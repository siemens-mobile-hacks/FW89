# Idle CPU clock switches break GPRS after a call on the built-in cell

- Phone(s): el71, s75 (s68 not seen)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  build-fresh/pmb887x-emu
- Found by: the CPU clock governor (D70)
- Status: open

## What happens

`test/emu/telephony.py --both` (GSM service and GPRS in one boot) fails at "GPRS after the
call" ("browser: failed http://10.0.2.2:18099/ No answer in time", and "layer 1 traffic after
the calls too low") whenever FW89's idle thread changes the CPU clock, and passes when it doesn't:

| Image (EL71 debug, D70 code) | Runs | GPRS after the call |
|---|---|---|
| governor on (6.5 MHz idle, 52 MHz while layer 1 is busy) | 2 | failed both |
| governor on, layer 1 holding 52 MHz in every mode but plain camping | 1 | failed |
| governor on, layer 1 holding 52 MHz all the time (only CGU_CON2.CPU_DIV changes) | 1 | failed |
| governor off (the same code path, CGU_CON2 written back with its own value) | 3 | passed all |

With the governor on, after the call's release the upper GPRS layer stops sending (the packet
channel's `ul_req=` stays at 47) and the downlink TBF times out (T3190), while layer 1 keeps
reading blocks without loss. Registration, the location update, the PIN dialog and GPRS before
the call pass with the governor on.

Whether an image hits it depends on the image: on 2026-12-11 the S75 debug image passed at
b6675f6 (2 runs) and failed at 09a719a (1 run, a debug command added), and with fw89_main's stack
at 8 KiB (eb12148) it failed 3 runs with the governor on and passed 2 with it off, the same code
otherwise. The EL71 and S68 images of those runs passed.

The only difference between the passing and the failing images is the CPU's clock rate during
the wait for interrupt (and for the two to ten instructions around it). The firmware can't see
the divider: the wait runs with IRQ masked and the clock is back before any handler runs
([../hw/clocks.md](../hw/clocks.md) fact 15).

## What should happen

A CPU divider change during a wait for interrupt changes nothing but the CPU's own speed during
the wait; the stock firmware switches between 208/104 and 6.5 MHz about 400 times a second while
camped and in calls ([../hw/clocks.md](../hw/clocks.md) fact 18).

## Suspected cause

`qemu/system/cpu-timers.c`: with `vcpu-timers` the virtual clock advances by one CPU clock period
per counted cycle, and `cpu_clock_set_cpu_hz()` re-anchors it at every CPU rate change, from the
cycle counter as it stands (counted per translation block). Each switch can then charge part of
a block at the other rate, and the truncated cycle period (`CPU_CLOCK_PS_PER_S / hz`) rounds
differently at each rate: emulated time moves slightly at every switch, a few hundred times a
second. Not confirmed in the emulator's source beyond this reading.

## Minimal reproducer

```sh
tools/fw89.py build --board el71 --debug          # with D70
test/emu/telephony.py --board el71 --no-build --both --name gap-clock
```
then the same with the governor off from the start (`platform/cpu/cpu_policy.c`,
`cpu_policy_init()`: `p->on = false`), or with `fw89 governor off` typed before the call.

## Effect on FW89

The governor stays on by default (D70); FW89 doesn't switch it off for the emulator. check.sh's
`telephony` row fails its GPRS-after-the-call step until the emulator keeps time across CPU
clock changes; the owner's hardware runs show whether GPRS after a call works with the governor
on.
