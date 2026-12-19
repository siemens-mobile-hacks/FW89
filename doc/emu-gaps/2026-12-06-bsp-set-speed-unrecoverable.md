# bsp boot.sh: a lost SET_SPEED can't be recovered, and the phone then switches itself off

- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the bsp preloader's SET_SPEED handling is unchanged (source).

- Phone(s): s75 (any phone loaded by `boot.sh --speed` other than 115200)
- Projects: bsp `third_party/bsp` (preloader, `host/`), @sie-js/serial 1.12.0 (`Preloader89`),
  as installed in /workspace/FW89-hw/bsp; serialport-rs 1.2.0
- Found by: task H1 (owner's hardware runs, FT232R cable)
- Status: open, cause verified on hardware (for the owner to forward to the bsp and
  @sie-js/serial; nothing changed there)

## What happens

On the owner's S75 with an FT232R cable, `boot.sh --speed 460800` failed in two of three tries and
`--speed 921600` in one of one, always the same way:

```
Waiting for BootROM...
Connected via BSL
CPU detected: PMB8876
Timeout, preloader is not responding.
```

`--speed 115200` never failed (three runs). With that rate `Preloader89.setSpeed()` returns at once
(`baudRate == this.port.baudRate`), so no SET_SPEED is sent. The rates themselves match within
0.3 % ([../hw/uart-boot.md](../hw/uart-boot.md) fact 15).

From the code, the failure is all or nothing:

1. The host (`dist/src/preloader89/Preloader89.js:145-152`) sends SET_SPEED, awaits
   `port.drain()`, switches its own rate with `port.update()` and calls `queryInfo()`: up to 5
   HELLOs (REQUEST_TRY_COUNT) at the new rate, each with a 1 s timeout and a 300 ms idle discard
   (lines 230-245), then the error above. It never goes back to the old rate.
2. The preloader (`loaders/preloader/src/main.c`) doesn't answer SET_SPEED (lines 159-161: it
   calls `usart_set_speed()` and waits for the next request). `receive_request()` (lines 64-77)
   drops a request with a wrong sync byte, size or CRC without a NAK.
3. So when SET_SPEED doesn't arrive intact, the phone stays at 115200 and no HELLO at the new rate
   can reach it.
4. The preloader toggles PM_WADOG only after a valid request (line 150) and during a memory CRC
   (line 114). After a lost SET_SPEED nothing valid arrives, so the D1094's window watchdog
   switches the phone off within its maximum time (from code; TURNOFF_REASON can't confirm it,
   since its watchdog-max bit was also set after a run without a failed try,
   [../hw/pmic.md](../hw/pmic.md) fact 21).

**Verified on hardware:** with a 20 ms pause after `drain()` in `setSpeed()` (a local change in
/workspace/FW89-hw/bsp's `node_modules` copy only, made by the FW89 coordinator for this test; not
in the bsp, not in @sie-js/serial) the same phone and cable loaded at 460800, 614400 and 921600
without a failure. So the end of the SET_SPEED request was still leaving the adapter when the host
switched its rate. This happens although serialport-rs's `drain()` is `tcdrain()` (the binary
imports `tcdrain`; `docs/api.md`: "waits for physical output drain") and Linux's `tcdrain()` on
ftdi_sio waits for the driver's buffers and then polls the chip's modem status until TEMT is set
(`drivers/usb/serial/generic.c` `usb_serial_generic_wait_until_sent()`, `ftdi_sio.c`
`ftdi_tx_empty()`): either the FT232R sets TEMT before its last stop bit is out, or the status
read fails and `ftdi_tx_empty()` then reports "empty". Which of the two wasn't checked; the fix is
the same. (1228800 still fails with an FT232R, but for a different reason: the adapter makes only
1.2 MBd there, −2.3 %.)

## What should happen

A speed switch either works or fails in a way the host can retry.

## Minimal reproducer

```sh
cd /workspace/FW89-hw && SPEED=460800 ./s75.sh fw89     # repeat; about 2 of 3 fail
DEBUG=preloader89,preloader89:trx SPEED=460800 ./s75.sh fw89   # the bytes sent and received
```

With the 20 ms pause after `drain()` in `Preloader89.setSpeed()` (`await new Promise((r) =>
setTimeout(r, 20))` after `await this.port.drain();`) the failures went away at 460800, 614400 and 921600.

## Suggested fixes (for the bsp and @sie-js/serial; FW89 changes neither)

1. Host (verified on hardware as a 20 ms pause): after `drain()`, also wait the request's transmit
   time plus a margin (two character times and a few ms of USB latency; 10-20 ms) before
   `update()`. The bsp's own
   `host/src/serial.ts` `transmit()` already waits the frame time after `drain()` for its host
   commands.
2. Protocol: the preloader answers SET_SPEED with a status byte at the old rate and switches only
   after `usart_flush()`; the host switches only after that status. A lost request then times out
   at the old rate and can be sent again.
3. Host fallback: when the HELLOs at the new rate fail, switch back to the old rate and send HELLO
   there; if the phone answers, send SET_SPEED again (or continue at the old rate).
4. Preloader (observation): serving PM_WADOG in the idle path of `receive_bytes()` would keep a
   phone with a stalled load on until the battery comes out, instead of switching it off a few
   seconds later. Whether that is wanted is the bsp's call.

## Effect on FW89

[../ramboot.md](../ramboot.md) recommends 115200 (no switch) without the host fix, and 460800 or
614400 or 921600 with it. The emulator can't show the problem
([2026-12-06-usart-rate-not-enforced.md](2026-12-06-usart-rate-not-enforced.md)).
