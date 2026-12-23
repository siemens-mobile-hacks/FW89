# Bluetooth on the EL71, E71, S75 and S68

FW89 uses the BRF6150 and USART1 on these four boards. The original 115200 transport was
verified on the owner's EL71 (2026-12-15). On the S75, hardware tests with a PC exercised file transfer, Gamepad,
PAN in both directions and PC audio. Headphone playback on the physical
phone needs a retest after the audio fixes. E71 and S68 hardware tests are pending. The native pmb887x-emu at `902ba35e62` models the
BRF6150 on all four and completes each stock startup. Stock EL71 and E71
start during boot. S75 and S68 start when enabled from Connectivity.
Each FW89 start logs `bluetooth: controller ready …` or `bluetooth: start
failed … step=… error=…` in `dmesg.log`.

See [the stock Bluetooth guide](hw/bluetooth-stock.md) for controller setup,
power management, board differences, and the live SDP comparison. See
[the FW89 UART driver notes](hw/bluetooth.md) for the current implementation.

## Try a faster controller link

With Bluetooth on and idle, open **Bluetooth → My device → UART speed**.
The row shows the active rate. Try 1625000 first, wait for verification,
then reconnect and transfer the same file. This changes the internal serial
link between the phone and controller. The radio and peer can still limit
throughput. Turning Bluetooth off and on or restarting the phone restores
normal startup. Check the rate with `fw89 bt status` or in the controller
ready log. Multi-request OBEX transfers log payload bytes and elapsed ms.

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

Open Settings → Bluetooth → Add device, select FW89-peer and confirm.
Enter the test PIN when asked. After pairing, choose Use tethering →
Connect and wait for an IPv4 address.
Open `http://fw89.test/` in Browser. The peer supplies a simulated Internet
destination. No real Internet traffic or physical Bluetooth adapter is required.
Return to Bluetooth to disconnect or switch the radio off. Stop the test with
`python3 tools/emu/emu.py stop el71-pan` and stop the peer with Ctrl-C.

## Use a physical Bluetooth adapter from Pipod

Use a trusted worktree shared with the Linux desktop, Python 3.13 or newer
with OpenSSL PSK support on both sides, and a pmb887x-emu build with
`brf6150.external-radio` support (tested at `dd0ab6e4fe`). The desktop
needs BlueZ `btmgmt` and `btproxy` in `/usr/bin` and exactly one Realtek
`0bda:8771` USB adapter. By default FW89 takes exclusive use of that adapter for up
to 20 minutes. Its desktop connections will drop. Use a wired keyboard.

In Pipod, build the debug flash as above, then start the guest with a fresh
run name. It prints the relay PID and logs to `tmp/bt-radio-guest.log`.

```sh
python3 -I tools/emu/bt_radio.py guest --background \
    --flash build/el71-debug/flash.bin --name el71-radio
```

On the desktop, run this from the same worktree as your regular user.
Keep the terminal open. The helper uses sudo for the BlueZ commands.

```sh
python3 -I tools/emu/bt_radio.py host
```

In the default single-run mode the host listens on loopback for three minutes. Pipod connects through
`host.docker.internal` using TLS 1.3 and a one-time key in
`tmp/bt-radio.session`. The helper removes the file after the handshake.
The emulator starts when the controller is ready. Enable Bluetooth in FW89.
Peers see the adapter's real address and may remember its desktop icon.
Pairing can replace an existing desktop bond. The emulator uses a disposable
flash copy, so a new run may require pairing again.

For Android testing, if the desktop already has an authorized USB debugging
connection, check it from Pipod with `adb -H host.docker.internal -P 5037 -d get-state`.
The desktop ADB server can stay on loopback.

Stop with `python3 tools/emu/emu.py stop el71-radio` in Pipod or Ctrl-C
on the desktop. The host attempts to restore the previous power state.
To cancel a guest still waiting for the host, send SIGTERM to its printed PID.

For repeated tests run `python3 -I tools/emu/bt_radio.py host --hours 12`
on the desktop. This reserves the controller across guest restarts for up to
12 hours. Each guest gets a fresh TLS handshake. The adapter remains unavailable
to desktop Bluetooth until the timer expires or you press Ctrl-C. The helper
does not change the desktop sudo timeout. Restoring power may require sudo again.

