# TRX clock skew can stop an active GSM cell

- Boards tested together were EL71 and S75, debug, siegsm e6d5dbd.
- The emulator was pmb887x-emu/build-fresh/pmb887x-emu with checkout 9c9b5764b5.
- The failure is intermittent. The source of the clock drift remains open.

## Reproduction

Use the [two-cell network setup](../research/emulator-gsm.md), with the two
fullflash environment variables set, both debug images built and the network
stopped. Run one test at a time. Keep the logs before starting another test.

```sh
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build --name skew --packet --calls --codecs efr,fr
grep -ic 'TRX clock skew too high' build/gsmnet/logs/bts*.log
grep 'bts.*restart' build/gsmnet/logs/supervisor.log
```

Both phones registered, activated IPv4 and entered TCH mode 33. Neither
reported a late TPU callback or commit at packet activation. During the
call BTS 1 restarted repeatedly and the test lost sustained downlink.
The BTS logs recorded two clock-skew shutdowns on cell 0 and six on cell 1.
The supervisor also restarts the PCU, so count the explicit BTS reasons.

## Impact on SMS

A separate run of `gsmnet_sms.py --no-build --name skew-sms` recorded
five and eight clock-skew shutdowns. The MSC retried both messages.
On EL71 the first incoming delivery was followed by repeated CRC failures,
loss of SAPI 3 and another delivery. The inbox contained two identical
texts with service-centre timestamps 15 seconds apart. This displaced the
outgoing message in the reboot check. Sender and body alone cannot safely
distinguish these messages from two intentional submissions.

The BTS should keep its frame clock through calls and messaging. A restart
during startup alone does not account for every failed FACCH decode.
Keep the zero-error assertion and check both phone and BTS logs.
