# Bluetooth

What Bluetooth does in FW89 for the user, how to use it from a PC or an Android phone, and how to
test it in the emulator. The EL71, E71, S75, S68 and C81 have a BRF6150 on USART1; of the SGOLD phones the
S66, S65, SP65, CX75, M75 and SK65 have Infineon's BlueMoon there. Everything above the controller is
the same on all ten. The other SGOLD phones have no Bluetooth, and FW89 shows none of it on them.

The UART driver, controller sleep and the DSP audio path are in [hw/bluetooth.md](hw/bluetooth.md);
the stock firmware's controller set-up, power management and SDP records in
[hw/bluetooth-stock.md](hw/bluetooth-stock.md).

**Test status on phones.** EL71: the controller and PAN with an Android phone work. S75: file
transfer, Gamepad, PAN in both directions and PC audio were exercised with a PC. Headphone playback
needs a retest. An S66 connected and downloaded files at 5–8 KiB/s. Uploads from Nautilus
still need a handset retest. E71, S68, C81 and the other SGOLD phones are untested.

Each start logs `bluetooth: controller ready …` or `bluetooth: start failed … step=… error=…` in
`dmesg.log`.

## Pair and select a service

The Bluetooth screen lists saved devices and keeps the radio switch across restarts. **My device**
has the advertised name (up to 63 UTF-8 bytes), the address and the visibility, also kept. A hidden
phone can still accept a connection from someone who knows its address.

**Add device** runs a Bluetooth Classic inquiry without the saved devices: first 10.24 s, then 20.48
s each, followed by name lookups, repeated while the screen is open. **Stop** ends it and keeps the
list; **Search** starts a new one. A result can be selected before the search ends. BLE-only devices
can't appear.

### PINs

The BRF6150 knows legacy pairing only: no Secure Simple Pairing, no numeric comparison. Wait for a
PIN request. If the other device shows a PIN, type it on FW89 with its leading zeroes. If both ask
for one, press Generate or enter the same 1–16 digits on both. Clear removes a digit, Center
confirms. The field shows the digits, so use a fresh, unpredictable PIN somewhere private. A PC that
supports only modern pairing can't make the first bond.

The phone keeps up to 64 link keys in `/data/fw89var/settings/pan.keys`, indexed by local and remote
address, and no PIN. **Pair again** makes a new key, **Forget** removes the bond and its
preferences. At 64, forget a device before adding another.

### Start from the PC

With Bluetooth on and idle, connect from the other device and check its address in the request on
the phone. Reject (right softkey or End) or Disconnect blocks that address for five minutes; starting
a connection to it on the phone ends the block.

- An unknown device is paired first. Then **Connect** uses the saved mode or opens the picker, Center
  opens the device menu, and **Close** returns to the previous app.
- A paired device's selected incoming mode is accepted automatically after its key is authenticated.
  Without a selected mode, choose the service with Left and Right and press **Accept**.
- Saved headphones in the mode Headphones connect without a question when they are switched on, also
  while the phone's own attempts are paused, and that ends the pause. After **Disconnect** on the phone
  they are refused until **Connect** on the phone, the Auto-connect switch or a Bluetooth restart.
- Another device that connects during a link is refused, and the link stays.
- An incoming page interrupts a search on the phone. Search from one side at a time.

### Start from the phone

Open Settings → Bluetooth → Add device, select the device, confirm pairing and enter digits only if
asked. Recognised headphones connect automatically. For a saved device, **Mode** stores the choice
without connecting and **Connect** uses it. During a connection the known devices stay reachable;
opening one leaves the link in place, and a new service asks before it ends the current one.

| Select on FW89 | Where to start the connection |
| --- | --- |
| Share files → Read only or Read and write | The computer's Bluetooth file browser |
| Local network | Join from the PC; Internet routing stays unchanged |
| PC as gateway | Join from the PC, which must route traffic and serve DNS |
| Use tethering | Enable tethering on Android or sharing on a computer, then Connect on FW89 |
| Gamepad | Select FW89 in the host's Bluetooth settings |
| Play audio on PC | Connect to the phone from the PC's Bluetooth settings |
| Headphones | Make the headset available and select it on FW89 |
| Phone as speaker | Choose FW89 for media output on the sending phone or computer |

The waiting screen gives the other device five minutes and shows the time left. Only the selected
address can connect, and profile data requires authentication and encryption.

After pairing FW89 looks up the device's profiles for up to five seconds. **Mode → Refresh
profiles** repeats it; **Other modes** lists what wasn't advertised, because file browsers and HID
hosts may advertise nothing. A device that shows its address instead of a name gets the name on a
later encrypted connection or search.

### Auto-connect

Every saved device has the switch, on by default. It controls outgoing connections for Use tethering
and Headphones; incoming connections don't depend on it. FW89 tries at startup, after a radio
timeout and when the device is found again.

- A failed page is retried after 20 s, and each further miss doubles the pause, up to 21 minutes.
  Turning the screen on tries again at once.
