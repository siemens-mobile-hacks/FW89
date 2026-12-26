# The headset on the connector has no button

- Phones: el71, s75 (e71 and s68 too)
- Status: open, seen in the source of 4338c1f979 (qemu 0a9c588e71)

## What happens

The accessory connector (`qemu/hw/misc/phone/accessory-connector.c`) has one set of levels for each
accessory of the board file. `headset-stereo` and `headset-mono` have their line levels with the
button in one position; nothing changes the button's line while the headset stays in. Another
`accessory` value goes through `none` first, which is an unplugged headset.

## What should happen

The stock takes both edges of one line as the button while the headset is in, low for pressed:
AC_DCD on the EL71, AC_CTS (stereo) or AC_DCD (mono) on the S75
([../hw/accessory.md](../hw/accessory.md) facts 8-11). A property such as `button` on
`/machine/peripheral/IO_CONNECTOR` would do.

## Minimal reproducer

```sh
tools/emu/emu.py mon NAME qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo
tools/emu/emu.py mon NAME qom-list /machine/peripheral/IO_CONNECTOR    # no button
```

## Effect on FW89

The button is tested on the host only: the lines (`test/host/platform/test_accessory.c`), the
debounce and the hold (`test/host/audio/test_audiod.c`) and what the UI does
(`test/ui/headset.walk`).
