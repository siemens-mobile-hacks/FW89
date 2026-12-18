# Bluetooth on the EL71, E71, S75 and S68

Since 2026-12-15 the service also runs on the S75 and S68, which have the EL71's BRF6150 and
wiring ([hw/bluetooth.md](hw/bluetooth.md), "The S75 and S68"); there it is unverified: the
emulator has no controller for them, their stock's start was never traced, and no hardware run
was made. The native pmb887x-emu has an EL71 BRF6150 model. Use the native emulator at
`b843c39334` (QEMU `650b85d36e`) or a compatible newer version. The web
emulator at `21350ae` lacks that model. Physical operation is verified on
the owner's EL71 (2026-12-15). The E71 has the same controller and wiring
([hw/board-e71.md](hw/board-e71.md#bluetooth)) and shows the same controls
since 2026-12-15; it is unverified on hardware, and the emulator's E71 board
has no controller model. Each start logs `bluetooth: controller ready …` or
`bluetooth: start failed … step=… error=…` in `dmesg.log`
([hw/bluetooth.md](hw/bluetooth.md#diagnostics)).

## Reproduce with virtual devices

Use a matching EL71 backup and a BlueZ `btvirt` with private socket support
(`-s[path]`). Set `BTVIRT` to the executable if it is unavailable on PATH.
Run the following commands from the FW89 tree, with the firmware Python
environment active. Supply your own paths.

```sh
export PMB887X_EMU=/path/to/pmb887x-emu/build/pmb887x-emu
export FW89_FULLFLASH_EL71=/path/to/EL71v45.bin
python3 tools/fw89.py build --board el71 --debug
python3 tools/fw89.py flash --board el71 --debug
python3 tools/emu/bt_peer.py --dir /tmp/fw89-private-pan --nap-pin 1234
```

Choose a new directory for the peer. In a second shell with the same environment
run the command below. The virtual network is isolated. The test PIN is for
this fixture only.

```sh
python3 tools/emu/emu.py start el71-pan --device siemens-el71 \
    --flash build/el71-debug/flash.bin --serial --gsm off \
    --bt-socket /tmp/fw89-private-pan/bt-server-bredr
```

Open Settings → Bluetooth. Switch it on, start a search, choose `FW89-peer`,
enter the test PIN and confirm with the center key. Wait for an IPv4 address.
Open `http://fw89.test/` in Browser. The peer supplies a simulated Internet
destination. No real Internet traffic or physical Bluetooth adapter is required.
Return to Bluetooth to disconnect or switch the radio off. Stop the test with
`python3 tools/emu/emu.py stop el71-pan` and stop the peer with Ctrl-C.

## Android test plan

On an Android device that supports Bluetooth tethering, turn it on under
Hotspot & tethering. Keep the phone visible while searching from FW89. Choose
the Android device in Settings → Bluetooth. Enter the same temporary numeric
PIN on both devices and approve network access if prompted. Verify the
assigned address, DNS, an external web page, disconnect and reconnection.
Use a phone with legacy PIN support. FW89 keeps one bond: when a paired PAN
link connects, the peer's address and link key are saved to
`/data/fw89var/settings/pan`. At the next start Bluetooth switches itself on and
reconnects to that peer without a PIN. Disconnect or switching Bluetooth off
in Settings deletes the bond (switching the phone off keeps it). A peer that
remembers an earlier, deleted bond may need to forget it before pairing again.
Without a saved bond Bluetooth starts off. It remains discoverable when on and
does not accept unsolicited connections.

The controller worker handles discovery and one outgoing link. The link
requires successful authentication and encryption before opening L2CAP PSM
0x000f. FW89 acts as PAN User and requests Network Access Point service.
BNEP carries Ethernet packets. DHCP installs the IPv4 address, gateway and DNS
on a TAP interface. Closing the session removes its routes and restores
the previous resolver when it still owns the slot. See [the hardware
notes](hw/bluetooth.md) for the controller transport.

## File sharing options

1. **Bluetooth Object Push (OPP)** gives Android's Share → Bluetooth workflow
   without tethering or another app. Implement SDP service discovery, an
   RFCOMM channel and OBEX PUT. Reuse packet helpers from `lib/obex`. The
   cable [FlexMem](obex.md) service has broader filesystem access than OPP
   needs. Add Send via Bluetooth in Files for one file with peer confirmation,
   progress and cancellation. For reception, open a temporary listening
   window and require per-file acceptance. Show the peer, filename and size.
   Store a completed upload under a unique name in Received. Discard partial
   files and refuse paths, deletion and browsing.
2. **Browser transfer over PAN** can use a temporary local HTTP endpoint on
   FW89 with a one-time code and confirmation for each transfer. Bind to
   the PAN address only. Check that the Android device can reach its tethered
   client before relying on this workflow. HTTP relies on the encrypted
   Bluetooth link for transport privacy.
3. **LocalSend over PAN** can use the Android LocalSend app and an FW89
   implementation of its HTTPS API. Test peer reachability, certificate
   handling and direct IP discovery first. Multicast discovery may be
   unavailable across the tethering boundary. Measure peak TLS memory
   during a streamed transfer.

These file-sharing choices remain proposals. References include
[Android tethering](https://support.google.com/android/answer/9059108?hl=en),
[Android profiles](https://source.android.com/docs/core/connect/bluetooth/services),
[Bluetooth PAN](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/pan_v1-0_1767016641/PAN_v1.0/out/en/index-en.html),
[Object Push](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/OPP_v1.2.1/out/en/index-en.html)
and [LocalSend protocol v2](https://github.com/localsend/protocol/blob/main/README.md).
