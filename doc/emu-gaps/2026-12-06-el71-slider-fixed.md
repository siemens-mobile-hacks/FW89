# The EL71 slider can't be opened or closed

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T0.2
- Status: fixed in bsp ed6d39f6: the EL71 has a `slider-sensor` (`/machine/peripheral/SLIDER`,
  QOM property `open`) whose closed output is OPEN_CLOSE_SW1 (pin 99) and open output
  OPEN_CLOSE_SW2 (pin 39); it starts closed, as the stock's reads above. FW89 has no EL71 test
  that opens it yet

## What happens

`bsp/lib/data/board/siemens-el71.toml` fixes the slider switch as a board input
(`[gpio.inputs]` `OPEN_CLOSE_SW2 = 1`, under the comment `# Slider`) and aliases the second
switch to a card line (`MMCI_DAT1 = "OPEN_CLOSE_SW1"`). Board inputs are set once at machine
creation (`qemu/hw/arm/pmb887x/board/gpio.c`); unlike the END key (a `key-switch` peripheral bound
to a host key) the slider has no key, QOM property or monitor command.

The stock firmware configures both pins as external-interrupt inputs (ALT2) and reads them
(`--trace-io GPIO`):

```
[1.253280443] WRITE F43001AC: 0000C300 (GPIO_PIN99_OPEN_CLOSE_SW2): ... DATA(HIGH) | DIR(IN)
[1.253280501] WRITE F43001AC: 00000203 (GPIO_PIN99_OPEN_CLOSE_SW2): IS(ALT2) | PS(ALT) | DATA(HIGH)
[4.751663408] READ  F43001AC: 00000203 (GPIO_PIN99_OPEN_CLOSE_SW2): IS(ALT2) | ... DATA(HIGH)
[4.751663576] READ  F43000BC: 00000003 (GPIO_PIN39_OPEN_CLOSE_SW1): IS(ALT2) | ... DATA(LOW)
```

Whether this state means "open" or "closed" was not determined.

## What should happen

The EL71 is a slider phone; opening and closing the slider changes these inputs and raises their
external interrupts, and a test needs to do both while the phone runs.

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start emu-slider --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --trace-io GPIO
$E wait emu-slider --seconds 10
grep OPEN_CLOSE build/run/emu-slider/trace.log
$E mon emu-slider qom-list /machine/peripheral     # no slider device
$E stop emu-slider
```

## Effect on FW89

Slider handling on the EL71 (for example keypad lock or screen wake on open/close) can't be
tested. D10 doesn't list it for version 1.