## Android test plan

On an Android device that supports Bluetooth tethering, turn it on under
Hotspot & tethering. Keep the phone visible while searching from FW89. Choose
the Android device in Settings → Bluetooth → Use tethering and press Connect.
If prompted, enter the same PIN on both devices and approve network access. Verify the
assigned address, DNS, an external web page, disconnect and reconnection.
Use a phone with legacy PIN support.

## Pair and select a service

The Bluetooth screen lists saved devices and remembers the radio switch
across restarts. Open **My device** to edit the advertised name (up to
63 UTF-8 bytes), see the Bluetooth address or
change visibility. Hidden devices can still accept a connection from
someone who knows the address. These settings persist across restarts.

**Add device** starts a fresh Bluetooth Classic inquiry and excludes saved
devices. The first inquiry lasts 10.24 seconds, subsequent ones 20.48 seconds,
followed by name lookups. While Add device is open, FW89 repeats inquiry,
keeps the results in order and retries missing names. Stop pauses discovery
and keeps the list. BLE-only devices cannot appear. Select a result
without waiting for the search to finish. Cancel returns to the same results.
**Search again** replaces the list. Back out of Add device to discard it.

### Start from the PC

With Bluetooth on and idle, connect from the other device. Check its address in
the Bluetooth request on the phone. Reject with the right softkey or End.
Reject or Disconnect blocks incoming attempts from that address for five
minutes. Starting a connection to it on the phone clears the block early.
For an unknown device, approve pairing first. After success, **Connect**
uses the saved mode or opens the mode picker. Center opens the device
menu and **Close** returns to the previous app.
For a paired device, FW89 accepts the selected incoming mode automatically
after authenticating the saved key. If no incoming mode is selected,
use Left and Right to choose the service and press **Accept**.
An incoming page that reaches FW89 during Search interrupts the search.
For the best chance of discovery, search from only one side at a time.

### Start from the phone

Open Settings → Bluetooth → Add device. Select the device, confirm pairing
and enter digits only if asked. Recognized headphones connect automatically.
While connecting or connected, the peer row shows the name above the
Bluetooth address. An unknown peer shows its address until the name arrives.
During a connection, scroll past the link details to **My device** and
**Known devices**. The active peer is marked **Connected**. Opening a
saved device leaves the current link in place.

Open a device under **Known devices**. **Mode** saves your selection
without starting a connection. Choose **Connect** to use it. If you
haven’t chosen a mode, **Connect** asks which one to start. For file
sharing, select **Read only** or **Read and write** inside **Share files**.
Change the headphone codec in the device menu after a successful connection.

If a device still shows its address, FW89 tries to read its name on
the encrypted connection and saves it with the paired device. A device
that declines or skips the name request can still pair. Reconnecting or
finding it in a later search can fill in the name without pairing again.

| Select on FW89 | Where to start the connection |
| --- | --- |
| Share files → Read only or Read and write | Browse the phone from the computer's Bluetooth file browser. |
| Local network → Local network | Join the phone's network from the PC. This leaves Internet routing unchanged. |
| Local network → PC as gateway | Join from the PC. Configure the PC to route traffic and serve DNS. |
| Use tethering | Enable Bluetooth tethering on Android or sharing on a computer, then press Connect on FW89. |
| Gamepad | Select FW89 in the host's Bluetooth settings. |
| Play audio on PC | Connect to the phone from the PC’s Bluetooth settings. |
| Headphones | Make the headset available and select it on FW89. |

The waiting screen gives the other device five minutes to connect and
shows the remaining time. Only the selected Bluetooth address can connect.
Profile data requires authentication and encryption. Press Center on a
peer under **Known devices** to open its menu. Switching to a new service asks before
ending the current one. Cancel keeps the current connection.

The BRF6150 uses legacy pairing. It cannot do Secure Simple Pairing or numeric
comparison. Wait for a PIN request. If the other device displays a PIN,
type it into the outlined field on FW89, including leading zeroes. If both
devices ask you to choose, press Generate on FW89 or enter the same 1–16
digits on both. Clear removes one digit. Confirm with Center. Saved keys
are reused without asking for a PIN. The field shows the digits. Use a fresh,
unpredictable PIN somewhere private. A PC that only supports modern pairing
cannot establish the first bond this way.

