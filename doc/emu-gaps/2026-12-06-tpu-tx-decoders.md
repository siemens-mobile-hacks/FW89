# TPU decoder codes 19–22 and RF triggers 48 and 49 do nothing

- Phones: el71, s75
- Status: open, seen in the source of 631b8405c5

## What happens

`tpu_decode_gsm_signal` (`qemu/hw/ifx/tpu/tpu.c`) handles decoder codes 1–9 and 15–18, and codes
10–14 raise GP interrupts; 19–22 fall through silently. The RF control unit sends telegrams for
triggers 8–47 (40 slots). The stock EL71v45's transmit window (TGER 0x8010C44B,
[../hw/gsm-l1.md](../hw/gsm-l1.md)) uses:

- decoder 22 cleared and 21 set in groups 20/21 at ticks 0x102C/0x102E, decoder 22 cleared at the
  burst end;
- triggers 48 and 49 at the burst start (0x1076) and end (0x1372).

Neither has any effect in the model.

## What should happen

By inference: the stock writes 16 rising and 16 falling APC DAC values to the ramp RAM after the
telegram slots (TPU RAM 0x384–0x3C0 and 0x3CC–0x408 for the first timeslot,
[../hw/gsm-l1-calibration.md](../hw/gsm-l1-calibration.md) fact 36) at the start of every
transmitting frame, and triggers 48 and 49 are the window's only events past the 40 telegram slots,
so they are taken to send the two runs to the power amplifier's control. No datasheet confirms it.
Codes 21 and 22 are unknown; their place in the window points to the power ramp and PA control
(gsm-l1.md fact 17). The model should at least log each run and code with its tick, so that a
transmitter's ramp timing can be compared with the stock's.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start tpu-tx --device siemens-el71 --flash <EL71v45 fullflash> \
	--accessory data-cable --trace-io TPU --trace-time
```

After about 10 s (the first RACH), decode the TPU RAM window written before the TGER 0x8010C44B
write: no trace line shows an effect of decoder 21/22 or trigger 48/49.

## Effect on FW89

The transmit path's ramp and PA timing can't be checked in the emulator, only the telegrams, the
TXON/CODON timing and the ramp RAM's contents (`test/emu/tx_power_test.py`).
