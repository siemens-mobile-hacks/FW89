# Idle CPU clock switches break GPRS after a call on the built-in cell

- Phone(s): el71, s75 (s68 not seen)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  build-fresh/pmb887x-emu
- Found by: the CPU clock governor (D70)
- Status: closed, not an emulator gap. GPRS after the call fails just as often with the governor
  off, when the emulator sees no CPU clock change (2026-12-11, "Investigation" below). The
  failure was an intermittent stall of FW89's GPRS uplink after the call, fixed on FW89's side
  on 2026-12-11 ("The failure itself" below). Nothing is to be reported upstream.

## What happens

`test/emu/telephony.py --both` (GSM service and GPRS in one boot) fails at "GPRS after the
call" ("browser: failed http://10.0.2.2:18099/ No answer in time", and "layer 1 traffic after
the calls too low") in some runs. The first runs pointed at the governor:

| Image (EL71 debug, D70 code) | Runs | GPRS after the call |
|---|---|---|
| governor on (6.5 MHz idle, 52 MHz while layer 1 is busy) | 2 | failed both |
| governor on, layer 1 holding 52 MHz in every mode but plain camping | 1 | failed |
| governor on, layer 1 holding 52 MHz all the time (only CGU_CON2.CPU_DIV changes) | 1 | failed |
| governor off (the same code path, CGU_CON2 written back with its own value) | 3 | passed all |

After the call's release, the upper GPRS layer stops sending (the packet channel's `ul_req=` stays
at 47) and the downlink TBF times out (T3190), while layer 1 keeps reading blocks without loss.
Registration, the location update, the PIN dialog and GPRS before the call pass.

On 2026-12-11 the S75 debug image passed at b6675f6 (2 runs) and failed at 09a719a (1 run). With
fw89_main's stack at 8 KiB (eb12148), it failed 3 runs with the governor on and passed 2 with it
off. Those samples were too small: see below.

## What should happen

A CPU divider change during a wait for interrupt changes nothing but the CPU's own speed during
the wait. The stock firmware switches between 208/104 and 6.5 MHz about 400 times a second while
camped and in calls ([../hw/clocks.md](../hw/clocks.md) fact 18).

## Investigation (2026-12-11)

### Runs

FW89 main e87b5ca, `telephony.py --both`. A local copy of the test, not committed, used its own
HTTP port and could type `fw89 governor off` right after the app started. Emulator: the stock
binary, or a separate local build of the same commits with instrumentation (below).

| Board | Governor | Emulator | GPRS after the call failed |
|---|---|---|---|
| S75 | on | stock | 2 of 15 |
| S75 | on | instrumented | 2 of 6 |
| S75 | off | stock | 3 of 8 |
| S75 | off | instrumented | 2 of 6 |
| S75 | on | instrumented, CPU rate drops ignored (`PMB887X_CLK_FIXED=1`) | 2 of 8 |
| EL71 | on | stock | 0 of 1 |
| EL71 | off | stock | 1 of 6 |
| S68 | on | stock or instrumented | 0 of 6 |

The S75 fails 4 of 21 runs with the governor on and 5 of 14 with it off.

### What the emulator's clock does

The instrumentation logs, per virtual second:
- the CPU rate switches (`cpu_clock_set_cpu_hz()`);
- how late each virtual timer runs;
- switches made while the CPU waits (anchor INT64_MAX);
- switches that find the CPU's position behind the time already handed out.

It found:
- **Governor-off failures:** the failing runs had their last CPU clock change at virtual second 5 (the
  `governor off`). They failed about 110 s later.
- **Timers:** none ran more than 2.7 µs late in any run, governor on or off: TPU, cell, GPTU, STM.
- **Switches:** no switch while waiting, and none that moved the time already handed out.
- **CGU writes:** an MMIO access is always the last instruction of its translation block, so the CGU
  write's block is counted at the old rate and the next block at the new one.
- **Timer clocks:** neither CGU_CON2.CPU_DIV nor CON1's AHB select feeds the TPU (FSYS), STM or GPTU
  (FPI2). Without `--memory-timing`, a divider write reaches only `cpu_clock_set_cpu_hz()`.

The truncated cycle period (`CPU_CLOCK_PS_PER_S / hz`: 144 ppm short at 208 MHz, 40 ppm at 52 MHz,
1 ppm at 6.5 MHz) is a steady bias in how many CPU cycles fit in an emulated second. It moves no
time at a switch.

### The failure itself

After the call, the phone camps again, gets a new uplink TBF on TN 7, sends a few blocks, then sends
nothing although the cell grants it USF 0 (`rts=` climbs, `ul_req=` stays put). After 100 unused
grants the cell releases the uplink and sends USF 7 from then on; the downlink TBF times out (T3190).

Passing runs stall the same way, but there T3180 of the new uplink TBF fires, the stack sends a new
RACH and the page loads. In the failing runs that T3180 never fires and the stack stays on the dead
TBF.

The cause is in FW89's GPRS stack, not in emulated time; the hardware may show it too. The local
build, instrumentation patch and run logs are in /workspace/pmb887x-emu-local (`patches/`,
`runs/`, outside FW89, GPL).

Found on 2026-12-11 (`DRLCMAC` at info level): the access after the call is answered with a
single block allocation; the phone sends its PACKET RESOURCE REQUEST, and the cell, which has
just started a downlink TBF whose PACKET DOWNLINK ASSIGNMENT the phone hasn't got yet (or never
gets), addresses the PACKET UPLINK ASSIGNMENT to that TBF's TFI
([2026-12-11-cell-uplink-assignment-to-unassigned-tfi.md](2026-12-11-cell-uplink-assignment-to-unassigned-tfi.md)).
The phone drops it (`Rx Pkt UL ASS: MS not found`); the cell's uplink TBF is granted unused until
N3101. On the phone, T3168 expires and libosmo-gprs goes back to sending the PACKET RESOURCE
REQUEST in the single block, which has passed: the TBF waits in that state, which has no timer,
for ever (no T3180, no new access). Fixed in FW89 by
`third_party/osmocom/patches/rlcmac-t3168-single-block.patch` (T3168 after a single block
allocation: a new packet access, TS 44.060 7.1.3.3), and made rare by forwarding SI13 to
RLC/MAC (`patches/modem-gprs-in-mobile.patch`: with the cell's T3192 the phone stays on the PACCH
and hears the downlink assignment). `telephony.py --both` after both: S75 15 of 15, EL71 4 of 4,
S68 4 of 4.

## Minimal reproducer

```sh
tools/fw89.py build --board s75 --debug
test/emu/telephony.py --board s75 --no-build --both --name gap-clock   # several runs
```
It fails in about one run in four, with the governor on or with `fw89 governor off` typed before
registration.

## Effect on FW89

The governor stays on (D70). check.sh's `telephony` row failed its GPRS-after-the-call step now
and then, with the governor on or off, until the uplink stall was fixed in FW89 (2026-12-11).
