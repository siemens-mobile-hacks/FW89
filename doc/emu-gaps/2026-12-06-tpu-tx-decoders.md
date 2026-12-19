# TPU decoder codes 19-22 and RF triggers above 47 do nothing

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the TPU model still has no decoder codes 19-22 or RF triggers 48/49
  (source). Filed on /workspace/pmb887x-emu, commit ef7555cf19, binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task S8.2
- Status: open

## What happens

`tpu_decode_gsm_signal` (`qemu/hw/arm/pmb887x/tpu.c`) handles decoder codes 1–9 and 15–18, and
codes 10–14 raise GP interrupts. Codes 19–22 fall through silently. The RF control unit sends
telegrams for triggers 8–47 (40 slots). The stock EL71v45's transmit window (RACH at 8.0813 s in
the trace of doc/hw/gsm-l1.md, TGER 0x8010C44B) uses:

- decoder 22 cleared and 21 set in groups 20/21 at ticks 0x102C/0x102E, decoder 22 cleared at the
  burst end;
- triggers 48 and 49 at the burst start (0x1076) and end (0x1372).

Neither has any effect in the model.

## What should happen

Since G6 (2026-12-11) what the triggers send is known by inference: the stock writes 16 rising
and 16 falling APC DAC values to the ramp RAM after the telegram slots (TPU RAM 0x384-0x3C0 and
0x3CC-0x408 for the first timeslot, doc/hw/gsm-l1-calibration.md fact 36) at the start of every
transmitting frame, and triggers 48 (burst start) and 49 (burst end) are the window's only events
past the 40 telegram slots, so they are taken to send the two runs to the power amplifier's
control. No datasheet confirms it. The model should at least log each run with its
values and tick, so that a transmitter's ramp can be compared with the stock's by its timing, not
only by the RAM's contents (test/emu/tx_power_test.py compares those). Codes 21 and 22 remain
unknown: no datasheet names them. Their place in the window points to the
transmitter's power ramp and PA control (doc/hw/gsm-l1.md fact 17, doc/hw/gsm-l1-rf.md open
question 1). The model should at least log them, so that a transmit path can be checked against
the stock's.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start gsml1-el71 --device siemens-el71 --flash /workspace/es89/EL71v45.bin \
	--accessory data-cable --trace-io TPU --trace-time
```

Wait about 10 s emulated (the first RACH) and decode the TPU RAM window written before the TGER
0x8010C44B write. No trace line shows an effect of decoder 21/22 or trigger 48/49.

## Effect on FW89

FW89's transmit path (RACH, SDCCH, PDTCH uplink) can't be checked for ramp and PA timing in the
emulator. Only the telegrams and the TXON/CODON timing can be.
