# FW89 Bluetooth VM test record

## Linux profile results

The latest EL71 rerun used upstream master `dd0ab6e4fe`, BSP
`911eaba592` and QEMU `0831352cbc`. Relative to the Linux guest run
on `f279b37cfa`, only the emergency startup keys in the ELKA board
file changed. The launcher and QEMU were identical. The private build
at the default path used the updated board tree. Discovery, wrong PIN,
retry, PAN DNS/HTTP, disconnect, power-off, local DHCP and two successive
interactive SSH logins passed on the updated revision. Gamepad release
on entering the switcher and headset SBC fallback also passed.

The native results below use the Linux guest described in the FTP section.
See [Linux profiles](doc/bluetooth.md#linux-network-gamepad-and-audio)
for connection commands. The devices used a private virtual radio.

* **Bonds**. Join network from FW89 to a BlueZ NAP with a DHCP server
  on its bridge. Linux reported Bonded yes. Booting a copy of the saved
  data with the updated firmware restored the connection and obtained
  another lease without a new PIN request. Enable `emu.py start --rw`
  on the disposable image and reuse the run directory's `flash.bin`
  after stop. Forget on FW89 and remove in BlueZ cleared both records.
  The phone still required a new PIN after reboot.
* **PAN**. With Linux as NAP, FW89 obtained 192.168.71.4. With FW89 as
  NAP, Linux obtained 192.168.89.2 via DHCP and pinged 192.168.89.1 in
  both modes. Local mode left routes and DNS alone. Internet via PC set
  both via .2. The guest answered DNS for fw89.test and served a 72-byte
  page on 192.0.2.1. FW89 loaded it with HTTP 200 and restored the prior
  routes and DNS on disconnect. No public uplink or NAT was used.
* **SSH**. OpenSSH reached NSH using a phone-generated password. Show,
  Hide and rotation worked. Stopping with an active shell and restarting
  exposed two crashes. Dropbear now exits its socket wait before teardown
  and clears stale options before reloading host keys. Key-only mode
  persisted, declined password login and accepted a dedicated ECDSA
  P-256 key. Disconnecting PAN stopped the phone's server and removed
  the interface. A client can still wait for its own TCP timeout. The
  private radio restart test uses a client reset after server close.
  An orderly simulated FIN exchange left the port busy on immediate
  rebind. The native Linux restart succeeded.
* **Gamepad**. Linux evtest received axis and button presses, holds and
  releases. Opening Running apps with button 2 held originally left it
  pressed. After the fix evtest received BTN_EAST value 0. Disconnect
  removed the input device.
* **Audio**. PipeWire 1.6.2 and WirePlumber 0.5.13 routed the phone's
  SBC stream to a virtual speaker in both connection directions. A
  monitor capture of a 440 Hz tone showed about 442 positive crossings
  per second in steady intervals, silence during pause and output after
  resume. On the 48 kHz PC route, a 15 s stereo 44.1 kHz WAV used
  about 21 s of decode time before the direct filter and 7.5 s after.
  The phone no longer reported decoder overload. With three frames per
  packet the native trace showed 1,875 packets at 48 kHz and 1,723 at
  44.1 kHz, with continuous RTP sequence numbers and sample timestamps.
  Across eight plays the phone recorded zero underruns. Two speaker
  captures had no gap over 20 ms. Others had intermittent pauses of up
  to 191 ms. Increasing the guest's audio buffer did not resolve these.
  Profiling late packets on the independent receiver found the phone
  [programming flash](doc/emu-gaps/2026-12-18-flash-programs-slow.md#real-time-bluetooth-playback-on-el71-2026-12-20).
  The private peer decoded 440 Hz for both SBC and AAC in each direction.
  On the shared default build at `dd0ab6e4fe`, `--sustained` passed for
  PC-initiated 48 kHz SBC (7,500 packets) and 44.1 kHz AAC (2,584 packets).
  Each minute had continuous timestamps and zero phone underruns.
  This PipeWire installation had no AAC plugin.
  The headless guest's bluetoothd exited during some profile
  transitions. A fresh daemon with the same bond allowed the next test.

The explicit desktop pairing issue below remains open. No physical
headset, handset, Android tether or full graphical KDE session was tested.

## Native FTP update

Tested upstream master `f279b37cfa` with QEMU `0831352cbc` after the camera
input update. The shared checkout was older, so tests used a private mount
of the new build at FW89's default emulator path. Recheck the shared build
before the next run.

The EL71 now holds an early profile request pending until encryption,
reports read-only permissions in listings and replaces existing uploads
on the phone's no-replace filesystem. Settings shows the PIN in an outlined
field. See [Linux file browsing](doc/bluetooth.md#linux-file-browsing)
for the client commands.

The workspace guest (Linux 6.12.118) has no Bluetooth socket family, no
`/dev/vhci` and no matching hci_vhci module. Native tests used an isolated
Linux 7.0.0-14-generic guest with hci_vhci, rfcomm, system and user D-Bus,
BlueZ 5.85 and a virtual controller. The guest ran the same btvirt command
described below. A virtio serial port relayed its BR/EDR socket to the
phone emulator. No physical adapter was used.

* For a fresh pair, start a KeyboardDisplay agent and make it the default
  **after** loading KDE's BlueDevil module in a headless session. Initiate
  FTP from obexctl. Explicit `bluetoothctl pair` can hit a separate
  [btvirt collision](doc/emu-gaps/2026-12-19-btvirt-pairing.md).
* BlueZ browsed Data, downloaded known.txt, refused private access and
  writes in read-only mode, and round-tripped 64 KiB in read/write mode.
  Replacing the 64 KiB file with 22 bytes and reading it back passed.
  A Unicode upload, listing, download and deletion passed. Cancelling
  a replacement in obexctl preserved the original bytes.
  `mkdir` entered the created directory. Use `cd ..` before removing it.
* Disconnect obexctl and authorize the PC again on FW89 before using
  KDE. BlueDevil 6.6.7 with kioclient 6.6.4 browsed the folder and copied
  64 KiB byte for byte with exit status 0. A 22-byte copy matched on disk
  but the client was still waiting after 12 seconds. On repeat, BlueZ
  reported all 22 bytes transferred and complete in one D-Bus signal,
  then removed the object. The bytes matched and kioclient still needed
  a timeout. Sending length before body in a separate response also
  timed out for 0, 1 and 22 bytes, so the server keeps the single
  response. All three completed in obexctl with exact hashes. The full
  graphical desktop remains untested.
* Pairing through FTP produced a nonpersistent Linux key. The storage
  result differed when FW89 initiated PAN as described above.

One 64 KiB PUT and GET per rate on `f279b37cfa`, measured in the guest
from submitting each obexctl command to seeing transfer completion, took
3.58 s and 0.89 s at 921600 and 2.98 s and 0.41 s at 3250000. Both
downloads matched the upload. These single observations include guest
processing and polling time. Keep 921600 as the default. One concurrent
private-radio run timed out before the first ACL connection. Isolated
read-only and reconnect runs passed on this revision.

The original setup and baseline follow for reference.

## Start here

Continue on the local FW89 branch `fw89-bt-next` in
`/workspace/FW89-wt/bt-next`. Read `AGENTS.md` and `BRIEF.md` there.
The first goal is to browse **Data** on the emulated EL71 using the Linux
VM's native BlueZ OBEX client, download a known file byte for byte, then
repeat from KDE. Fix FW89 interoperability problems and add regression
coverage. Test in the emulator before any handset trial.

**Web-tools is out of scope.** Leave that repository alone. The custom
Bluetooth service and second RFCOMM channel were removed. Ignore any earlier
roadmap that asks for browser support. Keep the existing cable service working.

The checkout is separate from `/workspace/FW89` on main. Both main checkouts
had unrelated local edits. Do not reset them. The firmware commits are local,
based on `020e48b4`. Commit `9712c6a0` implemented Bluetooth and `3014d965`
removed the extra service. Use the branch tip, which also contains this file.
If the worktree is missing, check `git -C /workspace/FW89 worktree list` and
`git -C /workspace/FW89 branch --list fw89-bt-next` before creating anything.
A fresh clone of upstream alone lacks these changes. If transferring the
incremental bundle, run the following in a FW89 clone containing the base
commit and without an existing task branch.

```sh
git bundle verify /path/to/fw89-bluetooth.bundle
git fetch /path/to/fw89-bluetooth.bundle refs/heads/fw89-bt-next:refs/heads/fw89-bt-next
git worktree add /workspace/FW89-wt/bt-next fw89-bt-next
```

## What Docker established

* EL71, E71, S75 and S68 passed virtual H4 readback through 3.25 Mbaud.
  Keep 921600 as default with reset fallback to 115200. Faster rates are
  experimental. On EL71 one 32 KiB encrypted run measured PUT/GET request
  intervals of 530/430 ms at 921600 and 410/220 ms at 3250000. These omit
  the first inbound and last outbound transmission. Measure whole transfers
  separately. See [UART notes](doc/hw/bluetooth.md).
* The private virtual PC exercised FTP, read-only enforcement, Unicode files,
  private directory denial, DHCP in both NAP modes, interactive OpenSSH
  key login, simulated reverse DNS/HTTP, outgoing Android-style PAN, gamepad
  reports and decoded 440 Hz AAC-LC/SBC audio in both connection directions.
  A simulated headset rejected AAC and played the SBC fallback.
* After removing channel 2, the EL71 debug build, lint and seven targeted
  host tests passed. Standard FTP and `--reconnect` each checked that only
  one FTP record was visible, channel 2 was refused and a 32 KiB file
  round-tripped. One concurrent run timed out before its first ACL link.
  The isolated retry passed discovery, encrypted reconnect without a PIN
  and a header-first upload. Recheck initial connection timing in the VM.
* Host tests covered 64 bonds, refusal at capacity and slot reuse, generated
  password rotation, and Settings on both screen sizes. Real password login,
  native desktop clients, real Internet forwarding, long playback and radio
  hardware still need verification. The isolated PC implements a small subset
  of each protocol. Its success does not establish desktop compatibility.
* Docker lacked `/dev/vhci` and `/dev/net/tun`. The following Linux adapter
  procedure is a **proposed VM test**, still unverified. macOS requires a
  separate compatible host and Bluetooth path.

## Prepare the Linux VM

Use the VM that mounts the workspace at `/workspace`. Check the kernel before
spending time rebuilding. Run the desktop clients in a logged-in user session
with a session D-Bus. Check for BlueZ, bluetoothd, bluetoothctl, btmon, the
user obexd service and obexctl. For later cases check KDE/Bluedevil, NetworkManager,
OpenSSH, PipeWire/WirePlumber, FFmpeg and evtest.

```sh
cd /workspace/FW89-wt/bt-next
git status -sb
git submodule status third_party/libsbc
uname -r
ls -l /dev/vhci /dev/net/tun
bluetoothctl list
command -v bluetoothctl btmon obexctl ffmpeg
```

The Linux adapter needs Bluetooth BR/EDR and HCI VHCI support. If absent,
check the guest kernel configuration and try `sudo modprobe hci_vhci` in
the VM. Check `rfcomm`, `bnep`, `hidp` or `uhid` as needed. TUN is only
needed for host setups that use it. If VHCI cannot be created, report the
guest kernel, device permissions and module error. A private H4 socket
alone cannot appear in KDE. Do not attach a real adapter as a substitute.

Use the shared default emulator. Docker used revision `902ba35e62`. The
other path below supplies only the BlueZ utility. Check both executables
are usable in the guest. If necessary see `tools/emu/bt_peer.py` for building
the utility with private socket support. Initialize missing pinned submodules
per project instructions. Google libsbc is pinned at `6e50565`.

```sh
export PMB887X_EMU=/workspace/pmb887x-emu-latest/build/pmb887x-emu
export BTVIRT=/workspace/pmb887x-emu-bt/build/bluez/emulator/btvirt
export FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin
export FW89_FULLFLASH_E71=/workspace/fullflashes-untracked/e71.bin
"$BTVIRT" -h
source .venv/bin/activate
python tools/fw89.py build --board el71 --debug
python test/emu/bluetooth_files_test.py --no-build --name bt-vm-baseline --reconnect
```

These are the Docker paths. Verify them first. Recreate the Python environment
using the project setup if the VM cannot use it. Use only disposable flash
outputs. Keep fullflashes, keys, captures and build artifacts out of commits.

## First native session

Use a new short private directory under the task worktree. Run one btvirt
process with **both** a Linux VHCI controller and a BR/EDR H4 server. The
option arguments are attached. Run it as a user with access to /dev/vhci
so the emulator can access its sockets. Leave this terminal open.

```sh
mkdir -p tmp
radio=$(mktemp -d "$PWD/tmp/bt.XXXXXX")
echo "$radio"
"$BTVIRT" -B -l1 -s"$radio"
```

In a second shell in the same worktree, activate the same environment and
exports. Substitute the printed directory. Check for a new adapter compared
with the initial list. Select that adapter explicitly in bluetoothctl and
make it powered, discoverable and pairable. Register a KeyboardDisplay agent
if the desktop has no agent. Keep it running. Do not run bt_peer.py alongside
this setup. It starts another isolated radio.

```sh
radio=/absolute/path/printed/above
test -S "$radio/bt-server-bredr"
bluetoothctl list
mkdir -p tmp/vm-data
printf 'FW89 native FTP check\n' >tmp/vm-data/known.txt
python tools/fw89.py flash --board el71 --debug --base "$FW89_FULLFLASH_EL71" \
  --data-dir tmp/vm-data --out tmp/vm-el71.bin
python tools/emu/emu.py start bt-vm-native --device siemens-el71 \
  --flash tmp/vm-el71.bin --serial --gsm off --bt-socket "$radio/bt-server-bredr"
```

1. Open Settings → Bluetooth on FW89, power on, search and select the VM
   adapter. Use Left/Right to select read-only file sharing. Enter matching
   digits on first pairing. Confirm with Center, then initiate from Linux
   within two minutes. Legacy pairing on BRF6150 requires a PIN. Keep it
   visible and digit-only. For an existing bond press Center with no PIN.
2. Pair from the chosen Linux adapter. In the user session check
   `obexctl help` for FTP target syntax, typically `connect PHONE_MAC ftp`.
   Expect service 0x1106 on RFCOMM channel 1. Verify Data/known.txt with
   `cmp` against the fixture. Check the private fw89var tree is inaccessible.
   Refuse writes in read-only mode. Reopen in read/write mode for create,
   replace, interrupted upload, Unicode listing, download and delete.
3. Repeat in KDE. Distinguish an Object Push-only UI from an FTP client.
   Check whether Linux caches the selected profile's SDP record across
   mode changes. Check separate pairing, service discovery and data links
   without another PIN. Confirm a second peer is refused.
4. On failure correlate btmon with `build/run/bt-vm-native/serial.log`.
   Locate the first failed stage among HCI authentication/encryption, SDP,
   L2CAP, RFCOMM negotiation and OBEX CONNECT. Keep captures private because
   they may contain pairing material or file contents. Review
   `services/bluetooth/src/{service,link,sdp,rfcomm}.c` and `lib/obex/src/server.c`.
   Follow the project emulator-gap procedure for a missing model.

## Follow-up acceptance

* Benchmark a larger known file both ways with byte comparison and elapsed
  time. Repeat at the default speed and, in a debug session with Bluetooth
  off, `fw89 bt bench 3250000`. Check disconnect, immediate retry and reboot
  with the same disposable data volume. Verify forgetting a bond on both sides.
* Test Linux PANU joining the phone NAP. Phone 192.168.89.1, PC 192.168.89.2
  via DHCP. Local mode must preserve the phone's other routes. Internet via
  PC uses .2 for gateway and DNS. Test with an isolated VM uplink and resolver,
  then restore any temporary routing changes. See [SSH setup](doc/pan-ssh.md).
* Verify `ssh -p 2222 fw89@192.168.89.1` using the phone-generated password.
  Check Show/Hide, stop and rotate, disable password login and use an ECDSA
  P-256 public key in `/data/fw89var/settings/authorized_keys`. Verify password
  refusal in key-only mode and session teardown on PAN disconnect.
* Test real BlueZ/PipeWire A2DP negotiation, pause/resume and sustained
  playback. Check HID gamepad with evtest, including held keys, focus loss
  and disconnect. See [profile tests](doc/bluetooth.md) for isolated reruns.

Stop with `python tools/emu/emu.py stop bt-vm-native`, then stop the private
btvirt, restore VM settings and clean only this session's run folders per
AGENTS.md. Report client and kernel versions, passes, failures, measurements,
remaining hardware work and any new commits. Keep the branch local unless
the owner requests publication or integration.
