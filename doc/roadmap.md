# Roadmap

What is still open in FW89: planned features, known limits, and what has not been checked on real
phones. What works is described by the documents in [README.md](README.md); an item leaves this list
when it is done.

## Planned

| Item | Where it stands |
|---|---|
| EDGE (EGPRS) | FW89 announces GPRS only. Needs the DSP's EDGE support and the emulator's silent EGPRS uplink fixed ([gsm.md](gsm.md)). Changes that assume GPRS only, such as `rlcmac-gprs-sns.patch`, must stay easy to undo |
| SGOLD parity | the x65/x75 phones' image lacks telephony and more: [sgold-parity.md](sgold-parity.md) lists each difference with its plan, [sgold-port.md](sgold-port.md) the phones |
| FW89's own audio routing | the stock's audio routing script runs in FW89's interpreter (D85). A description of FW89's own would replace it, and the script would stay only as a test's reference ([hw/audio-scripts.md](hw/audio-scripts.md)) |
| Bluetooth hands-free | calls over a Bluetooth headset or a car kit (HFP and HSP), as the stock has them; not its serial, dial-up, SIM and sync services ([bluetooth.md](bluetooth.md)) |
| Camera flash | the stock uses it for pictures and as a torch. First the stock's battery limits have to be copied: at a low charge the flash pulls the voltage down |
| Apps from the internet | packages install from files only; an internet store needs a signed index ([apps-store.md](apps-store.md#open)) |
| Internet over the USB cable | the phone as a disk and a network card at once, online through the PC. Planned for later, after the SGOLD phones' calls and data: [below](#internet-over-the-usb-cable) |
| SSH and SFTP over the serial cable | worked out, not scheduled: [below](#ssh-and-sftp-over-the-serial-cable) |

## Known limits

| Area | Limit |
|---|---|
| Battery on the SGOLD phones | they warn and switch off at voltages FW89 chose, not tried with a real battery running out; **a phone FW89 doesn't know has no battery reading, no warning and no switch-off** ([sgold-parity.md](sgold-parity.md#battery-protection)) |
| Memory card on the SGOLD phones | reads and writes on the S66, S65, SP65, CX75 and M75 as their stocks do, in the emulator only: a phone has to confirm it ([hw/sgold-s66-card.md](hw/sgold-s66-card.md#to-test-on-a-phone)) |
| Data connection | an app can't tell a connection still coming up from no service, so a page asked for too early fails ([browser.md](browser.md#open)) |
| Clock | sets itself only when the network sends its time, and not every network does (Settings > Date and time > Internet time asks a server); without a set clock no `https://` page loads |
| TLS | the root certificates are compiled in, with no way to add one; the random numbers rest on interrupt timing and ADC noise ([browser.md](browser.md#open)) |
| Camera | the S75's, behind the W2182, has only run in the emulator ([camera.md](camera.md#checking-an-s75)); the SGOLD phones' isn't driven |
| Contacts | those on the SIM card can't be read; there is no sync, other than .vcf files |
| Browser | Agave's texts are in English only ([browser.md](browser.md#agave)) |
| Text | nobody who reads CJK has judged the 12 px font on the 132 × 176 screens |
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

### Internet over the USB cable

Planned for later (owner, 2026-12-27), not started. With the cable in, the phone would be the disks of
[usb.md](usb.md) and a network card in one USB device, and go online through the PC. It helps the SGOLD phones
without a Bluetooth controller most (CX65, CX70, M65, C65, C6V, C72, SL65, C75, ME75, CF75): besides GPRS it
is their only way online. It is meant for every phone with FW89's USB disk.

- **What gets online:** the App store with updates and Upload logs, Internet time, and Agave where it is
  installed. Apps need no change: they use the IPv4 stack.
- **What is there already:** Bluetooth PAN's *PC as gateway* does the same over the radio.
  `platform/pan_net.h` takes Ethernet frames of up to 1514 bytes and an address lease. The DHCP client is
  inside `services/bluetooth/src/pan.c`, tied to the Bluetooth link, and has to become a part that both use.
- **The USB device:** a composite one, mass storage plus one network function. Today `hal/src/usb/usb.c` has
  one bulk endpoint each way and the BSP's descriptors for one function. The controller has registers for
  endpoints 0 to 10; a network function needs two bulk endpoints and one interrupt endpoint more. **To verify first:** that
  the FIFO memory holds them on the PMB8875 as on the PMB8876, and what the interrupt handler and the
  suspend and resume paths assume about a single function.
- **Which network class:** CDC-ECM works with Linux and macOS, CDC-NCM and RNDIS are the candidates for Windows.
  Check what each Windows version loads without a driver before choosing. The composite device needs a USB
  identity of its own, as Windows remembers a device by it.
- **The PC's side:** it has to share its connection: *Shared to other computers* in NetworkManager, *Internet
  Connection Sharing* on Windows, *Internet Sharing* on macOS. An Android phone as the USB host doesn't
  normally do that.
- **On the phone:** the disk goes on as D145 has it; ejecting it must not end the network, and the network must not
  keep a disk from being given back. While the card is the PC's, a download goes to the phone's own
  memory. Open: whether the network is always offered or by a setting, whether it goes before GPRS and
  Bluetooth, and what the USB screen says about it. Agave and the App store have to count USB as a network where they ask
  for Bluetooth today (`lacks_network()`, `ui/appmgr/appmgr.c`).
- **Speed:** USB 1.1 full speed, under 1 MB/s at the very best. Measure it.
- **Risk:** USB has run on a real S75 and E71, never on a real SGOLD phone.

Order of work:

1. The disk alone is confirmed on a real SGOLD phone ([usb.md](usb.md#to-test-on-a-phone)).
2. The composite device in the emulator on the S75, with Linux over USB/IP: both functions at once, ejecting,
   unplugging, sleep of the PC. The disk's tests stay as they are and pass.
3. The shared DHCP client and the network on the phone; the App store and Agave load through it.
4. The same on an SGOLD image, then Windows and macOS, then the phones: S75 first, as its disk is known to work.
