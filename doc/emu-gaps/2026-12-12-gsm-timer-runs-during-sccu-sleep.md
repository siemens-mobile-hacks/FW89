# The GSM timer (TPU) keeps running during the SCCU sleep: every sleep ends after two frames and the stock loses the cell's frame number

- Phone(s): el71, s75, s68
- Emulator: pmb887x-emu 6c57ccee4a (qemu 8d09f959fd, bsp 8a016af3de), binary
  /workspace/pmb887x-emu-next/build/pmb887x-emu
- Found by: task T4.3c
- Status: open

## What happens

Since 6c57ccee4a the stock's SCCU sleep completes (the previous gap,
[2026-12-06-sleep-stall-without-data-cable.md](2026-12-06-sleep-stall-without-data-cable.md), is
fixed), but the sleep does not last as long as it is set to. The stock's routine
([../hw/clocks.md](../hw/clocks.md), "SCCU sleep", facts 27–37) starts a sleep at a frame start,
asks for TDMINI + 1 frames (7 to 93 frames while camped), switches the PLL off and waits for an
interrupt. Then:

1. **The TPU keeps counting.** `qemu/hw/arm/pmb887x/tpu.c` doesn't look at the SCCU at all. With
   fSYS moved to the oscillator by the routine (CGU_CON1 = 0x00000000, half the PLL / 2 rate),
   the TPU's frame takes 9.2 ms instead of 4.615 ms, and its INT0 (TPU_SRC0, still enabled) ends
   the wait for interrupt one slow frame later. Every one of the stock EL71's 260 sleeps in 77 s
   ended with UCWUP 9.2 ms (at most 9.22 ms) after UCSLP and TPU_SRC0 pending, whatever TDMINI
   asked; SCCU_WAKE_SRC (the pre-wake-up, PREWUP) was pending at the exit only 3 times. S75 and S68
   the same (UCSLP to UCWUP at most 9.22 ms in 274 and 191 sleeps).
2. **The SCCU's sleep timer keeps running after the CPU is back,** until TDMINI + 1 frames have
   passed (SLPSTP isn't written: the stock skips it when TPU_SRC0 is pending, which on the real
   chip means the GSM timer has run again). The next sleep's SLPEN write finds SLPEN still set
   (SLPCTRL read 0x22 at PC 0x15AC before 238 of the 260 EL71 sleeps) and doesn't restart the
   timer (`if ((value & SCCU_SLPCTRL_SLPEN) && !p->enabled)`), so SCCU_TDMOUT returns min(the old
   sleep's count, the new TDMINI): frames counted from 3 to 92 for sleeps of 9.2 ms each.
3. **The stock's frame number runs ahead of the cell.** Its layer 1 advances the frame number by
   the frames the SCCU reports (wake callback A09841B0), the TPU has run one slow frame, and the
   cell's air interface has run two. About every 13–17 s the stock synchronises from scratch
   (FCCH and SCH: TPU_CORRECTION 0x1xxx, 0x0E8A, 0x3F8x, gsm-l1.md fact 8): EL71 at 26.60, 43.22,
   56.31, 69.49, 82.58 s; S75 at 35.02, 47.78, 61.11, 74.29, 87.42 s; S68 at 26.69, 43.50, 60.44,
   77.30 s. With the data cable (no SCCU sleep) it synchronises once (gsm-l1.md fact 8, 7.06 s).

## What should happen

The register description in the emulator's own register map (`gen/cpu_regs.h`, from the bsp)
says it: SCCU_TDMOUT is the "Number of Frames Minus 1 During Which the GSM Timer Remained
Frozen". While the sleep runs (SLPEN until TDMINI + 1 frames of the 32 kHz clock, NQTZ periods
each, or SLPSTP) the TPU's counter and its frame interrupts stand still and GSMCLK is 0; the SCCU
raises SCCU_WAKE_SRC PREWUP + 1 frames before the end (the emulator does this), and at the end
the GSM timer runs again from where it stopped, so that its next frame interrupt falls on the
air's frame boundary TDMINI + 1 frames after the sleep's start. The stock's code assumes exactly
this (facts 32–33): after UCWUP and the PLL's lock it clears a pending SCCU_WAKE_SRC and waits for
the next interrupt again (the TPU's frame interrupt at the timer's restart), writes SLPSTP only if
no frame interrupt is pending (an early wake by a key or the RTC), and advances its frame number
by TDMOUT + 1. Real stock phones keep the cell without resynchronising every 15 s (they receive
calls in standby).

Related, the same kind of missing model, for the oscillator-clocked blocks: the stock's watchdog
client moves its last-toggle timestamp back by the slept frames × 4615 µs at the wake-up
(A04D1F20, fact 30), so it expects the STM (FPI2 on the oscillator) not to count during the sleep,
and its OS tick is advanced by the slept frames (A009CEC4). The emulator's STM and GPTUs keep
counting. This half is inference from the stock's code only; it matters only once (1) is fixed.

## Minimal reproducer

```sh
export PMB887X_EMU=/workspace/pmb887x-emu-next/build/pmb887x-emu
E="python3 tools/emu/emu.py"
$E start emu-tpu --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --accessory none \
    --trace-io SCCU,TPU --trace-time
$E wait emu-tpu --seconds 120      # host time; the trace has to pass 45 s of emulated time
$E stop emu-tpu
T=build/run/emu-tpu/trace.log
# (1) each sleep: TDMINI, then UCWUP about 9.2 ms after UCSLP, TPU_SRC0 pending at PC 0x1798
grep -m12 'SCCU_TDMINI\|SCCU_SCCTRL\|PC: 00001798' $T
# (2) SLPEN still set when the next sleep starts
grep -c 'F460001C: 00000022 (SCCU_SLPCTRL).*PC: 000015AC' $T
# (3) the stock synchronises again every 13-17 s after its first sleep (about 14.8 s)
grep 'WRITE.*F640001C' $T
```

## Effect on FW89

T4.3c (FW89's SCCU sleep) stops at the facts and the proposed design (D86): its whole point is a
sleep while camped that wakes for every paging block with the frame number right, and none of
that can be checked here. A FW89 sleep written to the stock's sequence would, in this emulator,
end every sleep after two frames and lose the cell the same way, and its time keeping across the
sleep (the STM and the OS tick corrected by TDMOUT) would be wrong in the emulator and right on
the phone, or the other way round, with no way to tell.
