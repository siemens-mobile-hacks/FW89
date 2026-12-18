# SSH over Bluetooth PAN

Enable Bluetooth tethering on Android. On FW89, open Settings with # from
the main menu. Pair in Bluetooth, wait for the PAN address and select SSH
server. Enter a fresh sequence of 12 to 16 random digits. At the PC password prompt type
`Fw!` immediately followed by those digits, without spaces. This enables full
NSH access for the current connection. Turning the switch off or disconnecting
PAN ends access. Re-enable it to choose a new password.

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

SSH and SFTP over the serial cable are designed but tabled: see
[roadmap.md](roadmap.md#ssh-and-sftp-over-the-serial-cable).
