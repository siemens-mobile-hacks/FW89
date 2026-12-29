# The BRF6150 model refuses three radio queries during Bluetooth playback

- **Phones** E71 reproduced. The same controller model serves the EL71, S75 and S68.
- **Status** Open, reproduced with `--bt-socket` on pmb887x-emu `4338c1f979`
  (QEMU `0a9c588e71`) and BlueZ btvirt 5.88.

## What happens

FW89 asks six questions about an active ACL link. With the virtual headset the
[serial output](2026-12-29-brf6150-acl-clock.assets/control.txt) includes

```text
bluetooth: radio quality=-1000 rssi=-1 role=-1000 power=-1000 failed=-1000 afh=79
```

`radio_answer` in `services/bluetooth/src/link.c` prints `-1000` when a command
fails or its answer lacks the value. This is particularly easy to misread for the
failed contact counter. The four unavailable answers have two separate causes.

| Query | Opcode | Handling with this socket backend |
|---|---|---|
| Read Link Quality | `0x1403` | BRF6150 returns Unknown HCI Command |
| Read RSSI | `0x1405` | Forwarded to btvirt, which answered successfully |
| Role Discovery | `0x0809` | [Refused by btvirt](2026-12-29-btvirt-link-policy.md) |
| Read Transmit Power Level | `0x0c2d` | BRF6150 returns Unknown HCI Command |
| Read Failed Contact Counter | `0x1401` | BRF6150 returns Unknown HCI Command |
| Read AFH Channel Map | `0x1406` | BRF6150 returns its local map |

In `qemu/hw/bluetooth/brf6150/brf6150.c`, `brf6150_forward_command` leaves the
three unsupported queries to `brf6150_execute`, whose default returns status
`0x01`. They never reach the backend. The channel map starts with all 79 channels.
In `src/qemu_args.cpp` the socket path leaves `external-radio` off, so the model
answers the AFH query itself.

## What should happen

A connected E71 returns a quality byte, a signed power level and a failed contact
counter for the handle. The [physical E71](../hw/bluetooth.md#controller-sleep)
reported 255, 3 dBm and 0 respectively. These are examples of valid answers.
They vary with the link.

## Minimal reproducer

Run the `control` command in the [ACL timing report](2026-12-29-brf6150-acl-clock.md#minimal-reproducer).
The script prints the opcodes answered by btvirt. The firmware reports the six values
after ten seconds of playback.

```sh
grep 'bluetooth: radio ' "build/run/$(basename "$PWD")-acl-control/serial.log"
```

## Effect on FW89

The socket tests exercise handling of refused commands. They cannot validate the
three readings or show how interference changes the physical controller's hopping
map. Successful RSSI and AFH replies give no evidence about an actual RF path.
FW89 measures delivered audio, queue depth and waits for credits to adapt its bitrate.
