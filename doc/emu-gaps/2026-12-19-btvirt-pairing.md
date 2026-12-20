# Simultaneous legacy authentication produces two PIN requests in btvirt

- Phone tested was the EL71 on pmb887x-emu `c22b1fa1b2`, QEMU `2cb3b1af00`.
- The separate virtual radio was BlueZ btvirt `a083e526`. The client was Ubuntu
  BlueZ 5.85 on Linux 7.0.0-14-generic with hci_vhci and rfcomm.
- Found during native FTP testing on fw89-bt-next. Open.

## What happens

Both hosts request authentication on the same new BR/EDR link. The Linux
controller receives two PIN Code Request events for the phone before its
agent can answer the first. These are the relevant btmon events on hci0
with addresses and pairing data omitted.

```
145.948343  Link Key Request
145.949562  Link Key Request Negative Reply
145.952963  PIN Code Request
145.961604  PIN Code Request
146.021307  PIN Code Request Negative Reply
146.031314  Authentication Complete, PIN or Key Missing
```

## What should happen

The two devices should complete a single PIN exchange or report an
authentication collision. In btvirt's emulator/btdev.c the negative link
key reply triggers a local PIN request. A PIN reply from the other host
can also trigger a PIN request on the same controller while its first
request is still outstanding. With only FW89 requesting authentication,
the same adapter and agent complete the PIN exchange. No physical
controller comparison has been made.

## Minimal reproducer

Use an isolated Linux VM with no other adapter and a fresh debug EL71
flash. Start `btvirt -B -l1 -s"$radio"`, monitor with `btmon` and pass
`--bt-socket "$radio/bt-server-bredr"` to emu.py. On the virtual adapter
run `bluetoothctl -a KeyboardDisplay`, then `power on`, `default-agent`,
`pairable on` and `discoverable on`. In Settings select the PC, select
read-only file sharing, enter a temporary numeric PIN and confirm. In
bluetoothctl use `scan bredr`, `scan off`, then `pair 00:AA:01:01:00:42`
(substitute the address shown by FW89). Watch for the two events on
the same handle before entering the PIN on Linux.

## Legacy key type and storage

There is a separate discrepancy in the same radio model with EL71 on
`f279b37cfa`, QEMU `0831352cbc`. Start with a fresh virtual adapter and
initiate FTP from Linux through `obexctl` instead of explicit pairing.
Answer the PIN prompt. On Linux, btmon shows a PIN Code Request followed
by a Link Key Notification of type 0x04 (unauthenticated combination key
from P-192). A legacy PIN exchange should produce type 0x00 (combination
key). In btvirt's `emulator/btdev.c`, `cmd_pin_code_reply_complete` calls
`link_key_notify` for each end. `get_link_key_type` checks the reporting
controller's simple pairing mode even for this PIN exchange.

With BlueZ 5.85 the Linux management event had Store hint No for this
FTP connection. `bluetoothctl info` showed Paired yes and Bonded no,
then Paired no after disconnect. When the phone initiated Join network
to a Linux NAP on a fresh adapter, the type was also 0x04 but the store
hint was Yes and Linux retained the bond. Check Bonded on the PC before
testing reconnect. The effect of the key type on storage has not been
isolated. Neither trace establishes what a physical controller reports.

## Effect on FW89

Explicit desktop pairing and persistence of its bond across reboots remain
unverified. This concerns the external radio model. The firmware still
requests authentication and requires encryption for the data channel.
