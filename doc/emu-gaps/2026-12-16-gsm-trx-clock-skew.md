# osmo-bts-trx shuts a cell down for TRX clock skew

- Phones: el71, s75, one or two at a time, stock firmware included
  (SGOLD's S66, C75, M65, C6V and C72 too, one at a time; there `--trace-io DSP,TPU,AFC,PMIC` brings it on in most calls)
- Status: open, seen again in a network run on 631b8405c5: the emulated phone's clock stalls, and why
  isn't known. The measurements below are from dd0ab6e4fe with external Osmocom (OsmoBTS-TRX 1.12),
  unless they say otherwise

## What happens

Now and then `osmo-bts-trx` finds a clock indication from the virtual radio too late and shuts the
cell down:

```
Stale CLCK.ind: fn=4659 is 498714 us behind
… reason: TRX clock skew too high
```

The indications are 240–670 ms late. The supervisor restarts the BTS, and the phones lose the cell
for that time. It happens with one phone or two, with packet capture on or off, during registration,
call set-up, speech and release, from none to 18 times per cell in a run.
[clock-events.txt](2026-12-16-gsm-trx-clock-skew.assets/clock-events.txt) has excerpts of the BTS
and phone logs (each log grouped separately; frame numbers belong to their own cell).

**A cell can disappear completely.** With SGOLD on a single cell the
supervisor can exhaust all 20 restarts of `bts0` before the phone finishes
its first power scan. On M65 the first late clock indication was at frame
1448, about 399 ms behind. On C6V successive indications at frames 2023
and 2039 were about 268 and 466 ms behind. C72 also exhausted the limit.
Check `build/gsmnet/logs/supervisor.log` for `bts0 exited with 0, giving up`
and check for a running `osmo-bts-trx`. The PCU and the network supervisor
may both still be running. With the BTS gone the phone keeps searching
and receives no signal. A zero-signal scan in that state cannot establish
whether the handset's receiver works.

**The stock firmware shows it too**, without FW89 on either phone (EL71v45 and S75v40,
[stock-calls.txt](2026-12-16-gsm-trx-clock-skew.assets/stock-calls.txt)): both registered; one call
was up at the five-second check with 5 and 6 shutdowns, in the other run the EL71 got NO DIALTONE
with 9 and 7. So a failed call or message on this network isn't by itself an FW89 fault. The reverse
holds as well: some bad blocks come in runs without a shutdown.

**The phone's own clock stalls.** On 631b8405c5, a copy of `trxmux.py` that logs late frame reports
showed one EL71 and S75 call test with both phones about 30 frames (140 ms) behind at their first
reports, then a 350 ms gap at frame 471, and later gaps of 47 to 73 ms every few seconds (9 to 14
frames). The relay sets its clock by those reports, and the BTS shut the cell down in the first of
them and jumped 10 to 44 frames in the others. The host was mostly idle (load 2). What a call sees:

- a shutdown takes the call's channel: every downlink block is good, then every one is bad (all
  zeros) until the phone's loss counter ends the call with cause 16;
- a jump without a shutdown costs single blocks: "1 failed FACCH decodes".
- a long jump on a busy host ends the call without a shutdown: every downlink block from there on is bad. In one
  S66 call (load 44) the first bad frame was 12266; the serving cell's log has "We missed 34 timers", "RTP clock out of
  sync … (12250->12458)" and 451 bursts of its own refused with "enqueueing message failed (queue full, 1024 msgs)".
  The phone's frame timing against the cell was the same before and after, and a gap of five frames just before cost
  it nothing. Look for "queue full" in the serving cell's log before suspecting the phone.

## What should happen

The cell keeps its frame clock through calls and messaging.

## Minimal reproducer

With the [two-cell network](../gsm-test-network.md) set up and stopped, one test at a time,
each with a fresh name. Stock:

```sh
export PMB887X_BTS=/workspace/pmb887x-emu-latest/bts
net=third_party/siegsm/tools/gsmnet
python3 "$net/gsmnet.py" start --cells 2 --codecs fr
python3 "$net/stock_check.py" --prefix stock1 --out tmp/stock1 --skip sms,gprs --call-seconds 5
grep -c 'reason: TRX clock skew too high' build/gsmnet/logs/bts*.log
cp -r build/gsmnet/logs tmp/stock1/
python3 "$net/gsmnet.py" stop
```

FW89, with both debug images built:

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name skew-pair --dtmf reject
python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name skew-call        # one EL71
```

Count the explicit "TRX clock skew too high" reasons: the supervisor also restarts the PCU, and "PC
clock skew" and "missing clock" are other messages. Save the logs before the next test. A BTS
downlink trace alone doesn't show that a burst reached the phone; keep both sides.

## Possible cause: downlink slots reused too early

`qemu/hw/gsm/gsm-osmotrx.c` keeps downlink bursts in a 64-frame array and the read checks the exact
frame number. If the burst for frame n + 64 is stored before frame n is read, frame n is lost. In
three single calls without a clock shutdown, captured with

```sh
sudo tcpdump -i lo -s0 -U -w tmp/mux.pcap 'udp and host 127.0.0.1 and port 5750'
python3 third_party/siegsm/tools/gsmnet/gsmtap.py mux tmp/mux.pcap --tn 2 >tmp/mux.csv
```

(a row is a pair of downlinks 64 frames apart where the second was sent before the emulator's uplink
had passed the first):

| Call | Earlier frames of such pairs on TN2 | FACCH result |
|---|---|---|
| 1 | 3150–3156 | 10/10, no bad block |
| 2 | 3272–3293 | 10/10, three bad, 3283 to 3292 |
| 3 | 3151–3153 | 10/10, no bad block |

These are candidates, not observed overwrites: the capture can't see when QEMU stores or reads a
slot, and calls 1 and 3 show that a candidate alone doesn't lose a block. A trace of the emulator's
slot writes and failed reads would settle it.

## Effect on FW89

- Calls end with cause 16, 18, 27 or 47, or before the other phone rings. A test may fail in a run
  with a clock shutdown without a fault in FW89; repeat it. The tests keep their zero-error
  assertions, and a clean clock doesn't guarantee a pass.
- SMS: an acknowledgement lost to a shutdown makes the MSC deliver again. The inbox then holds
  identical copies whose service-centre timestamps differ, the MSC's `sent` field stays null, and a
  second segment may never be attempted. In three attempts watched closely the phone had sent both
  acknowledgements within five frames of the request, and the BTS shut down before the SDCCH
  confirmation.
- Registration and GPRS attach can fail for the same reason.
