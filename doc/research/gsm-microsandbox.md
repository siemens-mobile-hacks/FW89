# External GSM in Microsandbox, 2026-12-19

The restarted x86-64 krun guest (Linux 6.12.118) accepted SCTP sockets and a
temporary TUNSETIFF interface. After `bash scripts/setup-gsmnet.sh`, the
two-cell network brought up apn0 at 172.16.32.1/24. The SGSN process used
`build/gsmnet-sgsn/osmo-sgsn` (1.13.2 with the LLC patch). The phones used
the default emulator 902ba35e62 and disposable copies of the stock flashes.

## S75 at the hot setting

These comparisons used FW89 5d173a36 and SieGSM f899b04. Follow the
[external RF setup](gsm-osmocom-comparison.md) with the packet service off,
GSM900, ARFCN 30, a 23 dBm BSC limit (PCL 10) and M_0 at 3000 ohms (66 °C
setting). The loopback capture was restarted with each private network.

| Run | Observation |
| --- | --- |
| vm89-hot1 | Stock completed the exchange with 37 bursts. FW89 timed out. The BTS log contains seven clock-skew shutdowns across the two boots. |
| vm89-hot2 | FW89 registered after RACHs at 3287, 9847 and 14804. Repeated location updates fail the strict sequence check. Four clock-skew shutdowns occurred. |
| vm89-hot3 | On a fresh cell FW89 used one RACH at 14702. The comparison with hot1 stock passed for all 25 FW89 bursts, including TX commands, timing, ramp words and frame accounting. |

For hot2, the three SABMs decoded at 3352, 9931 and 14878 agree with the
first four-burst groups after the respective access attempts. In the final
attempt the subsequent RF groups began at 14980, 15031, 15133, 15153 and
15184. The group at 15153 falls in the SACCH slot (FN modulo 102 equals 57)
and has no corresponding BTS decode. These observations cannot identify
the payload of frames 10390–10393 in the earlier osmo-s75-23 failure.

Extract the vm89 archive into a fresh checkout for replay. The hot3 stock
files duplicate the hot1 reference. The second command should still fail.

```sh
python3 test/emu/gsm_rf_test.py --replay --osmocom tmp/cell.pcap --board s75 --name vm89-hot3 --arfcn 30 --pcl 10 --ohm 3000
python3 test/emu/gsm_rf_test.py --replay --osmocom tmp/cell.pcap --board s75 --name osmo-s75-23 --arfcn 30 --pcl 10 --ohm 3000
```

No FW89 uplink SACCH report decoded in hot3. Stock reported an invalid
RXLEV of 51. FW89 held R2 at 0x15 for demodulation and 0x2d for monitors.
Stock used 0x12, 0x14 and 0x15 for demodulation and 0x14 and 0x15 for
monitors. This run cannot establish closed-loop power tracking, AGC
response to fades or physical output power.

## Initial measurement report

In the earlier fw-retry EL71 serial log, the initial traffic SACCH request
comes between DM release and establishment. At this point l1_queue_data
rejects the request because the dedicated channel is inactive.
Establishment also clears both queues. The capture contains zero uplink
blocks at FN 4406 and 4510. The first usable report is at 4614.

SieGSM 424f5ba queues the initial measurement after establishment and cipher
setup. The host regression exercises the real Layer 23 and LAPDm queue for
fixed and hopping traffic channels and SDCCH. It failed on the original
request order. All 50 host tests passed with the change.

The live test used 5d173a36 debug build objects. Relinking the original
objects reproduced both cached ELFs and both images byte for byte. The test
images replace only the patched gsm48_rr.c object and set the modified
image flag. In gsm-vm-pair both phones sent well-formed initial SDCCH
reports, on ARFCN 512 at 2199 and 517 at 3015. Both reports carry PCL 7,
TA 0 and the invalid-measurement bit. These are initial reports before
samples exist. Exclude them from receiver calibration.

The [clock-skew report](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md)
records both call failures. Neither test verified uplink SACCH/F startup
or sustained speech. The one-second Layer 23 reporting timer is unchanged.

## Packet service

The one-cell packet tests used DCS 1800 with the original GPRS templates,
GSMTAP and `--no-gprs-ciphering`. On stock EL71, AT+CGACT=1,1 returned OK,
CGATT returned 1, CGREG returned 0,1 and CGPADDR returned 172.16.32.2.
On baseline FW89 S75 a separate network issued PDP Accept and the phone
reported fw89tun0 at 172.16.32.2/30 RUNNING. The HTTP harness was interrupted
after the command was accepted. A second S75 boot timed out before PDP
activation. The patched S75 also received PDP Accept during the pair run.

In the SMS run, EL71 registered and S75 received PDP Accept. S75 did not
complete circuit-switched registration within the test window. No SMS
was sent. Each cell logged 17 clock-skew shutdowns.