- If the peer ends an established session, automatic attempts pause until Bluetooth or the phone
  restarts, or saved headphones connect by themselves. A manual Disconnect pauses them until the
  radio restarts or the user reconnects.
- Preferences are in `/data/fw89var/settings/pan.peers`.

## PC services

- **Share files** is an OBEX File Transfer server (0x1106, RFCOMM channel 1), read-only or
  read/write. It offers Data and a mounted MMCard. **Data/fw89var follows the selected access mode,
  including settings, Bluetooth keys and the crash reports in `Data/fw89var/logs`: grant access only
  to trusted peers.** Write mode permits creation, replacement and deletion.
  - An interrupted upload leaves the original in place: the upload is staged in `FW89BT.TMP`. Where
    the filesystem refuses to rename over a file, the original first moves to `FW89BT.BAK.<name>` and
    returns if the installation fails; after a power loss between the renames the next listing of the
    folder in a read/write session restores it. A name too long for the prefix uses `FW89BT00.BAK` to
    `FW89BT99.BAK`, which are not restored by themselves.
  - Names that start with `FW89BT`, contain `~` or end in a dot or space are hidden over Bluetooth;
    the data cable and Files show them.
  - OBEX CONNECT, or SETPATH with an empty name, goes to the drive list. The log has refused folder
    changes, with the depth but no names: 0 drive list, 1 drive, 2 folder.
  - Transfers of 32 KiB and more log body bytes and elapsed ms, those over 10 s also their progress and
    packet limits, without file names. Folder listings aren't logged.
    Settings and `fw89 bt status` show a download's percentage.
- **Local network** and **PC as gateway** make the phone a NAP: join as PANU and use DHCP. **Use
  tethering** is the outgoing PANU. See [pan-ssh.md](pan-ssh.md).
- **Gamepad** is a Classic HID gamepad. Open Gamepad on the phone: the D-pad gives two axes, 1–8 the
  buttons, Back releases held controls.
