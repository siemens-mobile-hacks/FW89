# ADB on FW89

Use Android SDK Platform Tools on the PC. The phone runs the device end in
`services/init/src/adb`. A session grants access to
the debug shell and the phone's files. Keep the cable and the PC under your control. For remote
use, SSH into the PC and run adb there. Keep its server and the bridge on loopback.

## Serial cable

Install the dependencies in [tools/requirements.txt](../tools/requirements.txt) on the PC.
The bridge is Python 3 and pySerial 3.5. Start it before powering up the phone for boot messages.

```sh
python3 tools/adb_bridge.py --port /dev/ttyUSB0 --boot-log boot.log --auto-connect
```

Use `--port COM5` on Windows. Without `--auto-connect`, run `adb connect 127.0.0.1:5555` in another
terminal. The port defaults to 115200 baud. `--baud` must match the phone's current setting.
Use `--listen` to change the loopback port. Only one program should open the UART. All adb clients
share the connection. Stop the bridge before using the port with a flasher or an OBEX tool.

The bridge logs the serial open, TCP client, each banner request and the number of bytes
received. Use `-v` to see the tail of an unrecognised reply, the offered rates and the probe
stage. A reply can contain private console output. If the cable drops bytes during the echo,
`--tx-chunk 63` spaces out writes across USB packet boundaries. Ctrl+C closes the bridge.

The bridge starts at 115200 by default. The phone offers rates its UART clock can generate
within 1%. The PC tries them from highest to lowest up to 3,250,000 baud. Each attempt must
pass a 512-byte pattern in both directions. If a probe fails, both ends return to the starting
rate and the bridge tries a lower rate. The selected rate is printed on stderr. An adapter may
accept a setting that is unreliable under load. Use `--max-baud 921600` to cap it, or
`--baud 115200 --max-baud 115200` to keep the starting rate. Disconnecting restores the
console rate. After a framing, checksum or heartbeat failure the next connection tries a lower
rate when available. A clean disconnect resets the speed cap. The first boot messages after a reset may arrive before the PC switches back.

The `fw89 adb serial auto` command enters raw mode and returns `FW89-ADB/2`, a space-separated
rate list and LF. The request is a little-endian 32-bit baud rate (zero keeps the current rate)
and a reserved byte set to zero. The phone writes `GO` and LF before switching and `OK` and LF
after a successful echo. The original `fw89 adb serial` command starts version 1 at the current
speed without a probe.

Both directions send blocks of at most 1024 bytes. The header holds little-endian 16-bit size
and sequence fields followed by CRC32 of those four bytes and the transmitted payload. Sequence
numbers start at zero. Empty frames are heartbeats. A checksum error, missed sequence or
six seconds without input ends the session. Reconnection starts fresh streams and never
replays a command or resumes a transfer.

The bridge passes ADB bytes unchanged. Update the bridge and firmware together.
An older bridge must send zero for the reserved byte.

The boot log records raw bytes received outside the binary session. Use a separate terminal
running `adb logcat` for the system log during a session. A cable misidentified as a headset can
still lose the first command while the UART clock is off. See [sleep.md](sleep.md) and
[obex.md](obex.md). With the phone awake, check `fw89 audio lines` and `fw89 sleep`.

## USB

Connect a native USB data cable and run `adb devices -l`. ADB starts enabled alongside
disk sharing. Wired ADB grants shell and file access without a key prompt. Use a trusted PC.
Serial cables use the bridge above.

The **USB** screen has separate **ADB** and **Disk sharing** switches. Both can be on, or
both off for charging. Changing either function makes the PC enumerate the phone again.
Reopen any shell after the change. Eject mounted disks on the PC first to flush its cache.
The phone saves received writes before switching. Turning off disk sharing returns the card
to the phone. Both switches keep their settings across reconnects and restarts. Ejecting all disks on
the PC pauses sharing until the cable is reinserted or the switch is turned on again. The Terminal commands `fw89 adb usb on` and `fw89 adb usb off` control the same switch.