In vm89-data3 the patched EL71 booted with the emulator default ESN and
a virtual test SIM. It received PDP Accept and reported fw89tun0 RUNNING
at 172.16.32.2/30. A local HTTP server bound to apn0 on 172.16.32.1:18098
served a 77-byte page. After repeated SYN and SYN-ACK packets the server
logged GET / HTTP/1.1 from 172.16.32.2 with status 200. The phone logged
`browser: loaded http://172.16.32.1:18098/ status=200 bytes=77 links=0`.
This verifies bidirectional local IP through the external GGSN. Internet
routing, HTTPS and S75 HTTP were not verified.

## Patched S75 repeat

The patched S75 used the same M_0 setting, carrier, power limit and hot1
stock capture. All kept regions were byte-identical to the stock base.
The baseline flash had an ESN sidecar and the patched flash used the
emulator default. Acquisition gain varied across boots of each image.

* vm89-hot4 completed after multiple location updates. The strict check
  rejected the sequence. All 119 bursts matched at least one stock TX
  template in a separate programming-only comparison.
* vm89-hot5 timed out before the required accepted update and DISC.
* vm89-hot6 passed the strict comparison. All 29 bursts matched the
  applicable stock TX templates and frame accounting. The BTS decoded
  RACH at 14297 and an initial SDCCH SACCH report at 14439 with PCL 10
  and RXLEV 0 marked invalid. Demodulation held R2 at 0x14 and monitors
  used 0x2d. The replay uses the hot3 command above with --name vm89-hot6.

## Single-handset call

On OsmoMSC 1.16.0 the earlier gsm-vm-call log says that 1001 was
unknown. The old positive check also matched the error
`Assignment done in unexpected CC state`. The revised one-cell test
provisions the caller and answers 1001 through a local MNCC v8 endpoint.
It waits for the MGW address after assignment, sends alert and answer,
then requires CONNECT ACK and active state on the phone before hangup.
It checks the MSC's `Assignment Complete: RAN:` entry after dialling,
cause 16, MNCC release and a registration indication after TCH teardown.
The endpoint discards speech. This test covers signalling only.

