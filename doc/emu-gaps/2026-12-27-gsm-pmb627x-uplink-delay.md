# The PMB6270's transmit path has no delay of its own

- Phones: those with the PMB6270, in the emulator the CX70 and the C72
- Status: open, seen in the source of 0a9c588e71 (qemu)

## What happens

On the Osmocom network these phones find the cell and camp, but no access burst is ever answered: the stock's
`AT+CREG?` stays at 2. The stocks start the modulator (CODON) for a PMB6270 at tick FE0, for the Hitachi chips
at 1002, 34 ticks or 4¼ bits later ([../hw/gsm-l1-sgold.md](../hw/gsm-l1-sgold.md) "An uplink burst"). The
emulator puts both through the same delay (`GSM_UPLINK_DELAY_QUARTER_SYMBOLS` in `qemu/hw/gsm/gsm-air.c`), so
the PMB6270's burst reaches the base station 4¼ bits early, with a negative time of arrival, and osmo-bts-trx
drops it. The emulator's own cell takes it at any place in the slot.

Measured with OsmoBTS-TRX 1.12.0's debug log on DCS 512: every access burst of the CX70v56's and the C72v22's
stock and of FW89 on both is refused with `ToA(-960) exceeds the allowed range (-512..16128)`, in 1/256 of a
bit: 3¾ bits early. The S65v58's arrives at +128 and registers at once; the 1088 between them are the 4¼ bits.
No run had a [clock shutdown](2026-12-16-gsm-trx-clock-skew.md), which must be checked before the arrival times
are read.

## What should happen

The chip's own delay from the modulator to the antenna, 4¼ bits longer than the Hitachi chips', so that the
stock's burst is on time.

## Minimal reproducer

```sh
python3 third_party/siegsm/tools/gsmnet/gsmnet.py start
python3 third_party/siegsm/tools/gsmnet/gsmnet.py subscriber 001010000001000
python3 tools/emu/emu.py start pmb-tx --device siemens-cx70 --flash "$FW89_FULLFLASH_CX70" --serial \
    --gsm trxmux --sim-imsi 001010000001000
sleep 60
python3 tools/emu/emu.py serial pmb-tx --send 'AT+CREG?\r' --expect 'CREG: .*'      # 0,2: searching
python3 tools/emu/emu.py stop pmb-tx
```

With 1088 (4¼ × 256) added to the time of arrival in the bursts that `bts/trxmux/trxmux.py` passes on, the
same stock registers after 21 s and makes a call.

## Effect on FW89

The CX70's and the C72's telephony can't be tested on the Osmocom network without that addition. FW89 keeps the
stock's ticks.