With both functions on, interface 0 is mass storage (OUT 2, IN 1) and interface 1 is ADB
(class FF, subclass 42, protocol 01, OUT 4, IN 3). Either function alone uses OUT 2 and IN 1.
The phone services both interfaces between files while it prepares the disks. ADB can
connect during the scan. Turning off **Disk sharing** stops the scan and leaves ADB enabled
if it was on. The PC will see a new device after the change.

For a connection timeout, check the phone log for `usb: host configured`,
`adb: USB received CNXN` (header) and `adb: USB replied to CNXN` (banner received
and response sent). A restarted host can send another CNXN on the same interface.
This closes streams and reverse listeners from the previous session.

USB ADB sends the 24-byte header and exactly the advertised payload. A payload
that fills the last 64-byte packet needs no extra empty packet. Linux's native
ADB client would read that as an empty header and drop the device. The reverse
direction still accepts a zero-length packet from the host.

The USB worker wakes on incoming data and acknowledgments. It reads consecutive
64-byte packets directly into the current ADB message until the FIFO is empty.
The shell and sync workers request 4096-byte input and output pipes so each can
hold a full ADB message. Smaller pipes still work if memory is tight.

The USB controller uses the BSP's development VID and PID (1209:0001). The host must allow
access to the interface. A PC that cached a disk driver may require driver selection or a
WinUSB association on Windows. USB/IP emulator tests exercise the descriptors and packets
directly. Physical host driver installation is separate.

## Control a phone from the desktop

Open **FW89 Remote Control** (`FW89-remote-control`) and select the phone
by model and serial. The desktop needs Android Platform Tools on PATH.
**Disconnect** ends control and releases held keys. A first press with the display off
can wake the phone, just like its own keypad.

For individual commands, use the physical key names printed by the first command.
Use `NUM4` for the digit 4 because the Android code `4` means Back.

```sh
adb shell input keyevent --list
adb shell input keyevent NAV_CENTER
adb shell input keyevent NUM4
adb shell input keyevent --longpress HASH
```

The list includes the standard 29 key names and the SK65's extra `QWERTY_*` names
on that model. A key without a function on this phone may have no visible effect.

### Live desktop protocol

`adb shell -T fw89 adb control` starts a raw shell v2 stream. The first stdout line
is `FW89-CONTROL/1` followed by space-separated key names and LF. Send one command
per line, terminated by LF. Only `frame` produces output.

- `down NAME` and `up NAME` change a contact. The phone generates repeats and long
  presses with the same timing as the keypad. `release` releases all contacts.
- `frame` returns four little-endian 16-bit integers (width, height, first changed
  row, number of rows) followed by those whole rows of little-endian RGB565. The
  first response covers the whole screen. An unchanged image has zero rows.
  Read a whole response before requesting another. Key commands can arrive at any time.

Closing the stream or going 15 seconds without a command releases all contacts.
The normal PNG screencap and single-key commands are independent of this stream.

## Share the PC's Internet connection

