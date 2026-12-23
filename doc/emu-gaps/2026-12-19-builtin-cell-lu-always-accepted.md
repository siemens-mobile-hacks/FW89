# The built-in cell never fails a location update

- Phones: all on `--gsm cell`
- Status: open, seen in the source of 631b8405c5

## What happens

The built-in cell answers every access burst and accepts every location update. It has no
authentication and no reject, and no option to ignore the RACH or to reject the update
([../gsm-test-network.md](../gsm-test-network.md), "Location update"). A receive-only
session doesn't reach the failure either: its configuration says `no location-updating`, and one
edited to say `location-updating` makes layer 1 refuse the RACH request
(`telephony: l1 receive only: request 4 refused`), after which MM waits for the RR connection with
no timeout.

## What should happen

On a real network an update can go unanswered. An EL71 camped on 250-01 repeats this every 22 s:
three access bursts about 1.1 s apart without an immediate assignment, T3126 ends the attempt, T3211
waits 15 s:

```text
DMM INFO LOCATION UPDATING REQUEST
telephony: rach fn 434089 ra 01        (x3)
DMM INFO RR link released after loc. upd.
DMM INFO Loc. upd. failed, retry #0
```

## Minimal reproducer

```sh
python3 tools/emu/emu.py start NAME --device siemens-el71 --flash <debug FW89 fullflash> --serial
grep -a 'LOCATION UPDATING\|Loc. upd.' build/run/NAME/serial.log  # one request, then accepted
```

## Effect on FW89

The unanswered-RACH failure, the T3211 loop, limited service after a reject and a GPRS attach that
fails can't be reached on the built-in cell. The Osmocom network (`--gsm trxmux`) can reject an
update. The host tests `telephony.diag` (events from successive states, the rate limit) and
`osmocom.registration` (the update state through an attempt, T3211, a reject and a new cell) cover
the logic; in the emulator a refused dial gives `telephony: event dial-refused` and the report.
