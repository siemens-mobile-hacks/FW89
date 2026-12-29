# The socket peer refuses Role Discovery and Write Link Policy Settings

- **Project** BlueZ btvirt 5.88 with private sockets, as used by the E71 headset test.
- **Status** Reproduced through pmb887x-emu `4338c1f979` (QEMU `0a9c588e71`).
  This report covers the tested backend and build.

## What happens

The E71 logs `bluetooth: link policy refused, status=01` on connection and
`role=-1000` in its periodic radio report. In the BRF6150 model,
`brf6150_forward_command` forwards link policy commands to the socket.
The [responses](2026-12-29-brf6150-acl-clock.assets/control.txt) were captured on
the btvirt side before forwarding to the phone.

| HCI command | Status from btvirt |
|---|---|
| Write Link Policy Settings (`0x080d`) | `0x01`, Unknown HCI Command |
| Role Discovery (`0x0809`) | `0x01`, Unknown HCI Command |
| Read RSSI (`0x1405`), as a control | `0x00`, success |

The other missing [radio readings](2026-12-29-brf6150-radio-queries.md)
come from the controller model.

## What should happen

Role Discovery should report the current role on a live handle. A physical E71
reported role 1 while sending stereo audio. The BRF6150 on the physical EL71
accepts a link policy, as exercised by `unit/bt/policy.c` in bsp.
See [link policy](../hw/bluetooth.md#links) and
[controller sleep](../hw/bluetooth.md#controller-sleep).

## Minimal reproducer

Run the [control case](2026-12-29-brf6150-acl-clock.md#minimal-reproducer)
and look for `btvirt answered 0x080d with 0x01` on connection and
`btvirt answered 0x0809 with 0x01` after ten seconds of playback. Compare with

```sh
grep -E 'bluetooth: (link policy|radio )' "build/run/$(basename "$PWD")-acl-control/serial.log"
```

## Effect on FW89

The connection can still play audio after these refusals. This test covers that
path. It cannot verify the accepted policy, automatic role changes under that policy,
or the effect of a particular headset's power management.
