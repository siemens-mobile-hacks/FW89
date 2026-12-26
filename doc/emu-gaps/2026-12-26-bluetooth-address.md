# The address given to the Bluetooth controller doesn't reach the virtual radio

- Phones: el71, e71, s75, s68 (any with a BRF6150)
- Status: open, seen in the source of 4338c1f979 (qemu 0a9c588e71)

## What happens

The firmware gives the controller the phone's address with vendor command 0xFC06. With `--bt-socket`
on BlueZ's `btvirt`, `brf6150_execute()` (`qemu/hw/bluetooth/brf6150/brf6150.c`) accepts it, and Read
BD_ADDR then answers with the new address. `hci_transport_set_address()` (`hci-transport.c`) passes the
address on only to a RootCanal or a controller of the emulator's own. btvirt keeps the address it
assigned, and that is what an inquiry finds and what other devices must call. A page to the phone's own
address finds nobody.

## What should happen

Inquiry results, pages and connection events show the address the firmware wrote, as with the stock on a
phone. btvirt has no command to change a controller's address, so this needs either one there, or an
error for 0xFC06 as from a controller that refuses it, so that both sides agree.

## Minimal reproducer

`python3 tools/emu/bt_peer.py --dir DIR`, start an EL71 with `--bt-socket DIR/bt-server-bredr`, then
`fw89 bt on` and `fw89 bt status`. `bt_peer.py --dir DIR --inquire` lists the phone under another
address than the status line.

## Effect on FW89

The tests ask the radio for the address (`phone_address()` in `tools/emu/bt_peer.py`). That a device
sees the factory address can only be checked on a phone. A physical adapter behind the socket should
keep its own address in the same way; not tried.
