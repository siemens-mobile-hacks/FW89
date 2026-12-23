# SSH over Bluetooth PAN

How to reach the phone's SSH server over a Bluetooth network, directly from a PC or through an
Android phone. Pairing and modes are in [bluetooth.md](bluetooth.md).

## Direct PC connection

In [Bluetooth Settings](bluetooth.md) open **Local network** and choose
**Local network** or **PC as gateway**. Initiate the network connection on the computer as
PANU. FW89 is the NAP at 192.168.89.1/24 and offers one DHCP lease at
192.168.89.2. A static .2 address on the PC also works. Leave the PC's
default route on its existing uplink.

Local mode leaves the phone's default route and DNS alone. PC as gateway
sets both to 192.168.89.2 for this session. The computer must provide IPv4
forwarding, NAT or an upstream return route, and a DNS resolver on .2.
Permit forwarding from this PAN to the intended uplink only. The NAP role
determines who accepts the Bluetooth network connection. Either side can
provide Internet routing.

For a network shared by Android, enable Bluetooth tethering on Android
and choose **Use tethering** on FW89. FW89 initiates the connection as a
PANU and gets an address from DHCP. **Phone IP** is the address to use
for SSH. The gateway can be a different machine from the Bluetooth peer.

## Server controls

After an address appears, open SSH server and switch it on. Use
`ssh -p 2222 fw89@192.168.89.1` from the directly connected PC, or substitute
the phone's assigned IP for an outgoing PAN. The login provides full NSH
access. Check the host key and stop the server when finished.
The phone's host key is `/data/fw89var/settings/ssh.host`; treat it as private.
SSH is opt-in for each network session, and dropping PAN stops it.

The phone generates a password automatically on first start. **Show** reveals
the current password and **Hide** clears the display. Enter it only at the PC's
SSH prompt. Stop the server to generate a replacement or turn password
authentication off. The generated password lasts until rotation, a change
of login mode or PAN disconnect. The key-only preference persists across boots.

For public key login generate a dedicated ECDSA P-256 key on the PC.

```sh
ssh-keygen -t ecdsa -b 256 -f ~/.ssh/fw89
ssh -i ~/.ssh/fw89 -p 2222 fw89@192.168.89.1
```

Before using the second command, install the **public** line from
`~/.ssh/fw89.pub` in `/data/fw89var/settings/authorized_keys` over the trusted
cable or when preparing the flash. Keep the private file on the PC. Use one
OpenSSH public key per line, 16 KiB total at most. The listener reads a snapshot
on startup. Restart it after editing. Key-only mode requires a key file.

## Android tethering

If the PC can reach FW89 directly, use `ssh -p 2222 fw89@PHONE_IP`. If
Android separates Wi-Fi and tethered devices, run the supplied relay on
Android with Python 3, for example in Termux. Supply the three actual
IPv4 addresses in the order shown.

```sh
python3 pan_ssh.py ANDROID_WIFI_IP PC_WIFI_IP FW89_PAN_IP
```

On the PC run the command the relay prints. Check the host key on first
connection. The relay accepts only the specified PC address and forwards
the encrypted stream without handling the password. Use a trusted LAN.
The PC must be able to reach Android on TCP 2222 and Android must be able
to reach the PAN client. Wi-Fi client isolation may prevent this. Stop
the relay with Ctrl+C when done.

There is no SSH or SFTP over the serial cable; a design is in
[roadmap.md](roadmap.md#ssh-and-sftp-over-the-serial-cable).
