# Bluetooth roadmap for FW89

Proposal against FW89 `48948102`. [Current behavior](bluetooth.md),
[controller evidence](hw/bluetooth-stock.md) and [D94](decisions.md#d94-el71-bluetooth-and-android-network-sharing)
remain the baseline. Start on emulated EL71. Repeat common behavior on E71,
S75 and S68 before handset trials. Keep the existing Android PAN client
and [cable OBEX](obex.md) working throughout.

## 1. Browse files from a computer

The first demonstration is a PC initiating a connection, discovering File
Transfer, opening Data, listing a subfolder and downloading a known file
byte for byte. It must work without PAN, a cable or a prior outbound phone
connection. Object Push can follow separately for Share → Bluetooth.

### Incoming connections and pairing

Keep the single controller worker in `services/bluetooth`. Today
`src/link.c` rejects incoming connections and the outgoing path assumes
BNEP. Split link lifetime from profile lifetime. Start with one remote
device and allow several L2CAP channels on its ACL link. Route signaling,
configuration, MTU, reassembly, transmit credits and teardown by channel.
Test an SDP query followed by a separate RFCOMM connection as well as both
channels on one link. Decline a second peer cleanly.

* Offer **Pair new device** with a visible countdown. Separate visibility
  from accepting a known peer. Allow service discovery during setup.
  Require authentication, encryption and service permission before data
  access. Show peer name, address and requested service on the phone.
* The [BRF6150 and BlueMoon](hw/bluetooth-stock.md) are Classic 1.2.
  A new authenticated bond needs a shared legacy PIN. Firmware alone
  cannot add [Secure Simple Pairing or numeric comparison](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core_v7.0/out/en/architecture%2C-change-history%2C-and-conventions/architecture--arch-.html).
  Check actual HCI version and features, including in the emulator.
  A future capable controller could enable a different pairing flow.
* Offer a fresh random PIN to enter on the PC where supported, or enter
  the PC's displayed PIN on FW89. Preserve leading zeros. Clear it on
  completion, cancel or timeout. Never log it or use a universal default.
  Report peers that refuse legacy pairing. Keep encryption mandatory.
* Replace the single PAN record with a bounded private bond list, keyed
  by local and remote addresses. Migrate the old record once. Preserve
  PAN auto-connect as a separate preference. Disconnect and radio off
  clear that preference. **Forget** removes the key and grants. Handle
  a stale key with an explicit re-pair prompt. Reconnect with a matching
  key without asking for another PIN. A bond alone grants no file or shell
  access. Record this proposed behavior change in decisions when adopted.

### File service

1. Add SDP on PSM 0x0001 with service search, attributes and continuation.
   Advertise OBEX File Transfer (0x1106) with the actual RFCOMM channel
   and OBEX descriptor. Start with the [legacy GOEP 1.1 RFCOMM path](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/FTP_v1.3.1/out/en/index-en.html).
   Advertise only implemented features. Leave direct OBEX over L2CAP for
   a later interoperability need.
2. Implement RFCOMM on PSM 0x0003 with channel negotiation, flow control,
   bounded queues and disconnect. Feed the byte stream into a length-based
   OBEX packet reader. Handle split and coalesced packets. Keep cable AT,
   baud negotiation and BFB out of this path.
3. Reuse `lib/obex/src/server.c`, which already recognizes the File
   Browsing Service target. Give each transport its own session, negotiated
   packet limit, current directory and cleanup. Require the browsing target
   on Bluetooth. Check WHO, Connection-ID, SETPATH up/down/root, XML folder
   listings, multi-packet GET, ABORT and DISCONNECT against a separate client.
4. Add **Share files** with read-only access first. Export user files in
   Data and a mounted MMCard through a shared allowlist. Exclude private
   settings, keys, system files, Config and Cache on every boot type.
   Enforce this at each filesystem operation, including absolute paths,
   aliases and both ends of moves. Keep cable policy separate.
5. Add a session grant for writes. Stream PUT to a temporary file, commit
   only on success, then add mkdir and delete. Test full storage, card
   removal, cancel, radio off and concurrent cable changes. Preserve the
   old file on failed replacement. Defer vendor move/copy extensions.

### Client acceptance

| Client | Test with FW89 running in the emulator |
| --- | --- |
| Linux reference | Use [BlueZ obexd](https://bluez.readthedocs.io/en/latest/obex-api/) with target `ftp` over a virtual adapter. List, enter, fetch, upload, delete and reconnect. |
| KDE | Start in Dolphin at `bluetooth:/` with [BlueDevil's KIO workers](https://github.com/KDE/bluedevil/tree/master/src/kio/obexftp) installed. Discover the phone and copy in both directions. Check a Unicode name and a large folder. |
| macOS | Use [Bluetooth File Exchange](https://support.apple.com/guide/mac-help/mchle7fa9e15/mac) → Browse Device. Verify pairing, navigation, retrieval and upload separately. Record macOS version and any legacy pairing refusal. |
| web-tools | [Desktop Chromium Web Serial](https://developer.chrome.com/blog/serial-over-bluetooth/) blocks standard 0x1106. Publish a second RFCOMM channel with a project-specific 128-bit service UUID outside the SIG base. Route it to the same restricted server. Pair in the OS, request that UUID via `allowedBluetoothServiceClassIds`, then use raw OBEX in a new transport for `@sie-js/serial`. Reuse `ObexService` and `ObexFS`. Hide unsupported cable actions. Test chooser, denial, reconnect and file round trips. |

First prove that each OS can reach the virtual controller. The private
btvirt socket alone does not appear as a desktop adapter. For Linux plan
an isolated BlueZ host with a virtual HCI adapter connected to the same
virtual radio. For macOS establish a compatible host bridge or mark that
client pending. Record pairing, SDP, RFCOMM and OBEX results separately.
A scripted peer passing does not establish native client compatibility.

## 2. Direct PC network and SSH

* First use the existing direction. A Linux PC offers NAP and DHCP, FW89
  joins as PANU. From that PC connect directly to the displayed address
  with `ssh -p 2222 fw89@PHONE_IP`. No Android relay is needed on this link.
* Then add **Allow PC network connection**. FW89 advertises NAP (0x1116),
  accepts an authorized PC PANU over BNEP (PSM 0x000f) and supplies a
  private IPv4 subnet with one DHCP lease. Keep it local, with no default
  gateway, DNS override, forwarding or cellular tethering. Check for route
  conflicts. Preserve outgoing PANU behavior. Test both directions separately.
* Reuse the [session-only SSH server](pan-ssh.md). Keep SSH off until
  explicitly enabled, bound to the PAN address, with its own password.
  Extend `test/emu/bluetooth_test.py` beyond listener checks. From the
  isolated PC peer verify the host key, authenticate, run `pwd`, check
  output, disconnect PAN mid-session and verify the shell, listener, lease
  and routes disappear. Reconnect and verify SSH stays off.

## 3. Stereo playback and controls

Assume the phone sends music to headphones. The [UART](hw/bluetooth.md)
at 115200 baud 8N1 carries at most 92.16 kbit/s before HCI overhead.
First reproduce the stock 921600 switch with flow control and recovery.
Measure sustained ACL throughput, stalls and buffer use. Repeat file
and PAN tests at the new speed.

Implement A2DP Source with AVDTP and [mandatory SBC](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/a2dp_v1-4-1_1752513648/A2DP_v1.4.1/out/en/index-en.html).
Feed music PCM to the encoder. Have a virtual sink decode a known stereo
sample and check channels, timestamps, underruns, pause, resume and loss
of connection. Add AVRCP Target for headset buttons. Benchmark AAC-LC
next, including compatible AAC frame passthrough where possible. Require
sink negotiation, SBC fallback, acceptable licensing, flash and RAM fit,
and real-time CPU margin before adding another codec. Report emulator
timing separately from handset performance.

## 4. Phone as a controller

For PC input, prototype a Classic HID gamepad with a D-pad and keypad
buttons. Test control and interrupt channels with a virtual host. Check
simultaneous presses, key release, focus loss, exit and reconnect without
stuck buttons. Keep an exit key local. If the goal is controlling a PC
music player, use AVRCP Controller instead. Neither mode grants file access.

## Emulator gates for every milestone

Use the default project emulator, disposable flash copies and private
`btvirt` network from `tools/emu/bt_peer.py`. Add host protocol tests and
register each emulator case in `scripts/check.sh`. Use phone time for
deadlines. Keep the current Android-style PAN and cable suites green.
Test wrong PIN, denied access, reboot with a bond, stale bond, interrupted
transfer and immediate retry. Compare file contents and check that private
paths remain inaccessible. Record peak RAM, throughput and UI responsiveness.
Document missing models with a reproducer in `doc/emu-gaps/` and pause
the affected item. Only after emulator acceptance schedule owner-present
handset checks for that milestone.
