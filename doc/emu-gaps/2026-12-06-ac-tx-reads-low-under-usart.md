# AC_TX reads low while USART0 owns it, so "follows TX" accessory lines read 0

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T5.2
- Status: open

## What happens

FW89's console is USART0, whose TXD is the accessory connector's AC_TX (GPIO 12, in ALT0 mode,
output enabled: `hal/src/usart/usart.c`). In the emulator that pin reads low all the time, also
between characters. The accessory connector model (`hw/arm/pmb887x/board/accessory.c`) takes
the lines that a code gives as `"AC_TX"` from the same pin level, so they read 0 too.

The GPIO model gives an ALT-mode output pin the level its peripheral drives on its ALT output
(`gpio_get_pin_level()` in `hw/arm/pmb887x/gpio.c`). The USART model declares that output,
`qdev_init_gpio_out_named(dev, &p->gpio_txd, "TXD", 1)` in `hw/arm/pmb887x/usart.c`, but never
calls `qemu_set_irq()` on it, so the level stays 0.

EL71 debug build, `fw89 audio lines` (FW89's `platform/accessory`, all five lines read with
`hal_gpio_read()`):

```
data cable (default)                  audio: lines rx=1 tx=0 cts=0 rts=0 dcd=0
after qom-set ... headset-stereo      audio: lines rx=0 tx=0 cts=0 rts=0 dcd=1
```

The board file gives the EL71 stereo headset as `AC_RX = 0, AC_CTS = "AC_TX", AC_RTS = 0,
AC_DCD = 1`, which with TXD idle high reads 0 1 0 1; here it reads 0 0 0 1.

## What should happen

An idle UART drives TXD high (mark), and the pin follows the bits while a character is sent.
`fw89 audio lines` should show `tx=1` between characters, and the stereo headset `cts=1`.

## Minimal reproducer

```sh
export FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin
python3 tools/fw89.py build --board el71 --debug && python3 tools/fw89.py flash --board el71 --debug
E="python3 tools/emu/emu.py"
$E start emu-actx --device siemens-el71 --flash build/el71-debug/flash.bin --serial
$E wait emu-actx --serial 'fw89_main: ui -?\d+' --timeout 120
$E serial emu-actx --send 'fw89 audio lines\r' --expect 'audio: lines[^\r\n]*'   # tx=0
$E mon emu-actx qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo
$E serial emu-actx --send '\r' --expect '' --timeout 2    # the first line after the plug is lost
$E serial emu-actx --send 'fw89 audio lines\r' --expect 'audio: lines[^\r\n]*'   # cts=0 dcd=1
$E stop emu-actx
```

## Effect on FW89

- `platform/accessory` matches the board's line codes against the AC_TX level it reads rather
  than assuming it high, which is correct on a phone too; no emulator-specific code.
- On the EL71 both headsets still read as headsets (their codes with TX low are unique), but the
  music cable reads like the USB cable and the TTY, so it is reported as "other".
- On the S75 the headsets can't be told apart from the desktop charger and the USB cable with TX
  low, so FW89 sees no headset there in the emulator (S75 audio acceptance is the WAV pipeline
  only, D11).
- Probably the same gap: the stock S75 v47, started with the default accessory, shows
  "Автокомплект" (car kit) on its idle screen after a few menu steps (2026-12-11), so its
  ringtone previews couldn't be traced ([../hw/w2182.md](../hw/w2182.md) fact 61). Not checked
  with another accessory.
- Unrelated to the gap but seen at the same time: the console line typed right after a hot plug
  is lost (AC_RX changes level under the UART); the audiod test sends an empty line first.
