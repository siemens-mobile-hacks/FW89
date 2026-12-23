# The built-in cell broadcasts no neighbours

- Phones: all on `--gsm cell`
- Status: open, seen in the source of 631b8405c5

## What happens

System Information 2 has an empty BCCH allocation: `gsm_bts_encode_si2` (`qemu/hw/gsm/gsm-bts.c`)
zeroes `neighbour_cells`. A phone camped on the cell measures only the serving ARFCN: on the stock
EL71v45 all six monitor slots at A8F1CA10 held 0x00AF, and the neighbour lists at A8F1B788 had one
item ([../hw/gsm-l1.md](../hw/gsm-l1.md) fact 30).

## What should happen

A real network's SI2 lists the neighbour carriers (3GPP TS 44.018 9.1.32, 10.5.2.22), and the
phone's idle rotation measures them. A list of carriers without a signal would do.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start x --device siemens-el71 --flash <debug FW89 fullflash> --serial --rw
python3 tools/emu/emu.py serial x --send 'fw89 telephony report 30\r' --expect telephony   # neigh_pm=0
```

## Effect on FW89

The idle monitor rounds (fact 30: up to six neighbours once per 204 frames, then the serving cell)
can't be run with neighbours on the built-in cell. The host test covers the round. Serving-cell
measurement and neighbour reports during such rounds can be confirmed only on hardware.
