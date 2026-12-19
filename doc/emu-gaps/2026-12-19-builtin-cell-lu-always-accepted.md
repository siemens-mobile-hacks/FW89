# The built-in cell never fails a location update

- Phone EL71 (any board on the built-in cell)
- Emulator `/workspace/pmb887x-emu-latest/build/pmb887x-emu`, commit `902ba35e62`
- Found while proving services/telephony's automatic report (`telephony: event lu-failed`)
- Status open

## What the hardware does

The EL71 log of 2026-12-19, camped on 250-01, repeats this every 22 s. Each location update
sends three access bursts and gets no immediate assignment. T3126 then ends the attempt and T3211
waits 15 s:

```text
DMM INFO LOCATION UPDATING REQUEST
telephony: rach fn 434089 ra 01        (x3, about 1.1 s apart)
DMM INFO RR link released after loc. upd.
DMM INFO Loc. upd. failed, retry #0
```

## What the emulator does

The built-in cell answers every access burst and accepts every location update. It has no
authentication and no reject, and no option to ignore the RACH or to reject the update
([../research/emulator-gsm.md](../research/emulator-gsm.md), "Location update"). So the
unanswered-RACH failure, the T3211 loop, limited service after a reject, and a GPRS attach that
fails can't be reached. The Osmocom network (`--gsm trxmux`) can reject an update, but only with
the VM's network running.

A session that may not transmit doesn't reach the failure either. Its configuration says
`no location-updating`. A configuration edited to say `location-updating` makes layer 1 refuse
the RACH request (`telephony: l1 receive only: request 4 refused`). MM then waits for the RR
connection with no timeout.

## Covered instead

- `telephony.diag` (host): the events from successive states and the rate limit.
- `osmocom.registration` (host): the status's update state and the held signal through an
  attempt, T3211, a reject and a new cell.
- In the emulator, a refused dial gives `telephony: event dial-refused`, the state line and the
  report. Repeats are held back, and the count shows after ten minutes.

## Reproducer

```sh
python3 tools/fw89.py build --debug --board el71
python3 tools/emu/emu.py start NAME --device siemens-el71 --flash FLASH --serial
grep -a 'LOCATION UPDATING\|Loc. upd.' build/run/NAME/serial.log  # one request, then accepted
```