On Linux, install Android Platform Tools and the libslirp runtime (`libslirp` on Manjaro
and Arch, `libslirp0` on Debian and Ubuntu). Enable **ADB** in the USB dialog or start
the [serial bridge](#serial-cable). Once the phone appears as `device`, run

```sh
adb devices
python3 tools/adb_internet.py
```

Leave the command running and open Agave or any app that uses IPv4. No root access,
PC routing changes or app proxy settings are needed. With several devices, use
`python3 tools/adb_internet.py -s SERIAL` with the first column of `adb devices`.
Add `-v` for packet sizes. Other ADB commands still work in a second terminal.

Use a trusted phone and PC. The PC handles the phone's traffic and DNS queries, and
the phone can reach the PC's network, including LAN services. To test a web server
listening on the PC's loopback address, add `--allow-host` and browse to
`http://10.89.0.2:8000/` for port 8000. The loopback mapping is disabled by default.

`adb shell fw89 net status` should show `adb0` at `10.89.0.15/24`, two routes via
`10.89.0.2` and DNS at `10.89.0.3`. Only one ADB or Bluetooth **PC as gateway**
session can own the routes. Stop sharing with Ctrl+C or disconnect the cable.
The phone releases the interface and restores the routing and the operator's DNS
server, also when that changed during the session, so cellular data can resume if enabled.

The tool uses `adb shell -T fw89 adb internet`. Both ends exchange `FW89-INTERNET/1`
followed by LF, starting with the PC. Each frame has a two-byte big-endian length and
14–1514 Ethernet bytes. An idle PC sends a zero length every two seconds. The phone
also closes a stalled stream after 20 seconds without input.

## Installing packages and firmware

Turn off **Disk sharing** before using the card. Use an absolute path on
the phone. The command takes the rest of the line as the file name.

```sh
adb push example.pkg89 /data/
adb shell fw89 install /data/example.pkg89
adb push update.upd89 /card/
adb shell fw89 install /card/update.upd89
```

These commands start installation without a confirmation on the phone.
A package uses the normal store job, which can close running installed
apps. The shell waits for the result and returns a nonzero status on failure.
Firmware goes through the same image, layout, storage and battery checks
as Files. A successful request starts the updater and disconnects ADB.
Follow the phone's progress screen through restart. The shell can only
report whether the updater started. Use Files to install the first build
that supports this command.

### Install firmware directly from the PC

Use the `adb` program from Android Platform Tools and redirect one file
into the shell. The phone detects the format. The dash after `install`
means standard input. The options keep the byte stream binary and turn
off the shell escape character.

```sh
adb shell -T -e none fw89 install - < update.upd89
adb shell -T -e none fw89 install - < FW89_S75_From_0008.bin
```

For several devices, put `-s SERIAL` between `adb` and `shell`. These commands
start installation without confirmation. Use a trusted image for your phone.
A normal `.upd89` is usually quicker because the PC sends fewer bytes.
See [RAM uploads](updates.md#ram-uploads-over-adb) for compatible images and limits.

You need FW89 with `install -` support on the phone first. Use Files or the
file-based command above for that first installation. After that you need
only adb on the PC. **Install firmware** in FW89 Remote Control is optional.

The running phone receives the update in RAM. No staging file, card,
preliminary restart or second connection is needed. `install: update starting`
means FW89 is handing over to the RAM updater. ADB then disconnects.
Follow progress on the phone and keep it powered through the final restart.

## Bluetooth PAN

Pair the PC and select **Local network** in Settings → Bluetooth as in
[pan-ssh.md](pan-ssh.md#direct-pc-connection). Provision the host public key once over a
trusted cable. The following example assumes a single USB device and adb's default key.
If a key does not exist yet, start the adb server first.

```sh
adb start-server
python3 tools/adb_host.py ~/.android/adbkey.pub adb.host
adb push adb.host /data/fw89var/settings/adb.host
```

The private key stays on the PC. The phone accepts one host key. Replacing or deleting the
file changes authorization for subsequent connections. Stop active sessions when revoking access.

Once the PAN has an address, run `fw89 adb pan on` in the on-phone Terminal or debug console.
Use the address printed by that command. For Local network, run on the PC

```sh
adb connect 192.168.89.1:5555
adb -s 192.168.89.1:5555 shell ps
```

Only the active PAN IPv4 address is bound. Losing that address or running `fw89 adb pan off`
stops the listener. It accepts one connection at a time. The ADB AUTH challenge is verified
using Mbed TLS and the provisioned key. The server never enrolls a key supplied over the
network. Classic ADB authenticates the host and carries plaintext over the paired link.
Use a trusted, private PAN. Android wireless debugging pairing and TLS are outside this subset.

## File transfers

`adb ls data/fw89var` and `adb pull data/fw89var ./` start at the phone root, just like
`/data/fw89var`. Use `adb ls /` for the root itself. The desktop client requires an argument.
The filesystem determines which entries can be opened. Device nodes can block or produce
an unbounded stream. Use `adb shell ls` for a human-readable directory listing.

`adb push update.upd89 card/` and `adb push update.upd89 /card/` both write to
the root of the mounted card. Turn off disk sharing first so the phone owns the card.
FW89 rejects uploads to an unmounted or shared card. Before replying to the host it
flushes the file, checks the final name and size and reads back the file to compare its
CRC-32 with the received bytes. Look for `adb: card push` in the phone log. The Files
app refreshes open folders when the media scan finishes.
Older builds require the leading slash. Destinations under `/dev` and paths with
`..` components are refused. FW89 finishes receiving the file before
replacing an existing writable file. On sieffs, it moves the old file aside in the same
directory during replacement. If installation fails, FW89 tries to restore the original.
If that also fails, look for `.adb-*.old` in the destination directory. The two renames
are separate operations, so a power loss between them can also leave a backup.

An upload goes to `.adb-NUMBER` in the destination directory until it is complete. A restart in
the middle leaves that file, and the next upload to the directory removes it. Files of uploads that
still run and `.old` backups stay.

FW89 advertises `sendrecv_v2` and `sendrecv_v2_lz4` over serial, USB and Bluetooth PAN.
The ADB client can select LZ4 for file contents. To request it explicitly, run

```sh
adb push -z lz4 report.txt /data/report.txt
adb pull -z lz4 /data/report.txt ./copy.txt
```

Use `-Z` in place of `-z lz4` to disable compression. Legacy SYNC transfers stay
uncompressed. Shell output, logs, screenshots via `exec-out`, and forwarded traffic
never pass through the file compressor.

## Services

Select a device with `adb -s SERIAL` when several are present.

| Command | Behavior |
|---|---|
| `adb devices -l` | FW89 and the detected phone model |
| `adb shell` | Interactive line input, Backspace, Ctrl-C to clear a line, Ctrl-D or exit to leave |
| `adb shell ps`, `adb shell fw89 help` | NSH and FW89 commands, with separate stderr and status over shell v2 |
| `adb shell fw89 dmesg -w` | Follow the current RAM log and future lines until disconnect |
| `adb logcat`, `adb logcat -d` | Follow or dump the same text. No Android buffer selection or tag filtering |
| `adb exec-out screencap -p > screen.png` | PNG of the RGB565 UI. Hardware-converted video surfaces can be missing |
| `adb shell input keyevent UP` | Inject one press and release by FW89 key or role. DPAD directions and center also accept Android codes 19–23 |
| `adb push report.txt /data/report.txt`, `adb pull /data/fw89var/logs/` | SYNC v1 and v2. Both accept absolute or root-relative paths. Uploads use a sibling temporary file and rename on completion |
| `adb forward tcp:8080 tcp:80` | Connect PC port 8080 to the phone's loopback port 80 |
| `adb reverse tcp:8080 tcp:80` | Listen on the phone's loopback port 8080 for connections to PC port 80. Use --list, --remove or --remove-all to manage reverse listeners |
| `adb reboot` | Run FW89's restart command on boards supporting it |
| `adb shell fw89 adb status` | Show USB selection and PAN listener state |

Each connection supports five active streams and three reverse listeners. Each stream waits
for its own write acknowledgement. Commands run in separate NuttX tasks. A disconnect closes
their pipes. An already running operation may finish after its client goes away. Input that a command
no longer reads is acknowledged and dropped, and its last output and exit status still arrive. A
forwarded connection that the phone's server doesn't take within 10 seconds is refused. Interactive
mode is a line editor, with the [debug console's](debug-console.md) command set. The log
reader has its own cursor, reports overwritten bytes, and never forces a flash write.
File metadata, Android apps, package management, Binder and JDWP are outside the protocol subset.

## Tests

The Linux host tests use an isolated adb server and a temporary HOME. Configure with adb on
PATH and pySerial available to the Python interpreter. With libslirp installed, they also
exercise the Internet relay against a local UDP server with loopback access off and on.
`adb-raw` and `adb-usb-restart` speak the protocol themselves and need no adb tool.

```sh
cmake -S test/host/adb -B build/adb-host
cmake --build build/adb-host
ctest --test-dir build/adb-host --output-on-failure
```

The `adb` emulator test covers serial and USB, including Internet setup, an ARP exchange,
route and DNS restoration, repeated uploads and byte-for-byte
readback on the phone filesystem, a mounted FAT card on the S75, and the saved USB switches
across restarts on the S66. The EL71 and S66 Bluetooth local network test also opens an
authenticated shell through the emulated PAN. See [testing.md](testing.md).
