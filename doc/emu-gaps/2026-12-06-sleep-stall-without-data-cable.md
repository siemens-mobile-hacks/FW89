# Stock firmware hangs in its sleep routine unless the data cable is plugged in

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T0.2
- Status: fixed in pmb887x-emu 6c57ccee4a (qemu 8d09f959fd, bsp 8a016af3de), built at
  /workspace/pmb887x-emu-next/build/pmb887x-emu; checked 2026-12-12 (below)

## Fixed (2026-12-12)

The emulator's SCCU now models the sleep timer: SLPEN starts it, SCCU_SCCUCLKSTA.GSMCLK clears at
once and comes back when TDMINI + 1 frames of the 32 kHz clock (NQTZ periods each) have passed
or on SLPSTP; UCSLP and UCWUP change CPUCLK after three 32 kHz periods; SCCU_WAKE_SRC (VIC 64)
is raised PREWUP frames before the end (`qemu/hw/arm/pmb887x/sccu.c`). The reproducer below,
run with `PMB887X_EMU=/workspace/pmb887x-emu-next/build/pmb887x-emu` on the three stock phones
(the built-in cell, `--accessory none --trace-io SCCU --trace-time`, about 112 s emulated, then
KP_ENTER):

| Phone | First UCSLP | SCCU sleeps (UCSLP = UCWUP = TDMINI writes) | SCCUCLKSTA reads 0 / 1 / 3 | Main menu opens |
|---|---|---|---|---|
| EL71v45 | 14.80 s | 365 in 98 s | 729 / 1094 / 1 | yes |
| S75v40 | 23.20 s | 315 in 99 s | 622 / 937 / 8 | yes |
| S68v52 | 16.56 s | 231 in 104 s | 462 / 693 / 0 | yes |

No 0x3 read repeats: the loop that stalled no longer does. The SCCU sleep itself is described in [../hw/clocks.md](../hw/clocks.md), "SCCU sleep" (T4.3c).

## As found (2026-12-06)

## What happens

With any accessory other than `data-cable` the stock firmware stops about 15–20 s after start:
the display no longer changes (the idle clock stops), keys have no visible effect, the VM stays
"running". Seen with `--accessory none`, `headset-stereo` and `headset-mono` on the EL71 and with
`none`, `headset-stereo` and `desktop-charger` on the S75. Hot-plugging a headset at idle
(`qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo`) does the same on the EL71.
With the default `data-cable` both phones stayed responsive in every run (up to several minutes).

On the EL71 the CPU is stuck at PC 0x000015B8 (LR 0x00001544, SYS mode, IRQ and FIQ masked;
R8 = 0xF4600000 SCCU, R11 = 0xF4500000 CGU), reading `SCCU_SCCUCLKSTA`, which stays `0x3`
(CPUCLK | GSMCLK). The S75 was not traced; its symptoms are the same.

2026-12-10, S68 (stock S68v52_en): the same with `--accessory headset-stereo` from power-on (stall
after about 12 s, idle showing "Headset") and with the headset hot-plugged at the player (only
CHARGE_CONTROL = 00 written, then the stall). The CPU is at PC 0x000015B0 with R0 = 0xF4600000,
reading `SCCU_SCCUCLKSTA` = 0x3. It blocks tracing the S68's headset playback values
(pmic-stock-writes.md, S-S68).

EL71, `--accessory none --trace-io SCCU --trace-time`:

```
[14.801286114] WRITE F4600014: 00000012 (SCCU_TDMINI)        PC 000015A8
[14.801286729] WRITE F460001C: 00000022 (SCCU_SLPCTRL): SLPEN | HWACTDI
[14.801287037] READ  F4600040: 00000001 (SCCU_SCCUCLKSTA): CPUCLK
[14.801291037] WRITE F460002C: 00000001 (SCCU_SCCTRL): UCSLP
[14.801384421] READ  F4600040: 00000000 (SCCU_SCCUCLKSTA)
[14.810505036] WRITE F460002C: 00000002 (SCCU_SCCTRL): UCWUP       <- first sleep works
[14.815178262] WRITE F4600014: 0000000D (SCCU_TDMINI)
[14.815178877] WRITE F460001C: 00000022 (SCCU_SLPCTRL): SLPEN | HWACTDI
[14.815179185] READ  F4600040: 00000003 (SCCU_SCCUCLKSTA): CPUCLK | GSMCLK   PC 000015B8 [x108336]
...            (the same read, about 10^6 times per second, until the run is stopped)
```

The first sleep cycle completes; in the second one, started 4.7 ms after the wake-up, GSMCLK
never clears.

## What should happen

The stock firmware runs on real phones without a data cable (that is how phones are used), and
headsets are detected and used normally. The sleep sequence the firmware runs here should
therefore complete: `SCCU_SCCUCLKSTA` should reach the state the loop at 0x15B8 waits for. Which
bit the loop waits for, and what clears GSMCLK on the real chip, was not looked up (out of scope
for T0.2).

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start emu-sleep --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --accessory none \
    --trace-io SCCU --trace-time
$E wait emu-sleep --seconds 40
$E key emu-sleep kp_enter                 # the main menu does not open
$E shot emu-sleep tmp/sleep.png           # idle screen, clock frozen
$E mon emu-sleep info registers           # R15=000015b8
grep SCCUCLKSTA build/run/emu-sleep/trace.log | tail -3
$E stop emu-sleep
```

The S75 behaves the same with `--device siemens-s75 --flash "$FW89_FULLFLASH_S75"`. Not tried:
`--gsm-off` (the driver doesn't pass it) and `--no-quirks`.

## Effect on FW89

- Stock-firmware checks without a data cable are impossible: the T0.2 audit could confirm headset
  and charger *detection* only by the screen shown before the hang, and could not capture
  headset audio or watch the stock charger behaviour.
- FW89's own sleep (D10 "sleep") will hit the same stall if it uses this SCCU sequence. The
  SCCU deep sleep is [T4.3c](../tasks/T4.3c-sccu-deep-sleep.md), which waits for this gap to be
  fixed (the owner, 2026-12-12). FW89's
  emulator tests run with the default `data-cable` (the serial console needs it), but headset
  tests can't.