The [proposed Bluetooth roadmap](bluetooth-plan.md) lists the planned next steps.

The phone stores up to 64 link keys in `/data/fw89var/settings/pan.keys`,
indexed by local and remote controller address. It saves no PIN. Saved devices appear on the main screen.
Use **Pair again** for a new pairing or **Forget** to remove the bond
and preferences. At capacity forget a device before adding another.

FW89 checks profiles on the encrypted pairing link for up to five seconds.
This check is optional and does not delay the device menu. Recognized
headphones go directly to audio setup. To repeat the lookup, open
**Mode → Refresh profiles**. Advertised, previously used and selected modes
appear first. **Other modes** lists the remaining options. When there is no
profile information the picker shows all candidates. File browsers and HID
hosts may not advertise a service. A shared network may lack Internet access.

Every saved device has an **Auto-connect** switch. It controls outgoing
connections in Use tethering and Headphones. Incoming connections from
paired devices are handled independently. The switch is on by
default. FW89 tries saved devices on startup, after a radio timeout or
when rediscovered. If the peer ends an established session, FW89 pauses
outgoing automatic attempts for that peer until Bluetooth or the phone
restarts. Manual connections and incoming requests remain available. A failed page can be retried after 20 seconds.
Each further miss doubles the pause, up to 21 minutes. Turning the screen on tries again at once. A manual
Disconnect pauses automatic reconnection to that peer until the radio is
restarted or the user reconnects. Turning off Auto-connect persists across
restarts. Preferences live in `/data/fw89var/settings/pan.peers`. Older
outgoing PAN settings migrate the first time the phone restores them.

During a multi-packet file download, Bluetooth settings shows the percentage
beside the connected device. It measures how much of the file FW89 has
prepared for the peer. The first GET response includes the file length.
The debug command `fw89 bt status` shows the percentage while active.
The log records the body bytes, negotiated packet and frame limits, elapsed
milliseconds and time spent processing requests, without recording filenames.

### Reopening a file browser

A fresh OBEX CONNECT starts at the drive list. A browser reusing an
existing session can go there with SETPATH and an empty Name. FW89 accepts
both a zero-length Name and a single UTF-16 terminator. In the Bluetooth
log, CONNECT and SETPATH show the result and folder depth without names.
Depth 0 is the drive list, 1 is a drive and 2 is a folder inside a drive.
An ordinary folder listing stays in the current directory.

### Send a file

With Bluetooth on, select a file in Files, choose
**Options → Send via Bluetooth** and select a paired recipient. Pair new
recipients in Settings first. If another service is active, choose **Send**
to end it and transfer the file. **Cancel** leaves it running. When idle,
selecting the recipient starts the transfer immediately. The phone looks up the Object Push service
and sends only the selected file. Accept the transfer on the receiver if
it asks. Cancel stops the transfer. A receiver can decline the file or
lack Object Push support. A confirmed unsupported recipient stays hidden
until another successful profile search. A successful send requires the final OBEX
response. The file browser on the phone is never opened to the receiver.

### Android as the gamepad host

Select the Android device on FW89, choose Gamepad and wait for the host.
While waiting, FW89 advertises the Bluetooth Peripheral / Gamepad class.
On Android, open Pair new device and tap FW89. Enter the same PIN when
prompted. Android starts the connection. For an existing pairing, select
Gamepad on FW89 and reconnect on Android. If one side has lost its
key, forget the old pairing on both devices before starting a new one.

### Finding a Linux computer

