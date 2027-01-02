# SSH over Bluetooth PAN

How to reach the phone's SSH server over a Bluetooth network, directly from a PC or through an
Android phone. Pairing and modes are in [bluetooth.md](bluetooth.md).

## Direct PC connection

In the PC's device menu under Settings → Bluetooth, choose **Mode → Local network** or **Mode → PC
as gateway**, then **Connect**. Start the network connection on the computer as PANU. FW89 is the
NAP at 192.168.89.1/24 and offers one DHCP lease, 192.168.89.2. A static .2 address on the PC also
works. Leave the PC's default route on its existing uplink.

- **Local network** leaves the phone's default route and DNS alone.
- **PC as gateway** sets both to 192.168.89.2 for this session. Cellular data that connects or
  changes meanwhile leaves them alone, and its DNS server is used once the session ends. The computer
  must provide IPv4 forwarding, NAT or an upstream return route, and a DNS resolver on .2. Permit
  forwarding from this PAN to the intended uplink only.

The NAP role decides only who accepts the Bluetooth network connection. Either side can provide the
Internet.

For a network shared by Android, turn on Bluetooth tethering there and choose **Use tethering** on
FW89. FW89 connects as a PANU and gets an address from DHCP. **Phone IP** is the address to use for
SSH. The gateway can be a different machine from the Bluetooth peer.

## The package

The server, its shell NSH and its ciphers are the library package `ssh`, *SSH server*. EL71, E71, S75, S68
and C81 have it preinstalled. The SGOLD phones get it as a file beside the install files,
`…_SGOLD_SSH_server.pkg89`: copy it to the phone or the card and open it in Files. Without it the Bluetooth
screen's **SSH server** row says *Not installed*.

- **When it is opened:** `services/bluetooth/src/ssh_library.c` opens the library when the server is switched
  on and closes it once the server's task and its shells are gone: both run the library's code. Running, the
  server takes about 71 KiB of RAM, and 135 KiB with a shell open. Almost all of it comes back when it stops.
- **The store writes only while no library is open**, so installing, updating or uninstalling any package stops
  a running server first, and the store says so. While a shell's command still runs (below), the store changes
  nothing and says that it couldn't close the server.
- **What it consists of:** Dropbear and nshlib as the NuttX tree builds them (`libapps.a`), with
  `os/nuttx/adapters/ssh.c`, linked in `sdk/CMakeLists.txt`. Images link neither. Images have
  NSH for their console besides. `os/nuttx/apps-patches/dropbear.patch` makes Dropbear use its own ciphers and
  check the password against the one in RAM, so the image needs neither NuttX's `/dev/crypto` nor a password file.
- **What stays in the image:** the pseudo-terminal driver (2.4 KB), and the C library and kernel calls the
  package uses, 79 names in `sdk/exports-firmware.txt` with 2.3 KB of export table.
- **Room:** it takes 188 KiB of the apps area. Beside all the default packages it just fits the 8 MiB of the
  SGOLD phones' layout A; removed there, it may not go in again until something else is uninstalled.
- **Test:** `test/emu/bluetooth_files_test.py --network package`.

## Server controls

SSH is off until you turn it on, in each network session, and dropping PAN stops it. Once the
Bluetooth screen shows an address, open **SSH server** and switch it on. From the directly connected
PC use `ssh -p 2222 fw89@192.168.89.1`; over tethering use the phone's assigned IP. The login gives
full NSH access. Check the host key, and stop the server when finished.

A stop, by the switch, with PAN or by the store, ends the connections at once, and a shell ends at its prompt.
A command that doesn't look at the terminal goes on: a long `cp` finishes its copy. It is never cut off, as it
may hold the lock of the drive it writes to. `platform_ssh_stop()` waits 2 s at most, with *Stopping…* in the
switch's row; after that the screen says
*SSH stops when its running command ends*, and until then the server can't be switched on again. A command that
never ends runs until the phone is restarted.

The server resets the connection it ends (`SO_LINGER` of 0 s), so its port is free at once and it can be switched on
again. If it ends by itself, the screen says *Couldn't start SSH*. So it does for up to two minutes after the server
closed a connection for another reason, such as a login that took too long.

The phone's host key is `/data/fw89var/settings/ssh.host`, and the Bluetooth link keys are in
`/data/fw89var/settings/pan.keys`. Treat both as private.

- **Password:** the phone generates one at the first start (`Fw!7` and 15 random characters). **Show
  password** reveals it, **Hide password** clears the display. Enter it only at the PC's SSH prompt.
  It lasts until **Generate new**, a change of the login mode or the end of the PAN session, and is
  never saved.
- **Password login** off permits public keys only. That choice is kept across restarts and needs a
  key file. Stop the server before changing the password or the login mode.

For public key login generate a dedicated ECDSA P-256 key on the PC, the only type accepted:

```sh
ssh-keygen -t ecdsa -b 256 -f ~/.ssh/fw89
ssh -i ~/.ssh/fw89 -p 2222 fw89@192.168.89.1
```

Before the second command, install the **public** line from `~/.ssh/fw89.pub` in
`/data/fw89var/settings/authorized_keys` over the trusted cable or when preparing the flash. Keep
the private file on the PC. Use one OpenSSH public key per line, 16 KiB in all at most. The server
reads the file when it starts, so restart it after editing.

## Android tethering

If the PC can reach FW89 directly, use `ssh -p 2222 fw89@PHONE_IP`. If Android separates Wi-Fi and
tethered devices, copy `tools/pan_ssh.py` to the Android phone and run it there with Python 3, for
example in Termux. Give the three actual IPv4 addresses in this order:

```sh
python3 pan_ssh.py ANDROID_WIFI_IP PC_WIFI_IP FW89_PAN_IP
```

On the PC run the command the relay prints. Check the host key on the first connection. The relay
accepts only the given PC address and forwards the encrypted stream without handling the password.
Use a trusted LAN. The PC must be able to reach Android on TCP 2222 and Android must be able to
reach the PAN client; Wi-Fi client isolation may prevent this. Stop the relay with Ctrl+C when done.

There is no SSH or SFTP over the serial cable; a design is in
[roadmap.md](roadmap.md#ssh-and-sftp-over-the-serial-cable).
