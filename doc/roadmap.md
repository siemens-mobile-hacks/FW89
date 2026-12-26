# Roadmap

What is still open in FW89: planned features, known limits, and what has not been checked on real
phones. What works is described by the documents in [README.md](README.md); an item leaves this list
when it is done.

## Planned

| Item | Where it stands |
|---|---|
| EDGE (EGPRS) | FW89 announces GPRS only. Needs the DSP's EDGE support and the emulator's silent EGPRS uplink fixed ([gsm.md](gsm.md)). Changes that assume GPRS only, such as `rlcmac-gprs-sns.patch`, must stay easy to undo |
| SGOLD parity | the x65/x75 phones' image lacks telephony, Bluetooth, battery protection and more: [sgold-parity.md](sgold-parity.md) lists each difference with its plan, [sgold-port.md](sgold-port.md) the phones |
| FW89's own audio routing | the stock's audio routing script runs in FW89's interpreter (D85). A description of FW89's own would replace it, and the script would stay only as a test's reference ([hw/audio-scripts.md](hw/audio-scripts.md)) |
| Bluetooth hands-free | calls over a Bluetooth headset or a car kit (HFP and HSP), as the stock has them; not its serial, dial-up, SIM and sync services ([bluetooth.md](bluetooth.md)) |
| Camera flash | the stock uses it for pictures and as a torch. First the stock's battery limits have to be copied: at a low charge the flash pulls the voltage down |
| Apps from the internet | packages install from files only; an internet store needs a signed index ([apps-store.md](apps-store.md#open)) |
| SSH and SFTP over the serial cable | worked out, not scheduled: [below](#ssh-and-sftp-over-the-serial-cable) |

## Known limits

| Area | Limit |
|---|---|
| Battery on the SGOLD phones | the S66, S65 and CX70 warn and switch off at voltages FW89 chose, not tried with a real battery running out; **the other SGOLD phones have no battery reading, no warning and no switch-off** ([sgold-parity.md](sgold-parity.md#battery-protection-on-three-phones-only)) |
| Memory card on the SGOLD phones | read-only on the S66 and S65, none on the CX75 and M75 ([sgold-parity.md](sgold-parity.md)) |
| Data connection | an app can't tell a connection still coming up from no service, so a page asked for too early fails with *No such host* ([browser.md](browser.md#open)) |
| Clock | sets itself only when the network sends its time, and not every network does (Settings > Date and time > Internet time asks a server); without a set clock no `https://` page loads |
| TLS | the root certificates are compiled in, with no way to add one; the random numbers rest on interrupt timing and ADC noise ([browser.md](browser.md#open)) |
| Camera | the S75 takes no pictures: its camera hangs on the W2182, whose camera bridge FW89 doesn't drive ([hw/camera-stock.md](hw/camera-stock.md)) |
| Alarm | rings only while the phone is on: nothing starts it from the RTC ([ui/README.md](ui/README.md#alarm)) |
| Contacts | those on the SIM card can't be read; there is no sync, other than .vcf files |
| Calendar | no alerts for events; a countdown ends only while its app runs |
| Text | pages in legacy encodings show wrongly in the browser; nobody who reads CJK has judged the 12 px font on the 132 × 176 screens |
| Core updates | FW89 itself is updated with the cable only ([apps-store.md](apps-store.md#open)) |

## To check on real phones

FW89 is accepted in the emulator, so these are the points where a phone may differ:

- **Charging:** the PMIC has cut the power for battery overvoltage while FW89 charged. Charging tests
  on the EL71 and S68 are paused, and the fix isn't bench-checked:
  [hw/charging-overvoltage.md](hw/charging-overvoltage.md) says what to verify first.
- **Battery life and deep sleep:** the measurements to make are in [sleep.md](sleep.md#open).
- **Watchdog turn-offs** seen on an S75, not explained: [logs.md](logs.md#open).
- **Data:** after a transfer the uplink can stay silent for 20–25 s ([gsm.md](gsm.md#open)).
- **Video:** the playback rates of H.263 and H.264 on the EL71, any playback rate on the S75, and
  the recording rates of the current version; the direct (VUY) picture on the S75's panel
  ([video.md](video.md), [display-path.md](display-path.md)).
- **The PD161971A panel** of a prototype E71: its picture ([hw/display.md](hw/display.md)).
- **USB:** listing and eject times, and PC writes on the S75 ([usb.md](usb.md#open)).
- **Restart** ([hw/watchdog.md](hw/watchdog.md)), call audio and network features that the
  emulator's cell lacks, such as frequency hopping ([gsm.md](gsm.md)).
- The procedure and its status per phone: [hardware-bringup.md](hardware-bringup.md).

### SSH and SFTP over the serial cable

Worked out far enough to start, waiting for the owner to schedule it.

- **Transport.** Dropbear ([pan-ssh.md](pan-ssh.md)) needs only a byte stream. A console or AT
  command, in the manner of `AT^SQWE` for OBEX ([obex.md](obex.md)), hands USART0 to one Dropbear
  session, run as for an inetd connection. The session's end, or `+++` with the guard
  times, gives the port back to the console. The PC needs only OpenSSH:
  `ssh -o ProxyCommand="socat - /dev/ttyUSB0,b921600,raw,echo=0" fw89@phone`, or a helper or
  sieobex option that sends the switch command first.
- **Speed.** The line limits it, not the cipher: the ARM926 encrypts far faster than 921600
  baud (about 90 KB/s) carries, and SSH framing costs a few percent. With the negotiated speed
  it matches OBEX.
- **Login.** As on PAN: a per-session password chosen on the phone, or a key.
- **SFTP.** Dropbear hands the `sftp` subsystem to an external `sftp-server`. FW89 would add one
  as a built-in program, started the way Dropbear starts NSH. OpenSSH's `sftp-server` is
  BSD-licensed and about 30–50 KB. That gives `sftp`, `scp` (OpenSSH's scp now uses SFTP), `sshfs`
  and file managers, over the cable and over PAN alike.
- **Costs.** About 30–50 KB of image. The console is unavailable while a session holds the port,
  as in OBEX mode today.