Check `bluetoothctl show` on the PC. If Discoverable is off, run
`bluetoothctl discoverable on` and then start Search on FW89. BlueZ can
[time out visibility](https://bluez.readthedocs.io/en/latest/adapter-api/)
after three minutes. Restore the previous setting after pairing.
Alternatively, leave FW89 idle with Bluetooth on and start pairing from KDE.

## PC services

* **Share files** offers read-only and read/write modes. Use a Bluetooth File
  Transfer client to browse the phone. SDP advertises FTP (0x1106) on RFCOMM
  channel 1. Object Push alone cannot browse. Data and mounted MMCard are
  available. **Data/fw89var** follows the selected access mode, including
  settings, Bluetooth keys, and crash reports under **Data/fw89var/logs**.
  Only grant access to trusted peers. Write mode
  permits creation, replacement and deletion. An interrupted upload leaves
  the original file in place. FW89 stages the upload in `FW89BT.TMP`.
  On a filesystem that refuses rename over an existing file, FW89 moves
  the original to `FW89BT.BAK.<name>` before installing the complete upload
  and restores it if installation fails. If the power goes between the two
  renames, the next listing of the folder in a read/write session restores
  the original. A name too long for the prefix uses `FW89BT00.BAK` to
  `FW89BT99.BAK`, which aren't restored by themselves. Names starting with
  `FW89BT` are private to the transfer: Bluetooth hides them, the data cable
  and Files show them.
* **Local network** and **PC as gateway** make the phone a NAP.
  Join from the PC as PANU and use DHCP. See [SSH and routing](pan-ssh.md).
  **Use tethering** keeps the outgoing PANU path for Android tethering.
* **Gamepad** exposes a Classic HID gamepad. Once connected open Gamepad
  on the phone. Use the D-pad for two axes and 1–8 for buttons. Back releases
  held controls.
* **Headphones** makes FW89 initiate A2DP to the chosen sink. Put the
  headset in pairing mode first. FW89 can use SBC or AAC-LC.
  After negotiation the device menu offers **Audio codec**. Automatic
  checks the current track at connection time. It prefers MPEG-4 AAC-LC
  when a stereo AAC track with flat EQ matches the advertised rate and
  bitrate, otherwise SBC. Starting a track keeps the negotiated stream. For an SBC headset, **SBC Economy** uses less bandwidth,
  **SBC** balances bandwidth and quality, and **SBC High** favors quality.
  The other choices reflect compatible endpoints. Changing
  the preference reconnects a live headset and saves the preference per
  bond. A rejected codec can fall back to the other supported format.
  The connected screen shows the negotiated codec and sample rate.
  For **Play audio on PC**, have the computer configure and open
  the stream. FW89 requests Start once the media channel is ready. It also
  accepts Start from the computer. Once connected start playback in Music. Supported settings
  are 44.1 or 48 kHz stereo, SBC (16 blocks, 8 subbands, loudness, stereo or
  joint stereo, bitpool 2–53) or AAC-LC (MPEG-2 or MPEG-4). Stop the track
  before switching routes. Calls and MIDI are outside
  this playback path.

For passthrough with headphones already connected, select **AAC** under
**Audio codec** before playing a compatible M4A or ADTS file. Keep EQ flat.
FW89 can forward stereo AAC-LC at 44.1 or 48 kHz when the endpoint accepts
MPEG-4 LC with variable bitrate and confirms the phone's absolute volume
over the encrypted control channel. The system log prints
`bluetooth: AAC passthrough` when the first original frame is sent.
An AAC label alone describes the radio codec. The phone can also encode
AAC from decoded audio, for example after turning EQ on or seeking into a
frame. When passthrough is unavailable, the current stream stays connected.

While connected in Headphones or PC audio, a peer can open the AVRCP
control channel on the encrypted link. FW89 advertises AVRCP target and controller
roles and accepts Play, Pause, Stop, Next, Previous and volume up/down
pass-through commands. Play resumes the current player. Next and Previous
use the Music queue. The remote can close its control channel while sound
continues. FW89 sends absolute volume for AAC passthrough. Browsing and
track metadata are unsupported.

SBC packets carry up to three complete frames, bounded by the peer's
media MTU and the PCM already queued. Each frame advances the RTP
timestamp by 128 samples. A block of 384 stereo samples at bitpool 47
fits a single controller buffer even in joint stereo. FW89 uses the
nearest permitted bitpool to the target (35 for Economy, 47 for
Automatic or SBC, 53 for High). High typically fits two frames per packet.
AAC uses one timestamp for all fragments of the same access unit.
The system log records the codec and sample rate at Start. On the phone,
a steady supply of controller credits can keep the worker running without
blocking. It yields after each complete media packet. If the queue stays
busy for 50 ms, it sleeps briefly to give the background decoder time too.

## Linux file browsing

Select the PC on the phone and choose **Share files**, then **Read only**
or **Read and write**. Start browsing from the PC while the countdown is visible.
Enter a PIN only when requested.

Start `obexctl` in the user session with a Bluetooth pairing agent running.
In BlueZ 5.85, substitute the phone address shown in Settings and a writable
local destination. The colon marks the **local** file.

```text
connect 00:AA:01:01:00:42 ftp
ls
cd Data
ls
cp known.txt :/home/test/known.txt
disconnect
```

Wait for each operation to complete. On the first connection, enter the
same digits in the PC's pairing prompt. SDP can finish while that prompt
is open. FW89 replies to an early RFCOMM channel request with L2CAP
Authentication Pending and completes it after encryption starts.
In read/write mode, `cp :/home/test/known.txt copy.txt` uploads a file.

Close the first client and authorize a new session on the phone before
switching clients. KDE's BlueDevil FTP worker accepts addresses with
hyphens. With the BlueDevil module loaded in kded6, use
`kioclient ls obexftp://00-aa-01-01-00-42/Data/` and
`kioclient copy obexftp://00-aa-01-01-00-42/Data/known.txt file:///home/test/copied.txt`.
Check the command's exit status and compare the downloaded bytes.

If the copy appears stuck, monitor the user session with
`gdbus monitor --session --dest org.bluez.obex` before starting the copy.
Follow the transfer object for the destination filename. With BlueDevil
6.6.7 and BlueZ 5.85, a 64 KiB copy exited normally. For 0, 1 and 22 bytes
the files matched, but `kioclient` could still be waiting after BlueZ
reported `complete` and removed the object. Sending the length separately
did not resolve this. BlueDevil queues its status listener after requesting
the download, so it can miss a fast completion. For small files, close the
KDE session, authorize the PC again and use the `obexctl` sequence above.
All three sizes completed there with matching SHA-256 sums.

## Linux network, gamepad and audio

Select the intended service on the phone before connecting. With a saved
bond on both sides the PIN field stays hidden. Check
`bluetoothctl info 00:AA:01:01:00:42` for **Bonded: yes**. For Linux
BlueZ 5.85 use the full service UUID in the interactive bluetoothctl
prompt. Replace the example address with the phone's address.

| Phone mode | bluetoothctl command |
| --- | --- |
| Local network or PC as gateway | `connect 00:AA:01:01:00:42 00001116-0000-1000-8000-00805f9b34fb` |
| Gamepad | `connect 00:AA:01:01:00:42 00001124-0000-1000-8000-00805f9b34fb` |
| Play audio on PC | `connect 00:AA:01:01:00:42 0000110a-0000-1000-8000-00805f9b34fb` |

The PC can cache services from an earlier mode. A generic connect may
then try the wrong one. Use `sdptool browse 00:AA:01:01:00:42` to see
the current record. For PAN, if Network1 is registered and bluetoothctl
reports busy after disconnect, check the interface state before retrying.
On an isolated guest with adapter hci0 and no network manager, this
request returned `bnep0`.

```sh
gdbus call --system --dest org.bluez \
  --object-path /org/bluez/hci0/dev_00_AA_01_01_00_42 \
  --method org.bluez.Network1.Connect nap
```

Request DHCP on the new interface without replacing the PC's default
route. See [PAN and SSH](pan-ssh.md). For Gamepad, open the Gamepad row
on the phone, then use `evtest` on the FW89 input device. Check that
opening Running apps releases a held button. For Play audio on PC, select an
output on the PC before connecting. Check `wpctl status` for the phone
stream and its output. The sink can suspend if no output is available.

## Emulator checks

With the debug build and environment above, run
`python3 test/emu/bluetooth_files_test.py --no-build`. Repeat with each option
below in a separate run. Each invocation brings up its own isolated PC and radio.

| Option | Check |
| --- | --- |
| no option, or `--baud 3250000` | FTP browse, Data/fw89var access, Unicode filename, 32 KiB round trip, delete |
| `--trial 1625000` | Select the rate in Settings, verify the active rate, then exercise FTP |
| `--reconnect` | Separate SDP connection, bonded reconnect, header-first upload, abort and replace |
| `--restart` | Check the on and off preferences across three boots of a disposable flash |
| `--incoming` | Reject another device from idle and refuse its next call, pair only, discover profiles, send from Files and accept read-only sharing on the same bond |
| `--readonly` | Check read-only listings, allow downloads and refuse changes before switching to write access |
| `--network local`, `--network reverse` | DHCP, routes, OpenSSH key login and shutdown. Reverse also uses simulated DNS and HTTP |
| `--gamepad` | HID direction and button presses, releases on task switch, prompt-free host reconnect |
| `--audio sbc`, `--audio aac` | PC initiates at 48 kHz SBC or 44.1 kHz AAC. Check RTP sequence, timestamps and decoded tone from a 44.1 kHz file and host reconnect |
| `--audio headphones-aac`, `--audio headphones-sbc` | Phone-initiated playback with SBC acceptance or rejection and AAC fallback |

The incoming test checks that canceling a file send leaves the current
folder accessible and confirming it sends the selected bytes without a
new PIN. The Gamepad, PC audio and local PAN tests also send over an
existing session. The restart test uses the saved pairing for Object Push
on the second boot. The read-only test grants write access only after
confirming a service switch.

Run `python3 test/emu/bluetooth_test.py --no-build` for outgoing PAN and
`python3 test/emu/bluetooth_speed_test.py --no-build` for the UART benchmark.
For a minute of playback, add `--sustained` to any `--audio` case.
Use `--play-seconds 155` to cross the reported two-minute dropout. For
example, after building the debug firmware, run
`python3 test/emu/bluetooth_files_test.py --board el71 --no-build --audio sbc --sustained`.
The receiver checks the RTP sequence and timestamps, decodes the stream
with FFmpeg and counts positive zero crossings in each quarter second
after priming. The phone must report zero output underruns. The largest
packet interval uses host time and is diagnostic. A complete recording
can still contain packets that arrived too late for live playback.

The virtual endpoints do not exercise native desktop clients or a real radio. Check those separately before relying on interoperability.

Use a card image with one visible root entry, for example `/concert.mp3`,
`/concert.m4a` or `/concert.flac`. For SBC the test also checks that
`fw89 dsp-info` reports offloaded frames and no DSP command errors.
The SBC elapsed and maximum times include transfers for admitted jobs.
`busy` counts frames diverted to ARM because another job held the lock.
`reused` counts frames that used the DSP's saved filter history. Use
these times to assess latency. ARM CPU usage needs a separate measurement.
Use at least 65 seconds of stereo music without silent passages. The
emulator copies the image. The test opens the file from Files, checks
that Music shows Now Playing, then verifies playback position, decoded
audio, underruns and watchdog heartbeat gaps. With `--open-camera` it
opens the OV9650 viewfinder after 15 seconds of playback.

```sh
python3 test/emu/bluetooth_files_test.py --board el71 --no-build \
    --audio headphones-sbc --music-card /path/to/card.img --open-camera
```

Add `--arm` to leave the DSP decoders disabled on this test boot. Without
Camera the test presses Volume Down, Volume Up and Back during playback
and requires each handler to complete in under 500 ms. The short tone tests
check AVRCP responses, pause, volume changes and resuming the stream.

Repeat with `--audio headphones-aac` for AAC fallback, or omit `--open-camera`
for playback alone. Add `--sustained` for 60 seconds instead of 45.
To exercise the decoder's overload handling, use `--cpu-max 52` without
`--open-camera`. Run both headphone codecs.

With the original Bluetooth code from f040ab99, AAC and the 52 MHz cap,
the EL71 emulator (dd0ab6e4fe) sent 45 seconds of RTP audio while Now
Playing stayed at 0:00 and console queries timed out. The same MP3 and
clock cap with the worker yielding between packets gave 45 seconds of
playback with zero decoder underruns on both codecs. The longest UI
heartbeat gap was 595 ms with AAC and 606 ms with SBC. The clock cap is
a stress test. The original handset log reported a watchdog power-off
but did not record the negotiated codec or the stalled thread.
