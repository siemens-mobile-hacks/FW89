# TRX clock skew can stop an active GSM cell

- Phones: EL71 and S75, debug
- Status: open. Reproduced 2026-12-20 with external Osmocom and
  `/workspace/pmb887x-emu-latest/build/pmb887x-emu` at dd0ab6e4fe
  (QEMU 0831352cbc, BTS 721aa69), FW89 56ae52b1, SieGSM 3947f8e.

## Confirmed failure and scope

External `osmo-bts-trx` reports a stale clock indication and shuts
down the cell for excessive TRX clock skew. The cell should remain
available through call setup, speech and release. The failure occurs
intermittently with one or two phones, including with packet capture
disabled. See the [BTS and handset excerpts](2026-12-16-gsm-trx-clock-skew.assets/clock-events.txt)
and the [single-phone and paired commands](#retest-after-reducing-call-screen-redraws).
The excerpts group each log separately and omit terminal colours and
process addresses. Frame numbers belong to their respective cells.

The clock shutdown is confirmed at the virtual radio interface.
The logs do not isolate the source of the drift to QEMU, the mux,
the host scheduler or Osmocom. [Possible downlink buffer reuse](#downlink-timing-on-dd0ab6e4fe)
remains a hypothesis. Some failed decodes preceded shutdown and
others occurred in runs with no clock-skew shutdown.

## Stock call comparison on 2026-12-20

**Stock firmware also reproduces TRX clock-skew shutdowns and intermittent
call setup failure.** One stock call remained active at the five-second
check. Neither run demonstrated a drop during established speech.
The failure can occur without FW89 running on either phone. This does
not identify which component causes clock drift or explain every FW89
decode error.

From FW89 main 17c79354 with SieGSM tools 3947f8e, use the same default
emulator dd0ab6e4fe and external Osmocom setup as pair14 below. Set
`FW89_FULLFLASH_EL71` to stock EL71 v45 and `FW89_FULLFLASH_S75` to
stock S75 v40lg1. The runner uses disposable copies. Start with the
network stopped. Use a fresh name for each run.

```sh
export PMB887X_BTS=/workspace/pmb887x-emu-latest/bts
net=third_party/siegsm/tools/gsmnet
name=stock1
python3 "$net/gsmnet.py" start --cells 2 --codecs fr
python3 "$net/stock_check.py" --prefix "$name" --out "tmp/$name" --skip sms,gprs --call-seconds 5
grep -c 'reason: TRX clock skew too high' build/gsmnet/logs/bts*.log
cp -r build/gsmnet/logs "tmp/$name/"
python3 "$net/gsmnet.py" stop
```

Both phones registered in both runs. Counts are cumulative by BTS
(0 / 1) when the runner printed each result. They exclude PC clock
skew, missing clock and PCU restarts. See the [filtered AT responses,
BSC channels and clock events](2026-12-16-gsm-trx-clock-skew.assets/stock-calls.txt).

| Run | Dial accepted | Last call check | Before network stop |
|---|---|---|---|
| stock1 | 5 / 6 | 5 / 6 at active check | 5 / 7 |
| stock2 | 7 / 7 | 9 / 7 at ringing timeout | 9 / 7 |

In stock1 S75 rang and answered. The BSC reported two established
SPEECH_V1 channels and EL71 reported an active call via AT+CLCC.
The final additional TRX shutdown occurred after the active check.
In stock2 EL71 accepted ATD but subsequently reported NO DIALTONE.
S75 did not ring within 90 seconds. The two additional BTS 0 shutdowns
during that wait accompanied stale indications at FN 10559 and 11733.
One PC clock-skew shutdown also occurred on BTS 1 during the wait.
The stock test uses the AT interface and a host-time hold. It does
not check DTMF, decoded frame counts, normal clearing or reverse
calling as the FW89 keypad test does.

## Reproduction

The original paired run used emulator 9c9b5764b5 and SieGSM e6d5dbd.
The failure was also reproduced on 902ba35e62 on 2026-12-19.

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

### Follow-up with siegsm 15cbe5d

The single-part run recorded six clock-skew shutdowns on each BTS.
S75 stored the first text as ID 1. Its reply appeared as ID 3 in the
sending state. Two more copies of the first text then appeared as IDs
4 and 5. This run cannot confirm the final state of ID 3 from the latest
message alone.

The multipart case can be reproduced with the same setup and
`gsmnet_sms.py --no-build --multipart`. EL71 received acknowledgement
for both outbound parts. S75 showed IDs 1, 2 and 3 containing the same
151-character first segment. The MSC reported five failed attempts for
SMS 1. The two BTS logs recorded four and three clock-skew shutdowns.
A complete text at S75 was never observed. Neither run proves which
failures were due to timing. Retain the strict mailbox and reboot checks.

The paired A5/0 attempt ended with cause 27 before S75 rang. The earlier
log shows two Packet Paging Requests ignored by RLC/MAC, with no decoded
identity in the log. The later PACCH handoff is tracked separately in
[the GSM implementation notes](../gsm.md#35-circuit-paging-while-a-packet-channel-is-active).

### Delivery report run

With both debug images and siegsm 66a103f, run
`third_party/siegsm/test/emu/gsmnet_sms.py --no-build --report` on the
isolated two-cell network. EL71 showed Sent and S75 stored the exact text.
The single MSC database row had status_rep_req=1, msg_ref=1,
deliver_attempts=5 and sent=NULL. There was no report row. The EL71
timed out waiting for TP-ST 00. BTS 0 and 1 logged three and four
TRX clock skew shutdowns respectively. This does not establish why
the MSC missed the acknowledgement. The test still requires receipt,
the original Sent entry and recovery of both after reboot.

### SAPI 3 timing on the receiving S75

With SieGSM c340a40 and both new debug images, run the paired test
alone on a disposable two-cell network.

```sh
third_party/siegsm/test/emu/gsmnet_sms.py --no-build --name incall-ack1 --report --trace-pcu --trace-meas
```

Watch `build/run/incall-ack1-s75/serial.log` and
`build/gsmnet/logs/{bts1,msc,supervisor}.log` together. The 2026-12-16
run sampled appended lines every 200 ms of host time. The table gives
GSM frame numbers from the S75 and approximate host seconds since
launch for the matching BTS 1 clock-skew shutdown and MSC failure.

| Last downlink I frame | RR control 61 | Uplink I control 60 | SDCCH confirmations | BTS shutdown / failed attempt |
|---|---|---|---|---|
| 9763 | 9766 | 9771 | 9782, 9833 | 67.57 s / 1 |
| 14353 | 14356 | 14360 | 14372, 14423 | 90.04 s / 3 |
| 18433 | 18436 | 18440 | 18452, 18503 | 110.11 s / 5 |

The handset issued both uplink requests. Each time it advanced only
four or five GSM frames between them. The first pair of console lines
appeared 1.01 host seconds apart and the third pair 0.81 seconds apart.
The frame, mid and commit late counters stayed at zero. A channel
confirmation follows the scheduled fourth burst and cannot establish
reception by the BTS. In all three cases the ACCH loss counter started
falling at the shutdown, within the polling resolution. The handset
retried with control 70 and lost SAPI 3. EL71 retained its Sent entry
without receiving the requested report. This isolates a local network
clock failure in the acknowledgement window. It does not identify the
source of the host delay or prove delivery on a stable link.

### Named sender run

Run `gsmnet_sms.py --no-build --named` on the local two-cell network.
With siegsm 1541f1e, both MSC database rows had source TON 5, source
`FWTEST` and a null `sent` field after the run. The MSC discarded both
transactions with an SMS still pending and reported one failure each
before shutdown. Both inboxes retained the expected sender and text
through reboot. The test stops the phones after reception and a counter
increase, so it cannot establish delivery acknowledgement or rule out
early teardown. BTS 0 and 1 logged one and two clock skew shutdowns
respectively. No causal link was established.

### One-phase packet run

Run `gsmnet_cipher.py --no-build --packet --trace-pcu` alone. With
SieGSM firmware 9f89c8f and equivalent PCU debug logging, BTS 0 logged
five clock-skew shutdowns and BTS 1 logged two. Both phones logged
GMM attach failure. The harness timed out waiting for EL71 registration
before the PDP assertions. The [allocation trace](../gsm.md#one-phase-assignment)
shows the PCU received an uplink block and assigned four downlink
slots. The trace does not isolate the cause of the timeout.

### Two-phase packet run

Run `gsmnet_access.py --no-build` alone. The first successful run had
one clock-skew shutdown on each BTS and matched class 1 grants on both
phones. A repeat had two shutdowns per BTS. PCU 0 allocated a single
block on TN7 at frame 23348. PCU 1 allocated frames 11921 and 11986
on TN7 and reported timeouts for both. Neither handset logged a
confirmed uplink block in the assigned frames. Neither PCU decoded
a Packet Resource Request. Both phones logged T3310 timeouts.
A trace of the immediate assignments and handset receive windows
is needed before attributing the failure to clock skew.

Replaying the allocation logs by successful synchronization gives a
different stopping point for each board. On the failed repeat EL71
(ARFCN 512) sent RACH at 23270, 23328 and 23393 without establishing
a packet channel. S75 (517) sent RACH at 11846 and 11909, established
TN7, then logged no uplink TBF configuration. Its end report has one
PDCH command, 1482 unusable results, zero ready-to-send indications
and zero uplink requests. Both GMM rejections followed the timers.
On the successful run, EL71 FN 5191 and S75 FN 4576 matched their own
PCU reservations on TN7 and both applied mask 04 on TN2.

The debug trace now prints the RACH value and valid packet assignment
reference and timeslot. Every Packet Resource Request and its
confirmation bypass normal console sampling. The paired test correlates
by serving carrier and reports the recent access events for each failed
phone. It ends at allocation, before a PDP context is required.

### In-call SMS

Run the two-cell check alone from the FW89 root with both debug images.

```sh
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --in-call --trace-meas
```

The EL71 dials the S75, waits for active speech on both handsets and
submits a GSM-7 text. Before SieGSM 747b4ba the phone rejected the text
locally with `-ENETDOWN`. The MM connection had replaced the idle
substate with zero. With that fix EL71 accepts the text and requests a
second MM connection for protocol 9, SAPI 3. The log shows repeated
FACCH CM SERVICE REQUESTs without an acknowledgement. The S75 receives
a disconnect with cause 47. EL71 records a failed text with error 21.

Both BTS logs report a clock-skew shutdown during registration. Both
phones recovered and reached active speech. BTS 0 logged a second
clock-skew shutdown during this run. The supervisor recorded its
second restart at 12:25:16. The BSC logged 12 valid measurement reports
with zero neighbours. The run does not isolate why the SMS request
went unanswered. It never reached the reverse UCS-2 exchange, the
sustained-call check after texting or the mailbox reboot assertions.

A repeat with FW89 20cfa6a1 and SieGSM bc928cc reached registration
on both devices and EL71 outgoing dialling. Both BTS logs recorded
`TRX clock skew too high`. S75 never reported an incoming call and
EL71 ended with cause 47. This run did not reach SMS submission and
does not test the SACCH queue fix.

### Per-segment acknowledgement with retained MSC rows

Run each command alone with the paired debug builds and the local
test network prerequisites. Inspect the SMS database before starting
the next test, since the network creates a fresh database.

```sh
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --multipart
```

Using the f3941b4 test with 6834a5e images, EL71 reported a sent
message and S75 read the correct single text. The MSC still had a null
sent timestamp for row 1. The two BTS logs recorded two and seven
TRX clock skew shutdowns. The multipart run recorded seven and three.
The MSC retained two rows for reference 1, with headers
`06 08 04 00 01 02 01` and `06 08 04 00 01 02 02`. Both sent timestamps
were null. The first row had five delivery attempts and the second
had zero. The S75 mailbox returned the same 151-character prefix
under three record IDs. Segment two was never attempted, so the run
cannot test reassembly of two received segments.

With b02ddf1, after correcting the single MM release and RP reference
checks, the same single-text run still delivered the full text to S75
but left the MSC sent timestamp null. Both cells again restarted for
clock skew. The isolated relay tests and this network result measure
different stages.

### Half-rate and reassignment under clock loss

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas --hr-subslot 1
python3 third_party/siegsm/test/emu/gsmnet_reassign.py --no-build
```

With 6834a5e both phones reached active speech on TN2 on each half-rate
subchannel. Both runs lost the call before the planned release. On
subchannel 0 BTS 0 reported a stale clock at FN 5218, 389352 µs late.
On subchannel 1 BTS 0 reported FN 6472, 573898 µs late, and BTS 1
reported FN 6581, 276609 µs late. All three reports caused shutdown.
EL71 already had a failed SACCH at 4692 and 6369 respectively. The
shutdowns explain loss of service but do not establish the cause of
the first failed block.

The reassignment test established both TN2 links. BTS 0 stopped at a
stale FN 6157, 672291 µs late. S75 recorded cause 47 and neither phone
logged a new slot. This run did not exercise the switch itself.

## External network rerun on 2026-12-19

On the default emulator and OsmoBTS-TRX 1.12, the two-cell EL71 v45
and S75 v40 stock run recorded 18 and 7 explicit clock-skew shutdowns.
Both phones registered and the MSC recorded SMS delivery. A subsequent
dial returned NO DIALTONE. With FW89 debug and SieGSM 8154e58,
`gsmnet_pair.py --no-build --seconds 3 --trace-meas` recorded 4 and 8
such shutdowns. GSMTAP shows EL71 initiating a service request on
SDCCH before the call failed. The cell logged a stale clock indication
at FN 19298 (304073 µs late) during establishment. There was no CC SETUP
or paging for this call.

On a single GSM 900 cell the room-temperature stock S75 RF trace
contained two access attempts 220 frames apart. The second reached
OsmoBTS at FN 2275. The first maps to FN 2055, where OsmoBTS logged
a clock indication 299619 µs late and shut down. Both bursts matched
the expected stock timing and ramp. See the
[external comparison](../research/gsm-osmocom-comparison.md).

## Microsandbox repeat with SCTP and TUN

In the restarted krun guest, the [hot S75 comparison and patched debug
runs](../research/gsm-microsandbox.md) used the same default emulator.
Both phones registered in the two-cell call test. EL71 dialled 1001 and
ended with cause 16 before S75 reported an incoming call. The BTS logs
contain 18 and 8 clock-skew shutdowns. The independent EL71 test ended
with cause 18. Its BTS recorded five clock-skew shutdowns. GSMTAP shows
downlink SACCH/F orders starting at FN 3262 but no uplink SACCH/F. The
phone never logged a traffic-channel assignment. No assignment completion
was logged at the MSC. The shutdown counts cover whole runs and do not
establish the cause of either call failure.

Run the tests sequentially on the external network with the two debug
images and the patched SGSN first on PATH. Save build/gsmnet/logs before
starting the next command.

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name gsm-vm-pair --trace-meas
python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name gsm-vm-call
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --name gsm-vm-sms --trace-meas
```

## Single-cell FACCH capture

With the one-cell command above, test e6c5465 and EL71 firmware
424f5ba, gsm-next-call3 reached TCH/F. Loopback GSMTAP shows uplink
SABM (01 3f 01) at FN 4623 and downlink UA (01 73 01) at FN 4779.
The phone did not log a CRC-clean UA. The last BTS shutdown followed
`Stale CLCK.ind: fn=4659 is 498714 us behind`. The frame numbers
belong to different streams. A BTS downlink trace alone cannot
establish transmission to the handset. Keep both sides of the trace
when reproducing this with gsmnet_call.py and the default emulator.

## Release and SMS on 35599c2

Use the same three commands with the [fresh debug images](../research/gsm-microsandbox.md#fresh-debug-builds-with-siegsm-35599c2).
Capture GSMTAP on loopback UDP port 4729 and keep both BTS logs.

* gsm-next-call4 had six skew shutdowns. GSMTAP shows RELEASE COMPLETE
  from EL71 at FN 3640 and CHANNEL RELEASE from the BTS at 3674.
  The phone missed the latter and repeated RELEASE COMPLETE. The BTS
  reported a stale clock at 3697 (284126 us behind). The phone counted
  its first bad block at 3669. The log order does not identify the cause
  of the first bad block.
* gsm-next-pair1 recorded 13 and 10 skew shutdowns before cleanup.
  In pair2 there were four and nine. The receiving BTS reported stale
  clocks at 3647 and 5267 during the originating call. The originating
  BTS had no such entry between 448 and 6846. Its seven bad blocks at
  teardown remain unexplained. Both harnesses received SIGTERM.
* gsm-next-sms1 recorded four skew shutdowns per cell. On DCS 517 the
  last SAPI 3 downlink segments were at 8998 and 14404. The BTS decoded
  LAPDm RR at 9013 and 14419. Stale clocks at 9048 and 14434 (616274 and
  289733 us behind) preceded the next scheduled uplink blocks at 9064
  and 14470. Neither delivery produced a decoded uplink CP-ACK or
  RP-ACK. The MSC retained SMS 1 with a null sent field.

## Retest with the LAPD receive fix

Use the [same images and standalone commands](../research/gsm-microsandbox.md#osmocom-retest-after-merging-fw89-5b62c9f3).
The emulator and BSP have no local changes. A clean one-cell call and
bidirectional SMS are possible in this guest. Clock loss is intermittent.

* In call6 the MSC reported assignment complete and EL71 received
  FACCH UA at FN 3448. The BTS reported a stale clock at FN 3507,
  337368 us behind. The phone reported a bad SACCH at FN 3548.
  CONNECT ACK and normal teardown were missing. Call7 passed.
* In pair3 EL71 ended with cause 18 and in pair4 with cause 16.
  Neither S75 log reached incoming call state. The cells recorded
  five and four skew shutdowns in pair3 and two each in pair4.
  The latter included stale clocks at 3479 on the caller's ARFCN
  517 and 3807 on the receiver's ARFCN 512. These counts do not
  isolate a cause for the failed calls.
* A separate voice1 probe required Activate PDP Context Accept on both
  phones before calling. S75 received it. EL71 retried after T3380
  and timed out in the 160-second observation window. The wrapper
  received SIGTERM but the isolated runner recorded the failure.
  No call was placed. This does not test speech during data service.

## Paired calls with subscriber checks

Run from FW89 with the [external network](../research/gsm-microsandbox.md#osmocom-retest-after-merging-fw89-5b62c9f3)
and both debug images. Use a fresh test name for each invocation.

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name gsm-next-pair7 --dtmf reject
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name gsm-next-pair8
```

Before the single LOCI write and telephony wake changes, pair5 had a
location update accept on S75 at FN 2215 on 517. The phone logged
TMSI reallocation complete but the capture lacked its uplink. BTS 1
reported a stale clock at FN 2271, 526788 us late. In pair6 the MSC
could find only EL71, whose last displayed state was unregistered.
The test timed out before dialling.

Both paired runs below used FW89 7307415d images, SieGSM 5e6d475
and the additional test diagnostics in 7223f85. Both phones were
registered on the MSC and S75 rang in both runs.

* In pair7 both phones reached active on TN2. S75 on 512 returned
  14 SACCH reports through FN 5342. After its initial invalid sample
  all 13 were valid. The phone decoded downlink through FN 5420,
  then lost 32 consecutive blocks starting at FN 5524. The BTS
  declared radio link failure. EL71 on 517 still decoded downlink.
  S75 also reported six bad FACCH decodes at FN 4830 through 4852.
  After release it logged handset audio off -110 and a DSP hang
  on pipe 0, command 14. The only stale clock was at FN 622 before
  registration. Neither a clock shutdown nor the later DSP diagnostic
  establishes why this link failed.
* In pair8 S75 on 517 saw incoming call state. BTS 1 reported a
  stale clock at FN 10806, 302411 us late, and restarted. EL71 on
  512 received release complete at FN 10897 and reported cause 18.
  Neither phone reached active.

### Merged build fae58ee2

Rebuilt both boards after merging FW89 main 25846650. SieGSM was
7223f85. Use the first paired command above with a new name, or
`python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name gsm-next-call8`
for a single EL71.

* Pair9 recovered from limited service on S75, rang and reached active
  with both handset audio routes on. S75 decoded SACCH at FN 13220.
  Its BTS on 517 shut down at stale FN 13250 (477340 us late).
  S75 failed to decode FN 13324 onward. EL71 on 512 cleared with
  cause 47 and logged zero failed FACCH decodes. Neither expected
  DTMF rejection arrived before release.
* Call8 reached active, turned audio on and off, cleared with cause 16
  and logged FACCH 10/10. It failed the zero-error check at FN 3162
  (62 errors), between ALERTING and CONNECT. No BTS clock shutdown
  occurred. A clean network clock alone does not guarantee a pass.
* Call9 reached active and lost the link. The first failed decode
  was at FN 3201. The BTS reported stale FN 3223 (263028 us late)
  and five shutdowns in total. The phone reported cause 16 but the
  test did not confirm both MNCC release and return to service.
* Pair10 was a separate reverse probe using the same pair runner
  with only `call(phones[1], phones[0], folder, 5, dtmf="reject")`.
  Both MSC records were confirmed. S75 dialled 1000, received
  RR_REL_IND while waiting for the RR connection, and cleared with
  cause 16 before EL71 rang. The outer shell was interrupted, but
  the isolated runner completed and saved the failure and both logs.

## Downlink timing on dd0ab6e4fe

On 2026-12-20 the default emulator was dd0ab6e4fe (QEMU 0831352cbc,
BSP 911eaba592). The unchanged fae58ee2 EL71 and S75 debug images
were tested on the external network. To capture only the virtual
radio timing on a private test network, start this in another terminal
before starting the test, then interrupt tcpdump after the test exits.
Use a separate file for each run. Port 5750 carries the mux protocol.
The capture also contains the simulated call traffic.

```sh
sudo tcpdump -i lo -s0 -U -w tmp/mux.pcap 'udp and host 127.0.0.1 and port 5750'
```

```sh
python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name timing
python3 third_party/siegsm/tools/gsmnet/gsmtap.py mux tmp/mux.pcap --tn 2 >tmp/mux.csv
grep -aE 'tch (tn|periods|end)|call outgoing' build/run/timing/serial.log
```

Use the reported TN if different. For the paired test use the command
for pair7 above with a fresh name. Match the client port to the cell
through `build/gsmnet/logs/trxmux.log`, then to the phone by its
serving ARFCN. Check the rows within the traffic channel's lifetime.
A CSV row records two mux downlinks for the same client and timeslot,
64 frames apart. When the second was sent, the last emulator uplink
completion report still preceded the first frame. The next report
and the gap in host milliseconds bracket that send. The tool excludes
the tail after the last completion. No packet loss was reported by
tcpdump in the four runs below.

QEMU's `hw/gsm/gsm-osmotrx.c` stores these two bursts at the same
index in a 64-frame array. The read checks the exact frame number.
If the second write precedes the first read, the first burst will
be unavailable. The socket capture cannot see when QEMU handles the
datagrams or when the receiver reads the slot. The completion report
is for uplink. These are candidates for early reuse, not observed
overwrites. No firmware timeout, error threshold or emulator setting
was changed.

| EL71 single call | Earlier TN2 frames in candidate pairs during TCH | FACCH result |
|---|---|---|
| call10 | 3150–3156 | 10/10, zero bad, passed |
| call11 | 3272–3293 | 10/10, three bad, first 3283 last 3292, failed |
| call12 | 3151–3153 | 10/10, zero bad, passed |

All three reached active, cleared normally and had zero clock-skew
shutdowns. Call11 had already decoded RELEASE at 3266. The interval
between completions 3271 and 3272 was 46.328 ms. During it the mux
sent 3336–3344, sharing slots with 3272–3280. A further 13 candidate
pairs followed. This timing coincides with all three errors. The
shorter intervals in the successful calls show why a candidate alone
cannot diagnose a failure. A trace of the emulator's actual slot
writes and failed reads would discriminate between buffer reuse and
a later decode error.

Pair11 reached ringing. S75 on 512 decoded UA at 4206 and the BTS
saw assignment complete at 4212. Candidate earlier frames ran from
4216 to 4229. BTS 0 reported stale FN 4225 (247723 us late). S75's
first failed SACCH was at 4276. EL71 on 517 received RELEASE at
4353 and cleared with cause 18. The paired test now reports this
cause while waiting for active state.

A separate run with FW89 ba264efc tooling and the same images used
`python3 third_party/siegsm/test/emu/gsmnet_release.py --no-build --name gsm-next-release1`.
EL71 dialled S75, S75 rejected and EL71 saw cause 17. Both returned
home. The UI checks passed, but S75 lost the link. It logged its first
bad decode at 4085, BTS 1 reported a stale clock at 4097, and S75
eventually reached ACCH loss counter zero with 518 bad FACCH decodes.
S75 then dialled EL71, EL71 rang, S75 cancelled and both saw cause 16
and returned home with zero bad FACCH decodes on each side.
The third dial failed before the Centre
answer. GSMTAP recorded EL71's CM SERVICE REQUEST at FN 11206 on
512. BTS 0 reported stale FN 11215 (272194 us late). EL71 received
RR_REL_IND and ended with cause 16. This capture dropped packets at
the kernel, so missing packets cannot establish what the MSC saw.

## Retest after reducing call-screen redraws

FW89 56ae52b1 includes main 42e03ca9 and uses SieGSM 3947f8e. Both
debug images ran on the default dd0ab6e4fe emulator. For pair14 and
call13 use the bundled BTS project without the extra GSMTAP settings
or tcpdump. Run the tests separately and save the logs in between.

```sh
export PMB887X_BTS=/workspace/pmb887x-emu-latest/bts
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name gsm-next-pair14 --dtmf reject
python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name gsm-next-call13
```

* Pair14 confirmed both MSC records and both PDP activations. S75 on
  512 rang and sent CONNECT. It never reached active. Its first failed
  decode was at FN 12435. BTS 0 reported stale FN 12443 (289306 us
  late). S75 repeated CONNECT, lost the link and ended with cause 16.
  EL71 on 517 received CONNECT at FN 12604 and turned on handset
  audio. Its three bad FACCH results were at FN 12621 through 12630.
  It received RELEASE at 12704 and turned audio off. This did not
  exercise DTMF or the return call.
* Call13 on EL71 reached CONNECT at FN 3179. The phone logged the
  uplink CONNECT ACK and handset audio on. The BTS reported stale
  FN 3217 (277323 us late). The first missing SACCH was at FN 3236.
  The MNCC endpoint did not see the acknowledgment and the test
  could not confirm normal clearing.
* Earlier, pair13 used the in-place call refresh before the separate
  status-bar optimization. It used the standalone mux and loopback
  capture. S75 received LOCATION UPDATING ACCEPT on 512 at FN 2215
  and logged TMSI REALLOCATION COMPLETE. BTS 0 reported stale FN 2239.
  The MSC could find EL71 but had no subscriber for S75. The readiness
  check timed out without dialling. Pair12 stopped before boot because
  the capture wrapper expected an unbuffered PCAP header.
* Release2 ran `gsmnet_release.py --no-build` with the bundled BTS
  and no capture. Both MSC records were present. S75's BTS 0 on 512
  reported stale FN 3827 (243461 us late). EL71 on 517 continued to
  decode SACCH through a T3190 expiry, received RELEASE at 5809
  and cleared with cause 27 before S75 rang. The reject and cancel
  actions were never reached.
* Voice2 used the separate two-phone probe that waits up to 160 s per
  handset for Activate PDP Context Accept before dialling. EL71 saw
  the accept. S75 did not. Its phone log showed registration, but
  the MSC query found no S75 record. No call was placed.

### BSIC 47, 2026-12-20

Isolated OsmoBTS-TRX on DCS 512, pmb887x-emu dd0ab6e4fe, EL71
debug, outgoing full-rate call to the local MNCC answering endpoint.
The SCTP services ran in a User-Mode Linux guest with trxmux exposed
on the local loopback link. In one run the BTS stopped at FN 3972
(264788 us behind) just after the handset sent CONNECT ACK. In a
repeat with no concurrent builds, the MSC confirmed connection, but
the BTS stopped at FN 4036 (300580 us behind). The last good FACCH
was at FN 4002 and the first failed SACCH at FN 4068. The phone later
attached to GPRS after the BTS restarted. A separate EL71 run cleared
normally and returned to idle but had three bad blocks, including
SACCH FN 4276. No clock shutdown during that call was established.
E71 on the same cell passed the complete call with zero bad blocks.