The diagnostic gsm-next-call3 used the earlier 424f5ba image and
e6c5465 test. The BTS decoded a FACCH SABM and logged a downlink UA.
The phone missed the UA during a [clock-skew shutdown](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#single-cell-facch-capture).

## Fresh debug builds with SieGSM 35599c2

The base was FW89 b793e2aa. Both debug builds used the matching
prebuilt phoneME and ran its i386 preverifier with qemu-i386 in the
guest. Both ARM ELFs contained gsm48_rr_tch_period. The phone emulator,
BSP, calibration tables and power steps were unchanged. Use the
[three commands](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#microsandbox-repeat-with-sctp-and-tun)
with distinct names, the patched SGSN and GSMTAP on loopback.

* gsm-next-call4 reached FACCH UA, MSC assignment completion, active
  state, CONNECT ACK, local hangup, cause 16 and registration after
  teardown. The strict test failed with 714 DSP errors. The BTS decoded
  two reports at 3366 and 3470. RXLEV changed from invalid 0 to valid 63.
* gsm-next-pair1 and pair2 were interrupted by SIGTERM before a final
  verdict. Only S75 printed registration in pair1. In pair2 both
  registered. EL71 reached TCH/F on TN 2 and ended with cause 27 before
  S75 rang. EL71 counted 21 SACCH writes and 20 successful receives.
  Seven bad blocks fell between FN 5623 and 5649. It subsequently
  decoded CHANNEL RELEASE and UA.
* gsm-next-sms1 delivered `Hello^[]{}~` to the S75 inbox. The MSC row
  remained unsent after two deliveries. The test failed before the
  reverse message or reboot checks.

### Reporting cadence and power orders

In pair2 the BTS decoded 18 consecutive uplink measurement reports on
DCS 512, FN 3678 through 5446 inclusive, exactly 104 frames apart.
There were no all-zero blocks in that sequence. The first reported
invalid RXLEV 0, the remaining 17 valid RXLEV 63. TA stayed zero.

| PCL | First BTS downlink FN | First phone decode FN | First BTS uplink FN |
| --- | --- | --- | --- |
| 8 | 3990 | 4068 | 4198 |
| 9 | 4406 | 4484 | 4614 |
| 10 | 4822 | 4900 | 5030 |
| 11 | 5238 | 5316 | 5446 |

The initial PCL was 7. For each change the next phone uplink log
showed the new level. The first matching uplink GSMTAP block was
208 frames after the first downlink order. L1 snapshots the applied
level before stepping toward the target (see [the schedule](../hw/gsm-l1.md#sacch-power-and-timing-orders-on-el71)).
The capture measures header contents. It cannot establish radiated
power, ramp shape or gain accuracy. Compare with the [earlier stock
and FW89 runs](gsm-osmocom-comparison.md). The earlier two empty
blocks did not recur here. The two-cell call remains unverified.

## Osmocom retest after merging FW89 5b62c9f3

FW89 bfa6c08f contains the tested code. SieGSM eb6ddab includes main's
241916d sleep changes. The ARM images were built at the 55528a1 pin.
The only changes from 55528a1 to eb6ddab are two Python test files.
The guest used the default 902ba35e62 emulator, patched SGSN and a
guest-local tmpfs for the disposable build/run directory. Osmocom kept
its regular build/gsmnet directory. No BTS timeout or acceptance limits
changed. The following commands ran sequentially.

```sh
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --name gsm-next-sms9
python3 third_party/siegsm/test/emu/gsmnet_call.py --no-build --name gsm-next-call7
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --name gsm-next-pair4 --dtmf reject
```

* **sms9 passed.** EL71 sent `Hello^[]{}~` to S75 and S75 replied
  `Привет`. Both database rows had sent timestamps. Uplink RP-ACKs
  occurred at FN 12430 on 517 and 14317 on 512. The test booted both
  phones with their saved flashes and checked both inboxes and Sent.
  There were seven and five clock-skew shutdowns. The first row had
  three delivery attempts. S75 displayed incoming ID 1 during the
  exchange and incoming ID 2 after reboot, with outgoing ID 3.
  The repeated deliveries had different service-centre timestamps.
  The test does not establish exactly-once delivery. Discarding text
  solely on a sender and body match could lose an intentional repeat.
* **call7 passed.** EL71 reached active state and CONNECT ACK,
  cleared with cause 16 and returned to service. The DSP counted
  FACCH 11/11, SACCH 4/3 and zero bad blocks. The one skew shutdown
  at FN 2606 preceded assignment. This is a one-handset signalling test.
* **pair4 failed.** Both phones registered. EL71 dialled but S75 did
  not ring. See [remaining failures](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#retest-with-the-lapd-receive-fix).

The [SMS store notes](../sms-dat.md#interruption-during-a-segmented-delivery)
describe the LAPD regression, release race and buffered flash change.
Before the flash change, one pair of SMS requests in sms3 was observed
1.06 s apart. In sms5 the intervals were about 0.28 and 0.26 s. These
are samples of serial output under different loads. Only the bus-model
test isolates the reduction in program commands.

Other runs are retained with the captures. Call5 passed on the prior
35599c2 image with zero bad blocks. Sms2 timed out on a valid direct
return to idle and the database still showed an unacknowledged message.
Sms3 included RP-ERROR 96. Sms4 got network cause 38. Sms5 reached
RP-ACK on retry but the reverse send failed with error 21. In sms6
the first sender lost SAPI 3. Sms7 failed before launch because the
supervisor recreates its run directory, which was a mount point in
that experiment. Sms8 was interrupted. These runs are excluded from
the successful results.

## Paired call registration and status wakeups

SieGSM 7f65cfd queues one SIM LOCI write after processing the optional
identity in LOCATION UPDATING ACCEPT. Previously it could queue a write
with the old identity followed by a second write. The MM host test
records the identity at the time of the write, the write count and the
order relative to RR completion for TMSI, IMSI and absent identity.
A handset accepting the allocation does not establish that the MSC
received the completion.

FW89 7307415d keeps notifications coalesced while draining the status
pipe and rearms them before reading registration and call state.
Previously a concurrent notification could leave the pipe empty and
the pending flag set, suppressing later wakes. The host test injects
a notification during the read and verifies the next wake with poll.
Both regression tests failed before the respective fixes.

SieGSM 7223f85 includes the paired test changes. Before entering digits
and again before pressing Call, it checks current service and nonzero
signal on both handsets and verifies both subscriber records on the
MSC. It reports changes for each phone and catches caller release
while waiting for ringing. The test still requires both call directions,
sustained downlink, normal release, zero bad FACCH decodes and audio
shutdown. See the [paired run details](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#paired-calls-with-subscriber-checks).

## Live call screen refresh

FW89 56ae52b1 updates call labels and softkeys in place. An incoming
call still opens the call screen. A call event alone no longer rebuilds
the signal and battery bar. Registration and PIN events still update it.

The host UI runner counts the pixels flushed between a status command
and the next `px partial` assertion in `test/ui/calls.walk`. Each of the
four transitions previously flushed the whole screen. The same walk
and screenshot references on the new code gave these counts.

| Board | Full screen | Alerting | Active | Held | Ended |
|---|---:|---:|---:|---:|---:|
| EL71 | 76800 | 17556 | 20100 | 19908 | 23928 |
| S75 | 23232 | 5838 | 6766 | 6640 | 8416 |

The runner injects status commands. The comparison isolates UI work,
without measuring DSP or network latency. The [live retest](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#retest-after-reducing-call-screen-redraws)
still showed clock failures with packet capture off.