- **Headphones** makes FW89 open A2DP to the chosen sink; **Play audio on PC** lets the computer
  configure and open the stream. See [Audio](#audio).

### Diagnosing a stalled Store download over PAN

Diagnostic images print two `pan:` lines after five seconds without an advancing
TCP acknowledgement on a large transfer (32 KiB or more) or after signs of
congestion. A completed transfer can also produce this summary. Compare it
with the Store's `fetch: idle` line. The trace follows the most recent IPv4 TCP
connection with a server on port 443, starting at its SYN-ACK. It omits addresses,
ports, absolute sequence numbers and packet contents.

- `rx-end` is the furthest sequence position seen from the peer before delivery
  to the network stack. `ack` is the furthest cumulative acknowledgement taken
  from the stack for Bluetooth transmission. Both start at zero after the SYN
  and include TLS overhead and any FIN. An ACK here does not prove radio delivery.
- `ahead` counts segments starting beyond the previous high point. `behind`
  counts overlaps, including retransmissions and late arrivals. `acks` includes
  repeated ACKs (`repeats`) and window updates. `window` is the last advertised
  receive window and `zero` counts zero-window advertisements. `fin` and `rst`
  count peer close and reset flags.
- The queue and buffer counters cover the whole PAN since that SYN-ACK.
  `queue` and `peak` measure queued reply bytes. `queue-drop` counts incoming
  frames discarded when the stack's reply slot could not be drained.
  `no-buf` counts buffer allocation errors from TAP. `free-min` and `free`
  sample the shared read-ahead buffer pool, excluding its reserve.
  `credits` counts controller transmit credits when the summary was logged.

### Receive files

The phone takes files that another device shares over Bluetooth ("Share → Bluetooth"): an Object Push
server (0x1105, RFCOMM channel 7, `services/bluetooth/src/inbox.c`), and the Object Transfer bit in the
device class, without which senders leave the phone out.

- A device without a saved service shows the request with **Receive files** chosen. It permits only
  that: no browsing.
- A device that is allowed another service (network, read-only files, audio, gamepad) can send files
  too, also while it uses that service. This doesn't change the saved service.
- Files go to `Bluetooth` on the memory card, or on the phone without one. A name that exists gets
  " (2)". Incomplete files use temporary names beginning with `.fw89-receiving-`. When the
  sender interrupts a transfer or starts another file, the phone removes the partial file. If the
  card was pulled, the phone retries cleanup on the next receive on that card. It remembers up to
  eight interrupted files until shutdown. The transfer stops when under 64 KiB would stay free.
- A progress shows a file that takes more than a moment, and a notice that stays until it is read says
  what came and opens it; another says what didn't arrive and why
  ([ui/README.md](ui/README.md#receiving-files)). Received programs are neither started nor
  installed.
- **Cancel** in the progress deletes the part at once. The sender gets Forbidden (0xC3) for its next
  packet and for every other file until it ends the session or starts another; it can send again then.
- While the phone plays to headphones it chose itself, it takes no files: there is one link.
- The first transfer pairs the devices. While the phone looks up the new device's services, one that
  sends at the same moment may have to try again.

### Send a file

In Files choose **Options → Send via Bluetooth** and a paired recipient. If another service is
active, **Send** ends it and **Cancel** leaves it running. FW89 looks up Object Push and sends only
that file; it counts as sent after the final OBEX response. Several marked files go one after the other, each over a connection of its own; the first that fails ends it. A recipient confirmed not to support
Object Push stays hidden until another profile search succeeds.

### Phone as speaker

Pair the sending device. Open it in **Settings → Bluetooth**, choose **Mode → Phone as speaker**
(under **Other modes** if the sender didn't advertise Audio Source), then **Connect**. FW89 calls
the sender and opens the signalling channel; the sender sets up the stream. If the sender doesn't
answer, FW89 waits five minutes for its call: select the phone as the Bluetooth media output
there. On later connections that device can start the saved mode itself. A paired device without a saved mode can also be admitted for
**Phone as speaker** in the incoming request.

The volume is one on both sides ([below](#the-speakers-volume)), and the phone's play key works the sender's player ([below](#the-senders-player)). The phone plays through its
loudspeaker or the wired headphones plugged into it. On the S75 the IMS-700 Mobile Music Set
also takes the stereo output. Pause on unplug applies as for other media. To restart a stream
after a call or another player took the output, pause and resume on the sender.

The SGOLD phones play mono at 16 kHz, on the loudspeaker and the headset. There the phone decodes only the lower
half of the subbands, mixed to one channel, at half the rate (`bt_sbc_decode_half`, 22.05 or 24 kHz), which audiod
resamples: the whole decoder doesn't keep up on the 104 MHz ARM. They also offer a bitpool of
only 2–35, about 230 kbit/s: joint stereo at 53 needs 42 of the 46 kB/s that their UART carries at 460,800 baud, and
a third of it was lost in the emulator with memory timing. Streams of four subbands, which hardly any sender
chooses, still take the whole decoder and may break off.

This mode exposes an A2DP Audio Sink (0x110B). A sender may keep the list of services it read while
it paired and offer only those, so FW89 also answers a service search during pairing and for 2 to 8
seconds after it, with Audio Sink, Serial Port and Object Push. The sender opens the media
channel and sends SBC at 44.1 or 48 kHz, bitpool 2–53 (2–35 on SGOLD). The controller worker decodes whole
frames and writes a stereo PCM [feed](audiod.md#feeds). Invalid or fragmented SBC packets are
discarded. A full feed drops frames so it cannot hold up the radio. Suspend, Close, Abort and
link loss end the feed.

If an ACL continuation arrives without a first fragment on an encrypted speaker link,
the phone discards it and waits for a new L2CAP header. A new start can also replace
an unfinished media packet. An overlong media fragment discards that packet. The first
loss per link is logged as `bluetooth: speaker dropped ACL fragment`. A partial packet
known to belong to a control or file channel still follows the usual protocol checks.

#### The speaker's volume

A sender that knows AVRCP's absolute volume (Android, BlueZ) sends its sound at full scale, and its
volume slider and the phone's media volume are one: the slider sets the phone's level and shows the
phone's volume bar, and the phone's volume keys move the slider. The phone has 20 levels and silence,
AVRCP 127 steps; the phone answers with the sender's own number as long as its level is the one that
the number stands for, so rounding moves nothing. Only 0 is silent.

When a sender connects, the phone's level stays. Android sends the level it remembers for the speaker as
soon as it has registered, so for 2 s after the first registration a level from the sender is answered with
the phone's own, and a notification makes the sender take that over. A sender without absolute volume
scales its samples itself, as its own volume says; the phone's level then comes on top.

The phone is an AVRCP 1.4 target of category 2 (`services/bluetooth/src/remote.c`): GetCapabilities, the
notification `EVENT_VOLUME_CHANGED`, `SetAbsoluteVolume` and the volume keys as pass-through commands.
Everything else is refused, and there is no browsing. Android looks for the controller's service record too
and accepts category 2 in either. It opens the AVCTP channel itself once the stream is there; the phone
does so after 5 s without one, and tries again up to twice, 0.1 to 1 s later, when it is refused, as when both
sides open it at once. A level that the sender set isn't notified back to it.

Android reads these records on each connection. A phone that was paired before only has to connect again;
the records are also there while it pairs. Log lines:

| Line | Meaning |
| --- | --- |
| `sender follows the volume, now N` | It registered: the volumes are linked. N is 0–127 |
| `sender's volume N, the phone keeps M` | The remembered level at the start |
| `sender set volume N, level L` | The slider moved. L is 0–20 |
| `volume N told to the sender` | The phone's keys, or the correction at the start |
| `the sender has no remote control` | AVCTP was refused three times: the volumes stay apart |

All begin with `bluetooth: `. The line when the link ends lists what the sender looked for (`110e+`) and the
channels it opened (`17+`).

#### The sender's player

While a sender is connected, [Music](ui/README.md#the-player-of-a-phone-that-plays-here) shows its song and
its device name in place of the library, and works its player. The idle screen's player widget has the title
and the artist too.

From connecting on the phone's play/pause key, the wired headset's button, the *Play or pause*, *Next* and
*Previous* actions of Settings, Keys and the idle screen's left and right go to the sender. A song of the
phone's own that plays has them instead, until the sender plays: one that already plays when the sender
connects, a file opened in Files, or a song started under **Options → This phone's music**. If the sender has
no remote control, all keys are Music's.

The phone is an AVRCP controller of category 1. It registers for `EVENT_PLAYBACK_STATUS_CHANGED` as soon as
the channel is open, so it sends PLAY or PAUSE (press and release) by what the sender told. A sender that
refuses the registration counts as playing while its stream brings sound. Android reports *paused* for sound
without a media session, such as a game's; the icon then says so too.

What it asks (`services/bluetooth/src/remote.c`), each again after the change that it tells of:

| Question | When |
| --- | --- |
| Notifications: playback status, track, position (every 10 s) | On connecting, and after each change |
| `GetElementAttributes`: title, artist, album, number, count, genre, length | On connecting and for each new track |
| `GetPlayStatus`: length and position | The same, on play and pause, and after a seek |

- Between two reports the phone counts the position on itself, up to the song's length.
- Texts are UTF-8 (others are read as ISO 8859-1), cut to 127 bytes. An answer in several parts is asked for to
  its end (`RequestContinuingResponse`).
- A sender's *Not Provided*, Android's word for a player that tells nothing, counts as no text. The place in the
  list is shown only for a list of two songs or more.
- When its user changes to another player, Android ends all notifications with the status 0x16; the phone
  asks for them again.
- A held key is AVRCP's fast forward or rewind: pressed again each second and released at the end, by itself
  if nothing renews it for 2 s. A sender that refuses it isn't asked again.
- Titles aren't in the log. `fw89 bt sender` prints them on the console.

Not there: the cover, which AVRCP 1.6 sends as a file (Basic Imaging over a second L2CAP channel with OBEX),
and shuffle and repeat, which are an optional group of further questions.

| On the phone | The sender |
| --- | --- |
| A song in Music, or another app's sound | is paused; its sound is dropped until it plays again |
| An incoming call, an alarm or a message tone starts; ends without an answer | is paused; plays on |
| The call is answered | stays paused, as a song does |
| The wired headset is unplugged | is paused |

A pause of audiod's own reaches the sender only if it has told that it plays. Its stream can stay open for some
seconds after a pause, so when its player goes on without a new AVDTP Start, so does the sound.

| Line | Meaning |
| --- | --- |
| `the sender plays`, `the sender has paused` | What it reported |
| `the sender doesn't tell whether it plays` | It refused the registration: the stream decides |
| `key 44 to the sender` | A key went out: 44 play, 46 pause, 4b next, 4c previous, 48 rewind, 49 forward (c8, c9: let go) |
| `the sender doesn't take key 44` | It refused the key |

### Audio

44.1 or 48 kHz stereo; SBC (16 blocks, 8 subbands, loudness, stereo or joint stereo, bitpool 2–53)
or AAC-LC (MPEG-2 or MPEG-4). Calls and MIDI don't use this path. Stop the track before switching
routes.

- **Audio codec** in the device menu, after *Mode*: Automatic takes AAC when the current track is stereo AAC-LC
  with a flat EQ that fits the endpoint's rate and bitrate, otherwise SBC. SBC and SBC
  High aim at bitpool 47 and 53 (295 and 328 kbit/s at 44.1 kHz). Once a headset has connected,
  High is offered only if it takes more than bitpool 47. A change reconnects a live headset and is saved per bond; music
  that played on it goes on there by itself. A rejected codec falls back to the other one, and AAC
  falls back to SBC without the encoder, which is in the `codecs` package
  ([audiod-decoders.md](audiod-decoders.md)).
  With several AAC endpoints, a match for the current track takes priority, followed by
  the highest supported rate. When the receiver advertises less than 192 kbit/s and the
  track cannot pass through, the phone requests 128 kbit/s at a fixed rate. This lets
  difficult frames borrow bits from easier ones.
- **Codec and bitrate in use:** while the headset is connected the same row shows them with the sample
  rate (`SBC · 44.1 kHz`, `295 kbit/s`) instead of *Audio codec*, and follows them: SBC's bitrate falls on a slow link, AAC that is
  passed on has the track's. For variable-rate encoding the phone measures the raw AAC bytes
  over about one second of audio.
- **AAC passthrough** sends the file's own AAC-LC frames when the endpoint accepts MPEG-4 LC with
  variable bitrate. Select **AAC** before playing and keep the EQ flat. A headset that confirms
  absolute volume over AVRCP gets identical frames. If it declines or fails to answer, the
  phone adjusts the gain in both channels of each outgoing frame. Mute sends silence.
  The log prints `bluetooth: AAC passthrough` on the first frame and `audiod: AAC local volume`
  when adjusting gain. If the gain cannot be changed safely, the EQ is active or a seek
  lands inside a frame, the phone encodes AAC from decoded audio. The next track can pass
  through again. The last frame goes out whole, so up to 23 ms of the encoder's padding
  plays between two tracks.
- **AAC encoding** on an MPEG-2 or MPEG-4 variable-rate link limits each 1024-sample frame to
  the receiver's advertised peak and at most 651 raw bytes. With LATM and RTP this fits a
  672-byte media packet and two 339-byte controller buffers including L2CAP. Sustained congestion
  reduces the peak to 315 bytes, which fits one buffer. AAC encoding takes much of the frame
  time, so even a congested link may spend less than half that time waiting for credits.
  The phone requires a long queue, more than one frame of lost ground and repeated waits
  covering at least a fifth of the interval after excluding the two longest waits.
  With a single buffer per frame the phone checks delivery every 1.25 seconds. Even
  when the encoder is busy enough to delay reading completed packets it retries the
  higher rate if it loses at most one frame in that interval and spends no more than
  half the time waiting. Each failed attempt doubles the interval between attempts
  up to five seconds. The log reports `peak_bytes` at startup and `bluetooth: AAC peak`
  on changes. A zero peak means fixed-rate encoding at `fixed_bps`.
- **Fixed-rate AAC** uses up to 224 kbit/s on receivers advertising at least 192 kbit/s.
  At 224 kbit/s a frame takes at most 651 raw bytes at 44.1 kHz or 598 at 48 kHz.
  If the headset rejects the higher rate, the phone retries at 128 kbit/s. That is also
  the default for an unknown fixed bitrate or an older `codecs.pkg89` without the optional
  `aacenc_limit` export. Install **Audio codecs 1.3** or later for the new encoder controls.
  A lower rate configured by the receiver still applies.
- **A headset that goes away** pauses the music, as an unplugged one does, whether the link was
  lost or disconnected in Settings, and the music stays paused when it comes back. The next Play uses
  the output there is then, the phone's own without a headset.
- The SBC encoder measures joint stereo at the level it transmits. Both the ARM and DSP paths
  choose between left/right and half-sum/half-difference per band using those scale factors.
  The media MTU, the controller's 339-byte buffer and the queued audio bound each packet.
  At 44.1 kHz, joint stereo uses the following full packets when the sink allows them.

  | Bitpool | Frames per packet | Audio rate | Packets per second |
  |---|---|---|---|
  | 53 | 2 | 328 kbit/s | 172.3 |
  | 47 | 3 | 295 kbit/s | 114.8 |
  | 33 | 4 | 218 kbit/s | 86.1 |
  | 25 | 5 | 174 kbit/s | 68.9 |
  | 20 | 6 | 146 kbit/s | 57.4 |

  The worker yields after each media packet. It sleeps for a tick (10 to 20 ms) only when the
  queue stayed busy for 50 ms and it waited for the UART or the controller for less than a fifth
  of that time. Otherwise the decoder had its time already. Without free controller buffers the
  worker waits for the controller's event.
- **Ahead of the headset**: sound goes out as fast as the link takes it until 250 ms more has been sent
  than played, then in real time (`services/audiod/src/lead.h`). The headset's own buffer then covers a
  stall of the radio or the phone. After a longer stall the lead fills again. A video's sound has no
  lead, since its pictures go by the sound's clock. A pause is heard that much later over Bluetooth.
- **A slow link** lowers the bitpool to fit one more frame per packet, up to three steps from
  the target and within the sink's negotiated range. Over 500 ms the queue must stay long, the
  controller must run out of buffers for at least half that time, and the music sent must fall
  short by more than 10 ms. A deficit smaller than half the queue normally needs confirmation
  in the next window. Draining the queue or suspending the stream clears that observation.
  Repeated waits can force a decision after 160 ms to protect the playback lead when more
  than 70 ms of sound is missing, or more than 15 ms during a trial increase. If the measured
  packet rate would still carry less than 90% of real time, the sender can skip an intermediate
  step. Both shortcuts require waiting for controller buffers for a third of the observation
  window even after excluding the two longest waits.
- **Early recovery** needs a drained queue and sustained delivery of at least 95% of real time.
  With all controller buffers returned often enough to cover the extra packets and a small
  margin, a step up can take 600 ms. Batched completions can hide that spare capacity.
  Delivering 1.25 seconds of music at that pace with at most 5% of the time waiting for
  buffers also earns a trial. A failure within 3 seconds doubles the interval for that rate
  alone, up to 16 times, and tightens that wait limit to 2%. Measured spare capacity still
  permits recovery after 1.25 seconds. With sparse audio the ordinary retry takes 15 seconds,
  also subject to backoff. The log starts with the stereo mode, current bitpool and target.
  A change logs `bluetooth: SBC bitpool N, step N, queued N, sent N and waited N of N ms`.
  When a stall lasts as long as a full queue of audio, the sender drops that audio. The player
  pauses only after ten such drops in a row. The AAC encoder stays loaded meanwhile, and the
  sound is whole again about a second after the link is back.
- **On the SGOLD phones** the ARM decodes, resamples and encodes at 104 MHz. With the emulator's memory
  timing on the S66, in % of the CPU:

  | File and link | Decoder | Bluetooth | All | |
  |---|---:|---:|---:|---|
  | MP3 44.1 kHz, SBC 44.1 kHz | 32 | 28 | 80–84 | no gap in 45 s |
  | WAV 44.1 kHz, SBC 48 kHz | 28 | 30 | 76–80 | no gap in 60 s |
  | MP3 44.1 kHz, encoded to AAC | 35 | 46 | 100 | no gap in 45 s, but a key took up to 3.4 s |
  | MP3 48 kHz, SBC 44.1 kHz | 55 | 25 | 100 | breaks off: 93 % of real time |

  So leave the codec on Automatic or SBC there; Automatic takes AAC only for tracks whose own frames can
  be sent.
- **AVRCP** 1.4 over AVCTP 1.3, with a service record for each role: target for Play, Pause, Stop, Next, Previous
  and volume, controller for the headset's absolute volume. Next and Previous use the Music queue. The
  headset gets the play status and its changes (AVRCP 1.3's questions are logged as `bluetooth: headset asks
  <PDU>`). A display gets the title, artist, album, genre, length and place in the queue of the
  song that plays, whatever queue it is in (`bt_song_handler`, from mediad), each text cut to 80 bytes and all
  of them to one packet, and hears of a new song. No browsing.

## A faster or slower controller link

BlueMoon starts at 115200 baud and switches to the rate from the phone's configuration.
**Bluetooth → My device → UART speed** offers 115200, 230400 and 460800. A trial changes the
configuration in RAM for this session. If verification fails, the service restarts with the
factory configuration. The S66 in the handset test already used 460800.

The BRF6150 link starts at 115200 baud and runs at 1625000, with 921600 and then 115200 as
fallbacks. With Bluetooth on and idle, **Bluetooth → My device → UART speed** tries another rate and
verifies it; the choice lasts until Bluetooth or the phone restarts. A controller that stops answering
is reset and goes on at the next lower rate; after 115200 Bluetooth shows an error. `fw89 bt status`
shows the rate. The radio and the peer can still limit the throughput. Measurements:
[hw/bluetooth.md](hw/bluetooth.md#uart-speed-checks).

## Using an Android phone

- **Tethering:** turn Bluetooth tethering on under Hotspot & tethering, choose the device on FW89,
  then Use tethering → Connect. Check the address, DNS, an external page, disconnect and
  reconnection. The Android phone must support legacy PINs.
- **Gamepad host:** choose Gamepad on FW89 first; it then advertises the Peripheral/Gamepad class.
  Pair from Android, which starts the connection. If one side lost its key, forget the pairing on
  both.

## Using a Linux PC

If `bluetoothctl show` says Discoverable is off, run `bluetoothctl discoverable on` before searching
from FW89; BlueZ [ends the visibility](https://bluez.readthedocs.io/en/latest/adapter-api/) after
three minutes. Or leave FW89 idle and start pairing from the PC. `bluetoothctl info ADDRESS` must say
**Bonded: yes** for later connections without a PIN. The commands below were used with BlueZ 5.85;
replace the example address. It is the phone's in an inquiry; in the emulator the virtual radio's, which
isn't the one FW89 shows ([gap](emu-gaps/2026-12-26-bluetooth-address.md)).

### Linux file browsing

Choose **Share files** on the phone, then connect while the countdown runs. `obexctl` runs in the
user session with a pairing agent. The colon marks the local file:

```text
connect 00:AA:01:01:00:42 ftp
ls
cd Data
cp known.txt :/home/test/known.txt
cp :/home/test/known.txt copy.txt
disconnect
```

Wait for each operation. `mkdir` also enters the new directory. Close the first client and authorise
a new session on the phone before switching clients.

KDE's BlueDevil takes addresses with hyphens and needs its module loaded in kded6:

```sh
kioclient ls obexftp://00-aa-01-01-00-42/Data/
kioclient copy obexftp://00-aa-01-01-00-42/Data/known.txt file:///home/test/copied.txt
```

With BlueDevil 6.6.7 a 64 KiB copy ends normally, but `kioclient` can wait forever after a file of a
few bytes that did arrive: BlueDevil starts listening for the status after asking for the download
and misses a fast completion. FW89 can't fix that by sending the length separately. Use `obexctl` for
small files. `gdbus monitor --session --dest org.bluez.obex` shows the transfer.

### Linux network, gamepad and audio

Select the service on the phone first, then connect with its UUID:

| Phone mode | bluetoothctl command |
| --- | --- |
| Local network or PC as gateway | `connect 00:AA:01:01:00:42 00001116-0000-1000-8000-00805f9b34fb` |
| Gamepad | `connect 00:AA:01:01:00:42 00001124-0000-1000-8000-00805f9b34fb` |
| Play audio on PC | `connect 00:AA:01:01:00:42 0000110a-0000-1000-8000-00805f9b34fb` |

The PC may cache the services of an earlier mode, and a generic connect then tries the wrong one;
`sdptool browse ADDRESS` shows the current record. If bluetoothctl reports busy after a PAN
disconnect, check the interface, then ask BlueZ directly:

```sh
gdbus call --system --dest org.bluez \
  --object-path /org/bluez/hci0/dev_00_AA_01_01_00_42 \
  --method org.bluez.Network1.Connect nap
```

Request DHCP on the new interface without replacing the PC's default route. Check the gamepad with
`evtest`, including that Running apps releases a held button. For audio, select an output on the PC
before connecting and check it with `wpctl status`.

## Testing in the emulator

The BRF6150 model runs on all four boards. The peers are virtual, so these tests establish neither
interoperability with real clients nor radio behaviour.

### Virtual peer

It needs BlueZ's `btvirt` with private socket support (`-s[path]`), on `PATH` or in `BTVIRT`;
`tools/emu/btvirt.sh` finds it, or builds it, for the full levels of
[check.sh](testing.md#checks).

During headset tests a [late host](emu-gaps/2026-12-29-brf6150-acl-clock.md) can
delay Bluetooth credits long enough to drain the receiver even when no packets are lost.
Check the reported host delays alongside the phone's log. Some [radio queries](emu-gaps/2026-12-29-brf6150-radio-queries.md)
and [link policy commands](emu-gaps/2026-12-29-btvirt-link-policy.md) are unavailable here.

```sh
export PMB887X_EMU=/path/to/pmb887x-emu/build/pmb887x-emu
export FW89_FULLFLASH_EL71=/path/to/EL71v45.bin
python3 tools/fw89.py build --board el71
python3 tools/fw89.py flash --board el71
python3 tools/emu/bt_peer.py --dir /tmp/fw89-private-pan --nap-pin 1234    # a new directory
# in a second shell
python3 tools/emu/emu.py start el71-pan --device siemens-el71 \
    --flash build/el71/flash.bin --serial --gsm off \
    --bt-socket /tmp/fw89-private-pan/bt-server-bredr
```

Add the device FW89-peer, enter the test PIN, choose Use tethering → Connect and open
`http://fw89.test/`: the peer simulates the Internet.

### A Linux desktop's Bluetooth stack

To put native BlueZ clients on the same virtual radio, run `btvirt` with both a VHCI controller and
the socket server, in a Linux guest whose kernel has `/dev/vhci` (`hci_vhci`), `rfcomm`, `bnep` and
`hidp` or `uhid`, and pass the socket to `emu.py start --bt-socket`. Don't run `bt_peer.py` with it.

```sh
radio=$(mktemp -d "$PWD/tmp/bt.XXXXXX")
"$BTVIRT" -B -l1 -s"$radio"           # socket: $radio/bt-server-bredr
```

Start a KeyboardDisplay agent and make it the default *after* loading KDE's BlueDevil module, and
start pairing with an FTP connect: an explicit `bluetoothctl pair` can hit a
[btvirt collision](emu-gaps/2026-12-19-btvirt-pairing.md). Pairing through FTP made a key that Linux
didn't keep; pairing started by FW89's PAN did. Captures may hold pairing material: keep them private.

FTP (read-only, read/write, Unicode names, cancelled replacement), PAN both ways, SSH, the gamepad
and SBC to PipeWire passed this way on the EL71. Playback had pauses of up to 191 ms, traced to
[flash programming in the emulator](emu-gaps/2026-12-18-flash-programs-slow.md#real-time-bluetooth-playback-on-el71-2026-12-20).

### A physical adapter

`tools/emu/bt_radio.py` lends a desktop's Realtek `0bda:8771` USB adapter to the emulator in a
container. Both sides need Python 3.13 with OpenSSL PSK support and share a trusted worktree; the
desktop needs `btmgmt` and `btproxy` in `/usr/bin`, the emulator `brf6150.external-radio`. The
desktop's own Bluetooth connections drop: use a wired keyboard.

```sh
# in the container; prints the relay's PID, logs to tmp/bt-radio-guest.log
python3 -I tools/emu/bt_radio.py guest --background --flash build/el71/flash.bin --name el71-radio
# on the desktop, same worktree, as the regular user (uses sudo for BlueZ)
python3 -I tools/emu/bt_radio.py host [--hours 12]
```

The host listens on loopback for three minutes; the guest connects through `host.docker.internal`
with TLS 1.3 and a one-time key in `tmp/bt-radio.session`, which is removed after the handshake. A
single run holds the adapter for up to 20 minutes, `--hours` across guest restarts. Peers see the
adapter's real address, and pairing can replace a bond of the desktop. Stop with
`emu.py stop el71-radio` or Ctrl-C on the desktop, which tries to restore the adapter's power state.
An Android phone attached to the desktop is reachable with `adb -H host.docker.internal -P 5037 -d`.

### Automated checks

`python3 test/emu/bluetooth_files_test.py --no-build` with one option per run; each starts its own PC
and radio:

| Option | Check |
| --- | --- |
| none, or `--baud 3250000` | FTP browse, Data/fw89var access, Unicode name, 32 KiB round trip, delete |
| `--trial 1625000` | The rate selected in Settings, then FTP |
| `--reconnect` | Separate SDP connection, bonded reconnect, header-first upload, abort and replace |
| `--restart` | On and off preferences over three boots; Object Push with the saved bond |
| `--inbox` | Another device sends files: accepted, in another service's place, without a prompt; names on the card |
| `--incoming` | Reject and block, pair only, profile search, send from Files, read-only sharing |
| `--readonly` | Listings and downloads allowed, changes refused, then a confirmed switch to write access |
| `--network local`, `--network reverse` | DHCP, routes, OpenSSH key login, shutdown; reverse adds DNS and HTTP |
| `--network package` | The SSH server without its package, installed on the running phone, password and key logins, removed and replaced under a live shell |
| `--gamepad` | Directions, buttons, release on a task switch, reconnect without a prompt |
| `--audio sbc`, `--audio aac` | The PC starts: RTP sequence, timestamps, decoded tone, reconnect |
| `--audio speaker` (EL71, S75, S66) | The PC streams SBC to the loudspeaker, wired stereo headset and IMS-700 (EL71: music cable), with suspend and resume and a different recorded tone on each, one of them joint stereo at the highest bitpool the phone offers; no gap may add up to 100 ms. Service records, absolute volume both ways, playback below full volume; the sender's song, position, keys and seeking in Music and on the idle screen, a pulled headset, a file from Files and back, and Music after the link's end. On the S66 with memory timing, without the music cable, and without a console while the headset has its lines |
| `--audio headphones-sbc`, `--audio headphones-aac` | The phone starts: SBC, or SBC refused and AAC |

`--memory-timing` makes the memory as slow as the phone's.

More options for the audio cases:

- `--sustained` plays a minute, `--play-seconds N` longer. The receiver decodes with FFmpeg and the
  phone must report zero underruns. The largest packet interval is host time, for information.
- `--music-card IMAGE` plays a card's one visible root file (at least 65 s of stereo music without
  silence) and checks Now Playing, the position, underruns and heartbeat gaps. `--open-camera` opens
  the viewfinder after 15 s; `--arm` turns the DSP decoders off; `--cpu-max 52` is an overload test.
- `--expect-direct mp3|aac`, `--passthrough FILE`, `--reject-volume`: see
  [hw/bluetooth.md](hw/bluetooth.md#dsp-path-for-headset-playback).
- `fw89 dsp-info` shows `busy` (frames done on the ARM because the DSP was taken) and `reused`
  (frames that used the DSP's saved filter history).

`test/emu/bluetooth_test.py` checks the outgoing PAN, `bluetooth_speed_test.py` the UART rates,
`bt_sleep_test.py` the sleep, `crystal_test.py` the crystal behind the radio with GSM off and
`bt_codec_switch_test.py` that music goes on after a codec change and stays paused after a headset was
switched off. `bt_receive_test.py` sends files and looks at the phone meanwhile: Hide and the way back,
Cancel, several files, a sender that aborts, a lost link, the card pulled, the keypad locked, and what
the notices open; `--measure` prints the speed alone, with music on the phone and with music to the
sender (`--flash IMAGE` for another image). `scripts/check.sh` has rows `bluetooth`, `bluetooth-*` and `crystal`.

## Open

- To test on a phone: the speaker mode's volume and player keys with Android. Connect, move Android's media
  slider and look for `sender set volume`; press the phone's volume keys and watch the slider; play, pause and
  skip from the phone; open a file in Files while Android plays; let a call ring and miss it. In Music look for the
  title, artist and length of several Android players, a new title after each song, the position after a seek on
  Android, and whether a held left or right seeks; change to another player on Android. The emulator's
  sender follows AOSP's source, not a real Android phone.
- Hardware tests of the E71 and S68; headphone playback on a phone; long playback and Android
  tethering beyond the first check.
- Not proven on a phone (2026-12-25): that the untuned crystal with GSM off ([hw/bluetooth.md](hw/bluetooth.md#radio-clock))
  and the missing service pack were what made a headset fall silent.
- The headset link runs at 44.1 kHz whenever the headset offers it. A 48 kHz file is resampled on the
  ARM, a third of the CPU at 104 MHz, and with memory timing the emulator plays it at 70 % of real
  time, or 85 % at the full clock. A 48 kHz link for such a file would go the direct way; it needs
  the stream to be set up again between tracks.
- Bluetooth voice (HFP and the PCM path) isn't implemented.
- To test on a phone, SGOLD: five minutes of Android's sound. `audiod: local … live` must show `gaps=0`;
  its `cpu` was 79 % in the emulator, `audiod: threads` has the shares. Gaps with a high `bluetooth` share mean
  that the UART's interrupt doesn't come every third byte ([hw/bluetooth.md](hw/bluetooth.md)).
- BlueMoon file transfers still need a handset speed check and a Nautilus upload test.
  On the phone select Read and write. On the PC open Data or MMCard before creating a folder.
  The virtual root contains only the drives. The log records SETPATH and PUT results and permissions.
- A complete graphical KDE session (Dolphin) and AAC with PipeWire are untested.
