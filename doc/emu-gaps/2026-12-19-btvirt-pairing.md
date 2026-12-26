# btvirt: simultaneous legacy authentication produces two PIN requests, and the key type is wrong

- Project: BlueZ's virtual radio `btvirt` (a083e526), not the emulator
- Phones: el71 (any with a BRF6150)
- Status: open. The peer was Ubuntu's BlueZ 5.85 with hci_vhci and rfcomm; no physical controller
  was compared

## What happens

When both hosts request authentication on the same new BR/EDR link, the Linux controller receives
two PIN Code Request events before its agent can answer the first:

```
145.948343  Link Key Request
145.949562  Link Key Request Negative Reply
145.952963  PIN Code Request
145.961604  PIN Code Request
146.021307  PIN Code Request Negative Reply
146.031314  Authentication Complete, PIN or Key Missing
```

In btvirt's `emulator/btdev.c` the negative link key reply triggers a local PIN request, and a PIN
reply from the other host can trigger another on the same controller while the first is outstanding.
With only FW89 requesting authentication the exchange completes.

The key of a legacy PIN exchange is also reported as type 0x04 (unauthenticated combination key from
P-192) instead of 0x00 (combination key): `get_link_key_type` checks the reporting controller's
simple pairing mode even for a PIN exchange. For an FTP connection from Linux the management event
then has Store hint No, and `bluetoothctl info` shows Paired yes, Bonded no, and Paired no after a
disconnect. When the phone joins a Linux NAP the type is also 0x04 but Linux keeps the bond. Whether
the type causes the difference isn't known.

## What should happen

The two devices complete a single PIN exchange or report an authentication collision, and the key
type is 0x00.

## Minimal reproducer

In an isolated Linux VM without another adapter, with a fresh debug EL71 flash: start
`btvirt -B -l1 -s"$radio"`, monitor with `btmon` and pass `--bt-socket "$radio/bt-server-bredr"` to
emu.py. On the virtual adapter run `bluetoothctl -a KeyboardDisplay`, then `power on`,
`default-agent`, `pairable on`, `discoverable on`. In Settings select the PC and read-only file
sharing, enter a temporary numeric PIN and confirm. In bluetoothctl use `scan bredr`, `scan off`,
then `pair 00:AA:01:01:00:42` (the address the radio gave the phone).

## Effect on FW89

Explicit desktop pairing and the persistence of its bond across reboots are unverified. The firmware
still requests authentication and requires encryption for the data channel. Check Bonded on the PC
before testing a reconnect.
