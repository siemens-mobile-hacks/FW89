# bsp boot.sh: a lost SET_SPEED can't be recovered, and the phone then switches itself off

- Projects: bsp (preloader, `host/`) and @sie-js/serial 1.12.0 (`Preloader89`), not the emulator
- Phones: s75; any phone loaded by `boot.sh --speed` other than 115200
- Status: open in bsp 8c28842; the cause is verified on hardware

## What happens

On the owner's S75 with an FT232R cable, `--speed 460800` failed in two of three tries and
`--speed 921600` in one of one:

```
Waiting for BootROM...
Connected via BSL
CPU detected: PMB8876
Timeout, preloader is not responding.
```

`--speed 115200` never failed (three runs): `Preloader89.setSpeed()` then returns at once and sends
nothing. The rates themselves match within 0.3 % ([../hw/uart-boot.md](../hw/uart-boot.md) fact 15).

1. The host (`dist/src/preloader89/Preloader89.js`) sends SET_SPEED, awaits `port.drain()`, switches
   its own rate with `port.update()` and calls `queryInfo()`: up to 5 HELLOs at the new rate, each
   with a 1 s timeout and a 300 ms idle discard, then the error above. It never goes back.
2. The preloader (`loaders/preloader/src/main.c`) doesn't answer SET_SPEED: it calls
   `usart_set_speed()` and waits for the next request. `receive_request()` drops a request with a
   wrong sync byte, size or CRC without a NAK.
3. So when SET_SPEED doesn't arrive intact, the phone stays at 115200 and no HELLO can reach it.
4. The preloader toggles PM_WADOG only after a valid request and during a memory CRC, so the D1094's
   window watchdog then switches the phone off within its maximum time (from code; TURNOFF_REASON
   can't confirm it, [../hw/pmic.md](../hw/pmic.md) fact 21).

With a 20 ms pause after `drain()` in `setSpeed()` the same phone and cable loaded at 460800, 614400
and 921600 without a failure. So the end of the request was still leaving the adapter when the host
switched its rate, although serialport-rs's `drain()` is `tcdrain()`, which on ftdi_sio polls the
chip's modem status until TEMT is set. Either the FT232R sets TEMT before its last stop bit is out
or the status read fails and counts as "empty"; the fix is the same. (1228800 fails with an FT232R
for another reason: the adapter makes only 1.2 MBd there, −2.3 %.)

## What should happen

A speed switch either works or fails in a way the host can retry.

## Minimal reproducer

`third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 460800 payload.bin` with an FT232R cable; about two
of three tries fail. `DEBUG=preloader89,preloader89:trx` shows the bytes sent and received.

## Suggested fixes

1. Host (verified as a 20 ms pause): after `drain()`, also wait the request's transmit time plus a
   margin (10–20 ms) before `update()`. The bsp's own `host/src/serial.ts` `transmit()` already
   waits the frame time after `drain()` for its host commands.
2. Protocol: the preloader answers SET_SPEED with a status byte at the old rate and switches only
   after `usart_flush()`; the host switches only after that status.
3. Host fallback: when the HELLOs at the new rate fail, go back to the old rate and send HELLO
   there.
4. Observation: serving PM_WADOG in the idle path of `receive_bytes()` would keep a phone with a
   stalled load on until the battery comes out, instead of switching it off a few seconds later.

## Effect on FW89

[../ramboot.md](../ramboot.md) recommends 115200 without the host fix, and 460800, 614400 or 921600
with it. The emulator can't show the problem
([2026-12-06-usart-rate-not-enforced.md](2026-12-06-usart-rate-not-enforced.md)).
