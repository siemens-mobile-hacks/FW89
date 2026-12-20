# The built-in cell broadcasts no neighbours

- Phone(s): all
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62, binary
  /workspace/pmb887x-emu-latest/build/pmb887x-emu
- Found by: task s75-eefull
- Status: open

## What happens

The built-in cell's System Information 2 has an empty BCCH allocation: `gsm_bts_encode_si2`
(`qemu/hw/gsm/gsm-bts.c`) zeroes `neighbour_cells`. No other cell can be heard, so a phone
camped on it has nothing to measure but the serving cell. Its idle monitors measure only the
serving ARFCN. This was seen on the stock EL71v45: all six monitor slots at A8F1CA10 held 0x00AF,
and the neighbour lists at A8F1B788 had one item (doc/hw/gsm-l1.md fact 30).

## What should happen

A real network's SI2 lists the neighbour carriers (3GPP TS 44.018 9.1.32, 10.5.2.22). The
phone's idle rotation then measures them as well as the serving cell. A list of carriers with no
signal would do: the phone measures those as well.

## Minimal reproducer

Boot any debug build on the built-in cell:

```sh
python3 tools/emu/emu.py start x --device siemens-el71 --flash <copy> --serial --rw
python3 tools/emu/emu.py serial x --send 'fw89 telephony report 30\r' --expect telephony
```

The reports show `neigh_pm=0` indications. With FW89's monitor rounds on (siegsm b2740cf), no
neighbour slot is ever taken.

## Effect on FW89

FW89's idle monitor rounds (gsm-l1.md fact 30: up to six neighbours once per 204 frames, then the
serving cell) can't be run with neighbours in the emulator. The host test covers the round, and
cellmon needs the Osmocom two-cell network, which isn't installed here. Measuring the serving cell
while neighbours are being measured, and the neighbour reports to layer23 under the new rounds,
can only be confirmed on hardware.
