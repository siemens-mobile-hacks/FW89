# GSM implementation and verification

FW89 uses SieGSM for the radio and Osmocom Layer 23 for signalling.
This page records the implementation and its test evidence through
2026-12-16. The [GSM gap list](research/gsm-gap-list.md) tracks work
still needed. Numbers in parentheses refer to the original gap IDs.
Radio stack paths are relative to `third_party/siegsm`.

Both EL71 and S75 debug images built with SieGSM `1541f1e`. Both virtual
phones passed the SIM read and copy tests. The named sender test also
passed on both boards. Call and network SMS results below identify the
revisions tested. No physical handset was tested.

## Radio and calibration

| Function | Implementation and evidence |
|---|---|
| Search and alignment (5, 6) | `l1_fcch_freq_ok()` retries FCCH results outside ±359. `test_l1_camp_tx` covers rejection. The built-in cell stayed within ±15. After SCH, `l1_sync.c` applies the equaliser position relative to the stock reference with negative wrap. Both bare suites passed with `774048e`. See [DSP facts 45 and 54](hw/gsm-l1-dsp.md). |
| Gain and level (11, 25, 27) | The four-pass scan uses EELITE 55, 56, 58 and 285. `l1_dsp_mon_level()` matches EL71 A0A74546. It maps 0xFF80 to zero, preserves other negatives and shifts non-negative readings right by two. Fixed-gain camp levels are marked uncalibrated. See [RF facts 22 and 35](hw/gsm-l1-rf.md). |
| AFC (4, 26) | The start value uses EEFULL 5439 and 5437 and EELITE 306. At three VCXO temperatures it matched stock on both boards. DSP word 0x57A is a receiver reference. The stock loop runs through A0B2110A and the callback at A8F1D6D8. See [calibration facts 44–46](hw/gsm-l1-calibration.md). |
| Modulator (20) | `l1_modu_cal` reads the phone’s EELITE 65 at startup and selects the band’s I/Q pair on each rearm. Missing calibration prevents L1 startup. `test_l1_modu_<board>` covers synthetic and donor blocks. See [calibration facts 40–43](hw/gsm-l1-calibration.md). |
| Transmit power and timing (12, 13) | The single-slot GMSK path uses the band class, ramps from EELITE 1–7 and 15, AM loop from 27 and channel correction. `l1_txpower.c` applies power orders at reporting boundaries. EL71 reflected PCL 7–15 in SDCCH uplink headers. Host tests cover both SDCCH layouts and all eight full-rate slots. The scheduler retains [assignment timing advance](hw/gsm-l1.md#timing-advance-at-dedicated-assignment) from Layer23 through DM EST. Host tests cover nonzero advance, the 0x7F sentinel and SDCCH fallback. Live timing advance was zero. |
| Shutdown (10) | `hal/src/rf/rf.c` lowers PM_RF2_EN on L1 stop, flight mode and failed start. `test_rf_power` covers both boards. See [RF shutdown](hw/gsm-l1-rf.md#rf-shutdown-on-el71). |
| Build and diagnostics (9, 22, 23) | The bare build generates `fw89_dsp_stream.h` with `tools/dsp_bundle.py`. NuttX discovers the same L1 source directory as `gsm-l1/run.py` and rejects a missing staged `gsm_l1.c`. GSM-on and GSM-off builds were checked with a scratch source. `fw89 radio` exposes late frame, INT1 and window commit counters from `hal/src/tpu/tpu.c`. See [DSP fact 49](hw/gsm-l1-dsp.md). |

## Cell access and mobility

* **Bands (30).** The L1CTL bridge accepts E-GSM 975–1023. Layer 23
  applies EELITE 299 before scanning and rebuilds its frequency map
  (`a27d493`). All four donors lack the optional block. EL71, E71,
  S75 and S68 default to 0x1B. GSM 850 requires an explicit mask bit.
  The host test `osmocom.bands` compares the frequency map with the
  phone’s Classmark 2 and decoded Classmark 3 for all 64 low-bit masks
  and a user-disabled DCS band. See [stock loaders](hw/gsm-l1-calibration.md#band-mask-on-s75-s68-and-e71).
* **Random access (8).** Non-combined cells allow all 51 frames.
  Combined cells use 4–5, 14–36 and 45–46. `l1_camp.c` at `7509344`
  passed both layouts over 102 frames and both boards passed `gsm-l1`.
  See [TS 45.002 §7](https://www.etsi.org/deliver/etsi_ts/145000_145099/145002/17.00.00_60/ts_145002v170000p.pdf).
* **Assignment (3, 17).** Fixed and hopping SDCCH, TCH/F and PDCH
  support timed dedicated frequency changes. Common channels stay on
  BCCH. `test_hopping` checks 1,048,576 vectors against libosmocore,
  including all 64 HSNs, allocation sizes 1–64, frame wrap and TSC
  changes. `test_l1_pdch` checks ARFCN 0 and BCCH fallback. `test_l1_tch`
  covers TN2 to TN5, same-slot restart, cancellation and shutdown.
  L1 undoes the applied slot offset on release.
* **Live reassignment (17).** In the first paired run the BSC and EL71
  agreed on TN2 to TN3. The old channel ended with zero bad FACCH blocks
  and the new channel decoded SACCH through FN 10737. BTS 1 reported
  TRX clock skew and lost the S75 link. The call ended with cause 47.
  `gsmnet_reassign.py` checks the subscriber on both slots, the old
  channel's counters, both downlinks and release in both directions.
* **Traffic-channel preparation.** A queued FACCH block waits for the
  [stock preparation positions](hw/gsm-l1.md#uplink-facch-timing-on-el71)
  before the driver writes the DSP request. The driver primes and
  restores the [idle FACCH buffer](hw/gsm-l1.md#idle-facch-buffer-on-el71)
  without a transmit request. Half-rate subchannel 1
  omits neighbour monitor preparation on frames 11 and 12 modulo 26.
  The frame-start handler confirms completed transmissions before
  submitting queued traffic. At the mid-frame interrupt the driver
  [acknowledges a partial SACCH period](hw/gsm-l1.md#first-sacch-result-on-a-traffic-channel)
  without delivering a stale header.
  Host tests cover all timeslots, both subchannels, requests crossing
  the hyperframe and cancellation on channel release.
* **FACCH result timing (1).** The driver acknowledges a speech-only
  opportunity without delivering the buffer. In the paired logs
  `night7-pair`, `night16-efr`, `shift1-tn` and `incall-m2` all clean
  FACCH results arrived at FN modulo 26 of 3, 7, 11, 16, 20 or 24.
  `incall-hr0` used only 7, 16 and 24. These are the frames immediately
  preceding the corresponding [stock schedule positions](hw/gsm-l1.md#facch-result-acknowledgement).
  The DSP host test covers the empty, accepted and failed cases.
* **SACCH orders.** Valid downlink headers update the pending power
  and timing orders, including during SAPI 3 signalling. At the
  [stock preparation times](hw/gsm-l1.md#sacch-power-and-timing-orders-on-el71)
  the driver applies the advance and saves the power level for the next
  report. It then steps toward the new level. Host tests replay the
  first power change on each half-rate subchannel. Physical transmit
  power and nonzero propagation delay still require measurement.
* **Measurement reports (7).** FR and EFR use speech, FACCH and SACCH
  errors for FULL and SUB quality. RR ranks six permitted neighbours
  with recent system information and known BSIC. All 64 requested
  entries fit one queue message. See [DSP facts 55–58](hw/gsm-l1-dsp.md).
* **Release (24, 29).** SDCCH release sends BB_OFF once before common
  channel reads. Inactive release sends nothing and TCH uses IDLE.
  Both boards passed 32 checks including fresh SI3, SI4 and paging.
  GSM off and user shutdown request IMSI detach before L1 stops.
  `gsmnet_detach.py` verified MSC detach and re-registration on both
  phones. EL71 also preserved GSM off across reboot.
* **Leaving idle (34).** `mobile-leave-idle-neighbour.patch` clears the
  pending neighbour when RR leaves idle and returns both sync outcomes
  to the serving cell. `osmocom.cs_leave_idle` covers normal and limited
  service. The [failure trace](#neighbour-search-and-immediate-assignment)
  distinguishes this race from later SMS redelivery.

## Calls and ciphering

The L1CTL bridge accounts for the uplink header before decoding a
cipher request. CIPH_KEY on pipe 2 carries the algorithm number.
Channel commands retain 0xFFFF. The third frame word supplies
`T1 = (FN / 1326) mod 2048` instead of the old constant 1 (21).
This fixed loss of the second ciphered block. Both phones completed
A5/1 location update and reached active calls. Intermittent FACCH errors
also occur on A5/0 (1). See [DSP facts 44–45](hw/gsm-l1-dsp.md).

TCH/F uses TCH_26 with CHT 1 for FR and CHT 2 for EFR (2).
`gsmnet_cipher.py --packet --calls --codecs efr,fr` negotiated mode 33
in both directions. Clean runs held 728 frames and cleared normally.
TCH/H uses CHT 9 with the assigned subchannel in PAR3. When FACCH
occupies either [subset window](hw/gsm-l1.md#half-rate-subset-quality-on-el71),
RXQUAL SUB uses SACCH alone for the entire period. Host tests cover
both subchannels on every timeslot. The
[stock captures](hw/gsm-l1.md#half-rate-schedule-selection) confirm
both subchannels. The paired tests use `--codecs hr` and optionally
`--hr-subslot 1` to reserve subslot 0 on fixed TCH/H timeslot 2.
They match each handset assignment against the BSC subscriber and
channel records. On 2026-12-16 `incall-hr0` and `hrone-a` reached
active calls on EL71 and S75 on subchannels 0 and 1 respectively.
The BSC logged established TCH_H legs on both cells. Neither run
passed the sustained call and release checks. On subchannel 0 the
last logged SACCH frames were EL71 5732 and S75 5524. On subchannel
1 both handset DSPs wrote CHT 9 and PAR3 1, then the BSC lost a
link before the subscriber check. Both BTS logs reported host clock
errors over 500 ms. Repeat both cases after the FACCH acknowledgement
change. AMR remains disabled. The [call tests](#network-results)
measure signalling and frame counts. They cannot establish speech quality.

Incoming SETUP supplies caller ID. DTMF, hold and resume reach MNCC
and have host and UI coverage (31). The built-in MSC handler rejected START twice
and both callers recovered. The audio output thread resets the tone
generator with its initializer to avoid a zero-rate fade on release.
`audiod.unit` reproduces the original idle release error.

### Receive path

* SieGSM `7bcabc1` marks idle serving and neighbour samples consumed by
  setting bit 15 and preserving the other bits. The signed scan reader
  remains separate. The host DSP test checks all eight slots, repeated
  reads and the no-signal value. All 41 selected host checks passed.
  Both debug builds passed `cellmon_test.py --no-build` on the two-cell
  network. EL71 and S75 reported serving ARFCN 512 and neighbour 517.
  These tests verify the reported cells. Absolute levels still need RF
  calibration.
  [DSP fact 14](hw/gsm-l1-dsp.md) covers the EL71 reader. Dedicated
  measurements now use the [EL71 two-frame schedule](hw/gsm-l1.md#dedicated-monitor-timing-on-el71).
  A complete consistent SI5 allocation replaces the idle list. An
  incomplete or mismatched allocation clears the request. SDCCH
  transmit windows retain the dedicated carrier. L1 reads fresh slot
  zero samples before frame acknowledgement and batches per-cell
  averages at the reporting boundary. The monitor index stays disabled
  as in the dedicated trace. The sanitized host test covers all SDCCH
  subchannels and TCH/F slots, stale results, frame counter wrap and a
  32-cell list. The paired network reported valid serving quality and
  zero neighbours. Each phone receives [one cell's downlink](emu-gaps/2026-12-16-gsm-neighbour-downlink.md).
  Live neighbour verification remains under gap 7.

* The bridge maps failed CCH decodes to the layer 23 loss value 2 and excludes
  them from cached system information. Packet blocks with invalid CRC no longer
  supply payloads or uplink grants.
* FACCH availability is at word 0x141. The result and acknowledgement belong at
  0x143. The old driver wrote 3 over the availability flag and could forward
  invalid data. See DSP facts 51–52 and the recording memory test in test_l1_pdch.

## Packet service

GPRS runs on one slot. CS-2 through CS-4 record sizes follow
[DSP facts 47–48](hw/gsm-l1-dsp.md). The attachment fixes (33)
prevent neighbour retuning during packet access, preserve CS-2 uplinks,
restore TPU timing after slot changes and correct GMM SIM response
ownership. Dynamic IPv4 allocation no longer requests static 0.0.0.0.
Both phones received PDP Accept and active TUN addresses on the
two-cell A5/1 network. A5/1 here applies to the circuit side.
The packet test checks interface state and all three timing counters.

### 35. Circuit paging while a packet channel is active

In the EL71 to S75 attempt that ended with cause 27 before ringing, S75
ignored Packet Paging Requests on TS4 at frames 3965 and 4181. The earlier
log did not include their destination, so it cannot establish either was
for S75. [TS 44.060 §7](https://www.etsi.org/deliver/etsi_ts/144000_144099/144060/05.06.00_60/ts_144060v050600p.pdf#page=45)
allows circuit pages on PACCH during packet transfer.

In a later S75 call the phone matched PACCH pages at 3943 and 4160.
The transfer lasted until 5233. The first serving block at 5255 was
already 1095 frames (about 5.05 seconds) after the last page.

EL71 reports a circuit match immediately to Mobility Management.
[TS 44.060 §6.1.4](https://www.etsi.org/deliver/etsi_ts/144000_144099/144060/10.13.00_60/ts_144060v101300p.pdf#page=70)
allows a Class B station to abort packet transfers for a circuit
response. SieGSM drains scheduled poll replies before releasing both
directions. The watchdog bounds this wait at 100 GSM frames and
repeated pages do not restart it. A final downlink acknowledgement
does not request another uplink transfer. Layer 1 finishes queued
control blocks before restoring the common control channel.
Queued LLC data waits while the circuit connection is pending or
active. On the first serving block an ordinary RR setup takes priority.
Otherwise the subscriber, location and serving cell are checked again
before RR starts the requested access. A five-second local limit
discards stale pages. The first idle BCCH lets the packet stack resume.
`osmocom.packet_page` exercises mixed page types and both identities.
`osmocom.rlcmac_circuit_page` keeps an unrelated transfer active,
then checks release, deferral and resumption for a matched page.

`gsmnet_access.py --no-build --page el71` (or `--page s75`) uses the
isolated MSC to page the selected test subscriber during a downlink
TBF. The handset must take the saved PACCH page and confirm a RACH
before another packet channel opens. The MSC accepted paging response
counter must advance by exactly one. An ordinary CCCH page or a dropped
access by itself cannot pass this test.

In the first EL71 run the PCU scheduled a page for the assigned TMSI
at frame 3245 on TN2. The packet channel ended at 4357, a RACH was
confirmed at 4710 and the MSC accepted one response. No handset trace
identified this as the pending PACCH page. The same PCU block decodes
and matches in `osmocom.packet_page`. A repeated CCCH page remains
a possible explanation for the live response.

After the joint release change, both targeted runs passed on 6834a5e.
EL71 matched the TN2 page at frame 13710, left PDCH at 13719 and
confirmed RACH at 13733. S75 matched at 2734, left PDCH at 2746 and
confirmed RACH at 2772. RR accepted the requests after 70 and 100 ms
respectively. In each isolated run the MSC counter advanced from zero
to one. The paired full-rate test also rang S75 after a matched page
and the call cleared on both sides with cause 16. EL71 recorded three
bad FACCH results, so this run failed the strict voice criterion.

### 36. GPRS capability during two-phase access

The GMM attachment capability decoded as GPRS class 1 with extended
allocation and EGPRS disabled. The separate Packet Resource Request
builder marked its capability present but left it zeroed. The first
`osmocom.packet_access` run failed on the access technology. FW89 now
supplies the serving band, configured RF power class, A5/1 setting,
revision and GPRS class 1. The test decodes the resulting 23-byte
requests for P-GSM, E-GSM, DCS, PCS and GSM 850, checks the queued byte
count, and verifies omission without a selected cell. A trial re-encoding
both attach entries exceeded the packet block. See
[TS 44.060 §11.2.16](https://www.etsi.org/deliver/etsi_ts/144000_144099/144060/05.06.00_60/ts_144060v050600p.pdf).

S75 received a downlink mask of 0x3C while using TN4 in the failed A5/0
attempt on d6fc170. The original trace lacked PCU allocation logs.

#### Two-phase allocation verified

`gsmnet_access.py --no-build` forces single-block grants on the two
local PCUs. Each phone confirmed its Packet Resource Request on TN7.
The test matched the frame and slot to the PCU decoder, checked class
1 in the allocator and matched its single-slot mask to the following
handset assignment before the next RACH.

| Phone | Request frame | PCU | Granted uplink |
|---|---|---|---|
| EL71 | 5191 | 0 | TN2 (0x04) |
| S75 | 4576 | 1 | TN2 (0x04) |

This check ends at allocation. PDP activation has its own test.
A [repeat run](emu-gaps/2026-12-16-gsm-trx-clock-skew.md#two-phase-packet-run)
timed out before either PCU received the request. With the assignment
trace enabled, the next paired check passed. EL71 sent RACH at 3890,
decoded the assignment at 3933 and confirmed the resource request at
3965. The S75 sequence was 3297, 3327, 3371. Both requests matched
TN7 reservations and both PCUs granted class 1 on TN2.

#### Switching PACCH after the assignment

The paired two-phase PDP run confirmed TN7 requests at 2556 on EL71
and 3150 on S75 and both TN2 grants, then timed out before PDP
activation on EL71. PCU 1 scheduled the assignment acknowledgment
on TN7 at 3193 and timed out. The first S75 transfer reported two
uplink requests, one control transmission and one late request.
SieGSM ignored the TBF Starting Time and replaced the requested
uplink slot with the new slot. It now preserves the requested slot
and drains the poll before retiming the TPU. The host test
`platform.test_l1_pdch_switch` exercises the 3193 poll, verifies the
confirmation on TN7, checks TN2 activation, then cancels a pending
change on release.

With the slot fix, both PCUs received the TN7 control acknowledgement
(EL71 frame 2600, S75 frame 3193). The test now requires a matching
poll and reply on the original allocation before accepting the grant.
EL71 activated its PDP context. S75 missed the subsequent uplink
grants and received a second assignment at 6381 for frame 6391. Its
first late scheduling indication at 6400 could never use that block.
No request had gone out, so T3168 had never started.

The scheduler now releases an expired single-block allocation on a
later indication for the same slot. The queued LLC data triggers fresh
access once Layer 1 confirms CCCH readiness. The host tests
`osmocom.rlcmac_sba_late` and `osmocom.rlcmac_sba_exact` replay that
assignment. Only the missed block should trigger another RACH.

With SieGSM 4910ccd, both phones completed two-phase packet activation.
EL71 sent the request at 2561 and acknowledged at 2604. S75 sent at
2556 and acknowledged at 2600. Both PCUs granted TN2 and both tunnels
came up. The strict timing test failed on one S75 mid-frame deadline.

Another repeat delivered the CCCH assignment at frame 2556 for
EL71's single block at 2556 and at 3372 for S75's block at 3371.
Neither transfer requested uplink scheduling. No transmit indication
could release that wait. The assignment handler now releases the
expired reservation immediately. `osmocom.rlcmac_sba_same` and
`osmocom.rlcmac_sba_past` verify that no scheduling indication is
needed and that a fresh RACH waits for CCCH readiness.

The 051eea6 paired run passed the strict test. EL71 requested at 2556
and acknowledged at 2600. S75 requested at 3150 and acknowledged at
3193. The PCUs granted TN2, both PDP contexts activated and both
interfaces were running with zero late-frame, mid-frame or commit
counts. The first TN2 scheduling indications came 13 frames after
the dynamic starting times. Those grants remained usable.

A separate EL71 paging run on the same images exercised both late
CCCH cases. The phone released block 2556 received at 2556, sent
a new RACH at 2921, released block 2985 received at 3015 and obtained
a usable reservation at 3150 after a RACH at 3074. The phone then
activated its PDP context without a restart.

#### Dynamic allocation checks

The assignment now carries the allocated USF into the DSP before the
first uplink data record. See [EL71 packet channel timing](hw/gsm-l1-dsp.md#pdch-assignment-and-usf-changes-on-el71).
The 6341458 two-phase run matched each RACH reference to its immediate
assignment. Both phones transmitted a TN7 request at 3150 and accepted
TN2. EL71 acknowledged at 3237 and S75 at 3280. Each PCU missed the
first two data opportunities and decoded the next one at 3280 and
3323 respectively. S75 activated its PDP context. EL71 logged two
channel establishment failures and an attach rejection with cause 20.
The allocation check alone cannot establish PDP connectivity.

With 135946b the driver retains a staged data record until the DSP
selects it. Withdrawal or replacement of the allocation discards pending
data while preserving scheduled control replies. In the one-phase run
all 39 EL71 and 68 S75 data blocks decoded at the PCUs matched the
assigned USF in the preceding downlink. Only S75 reached PDP acceptance.
Both two-phase repeats had base station clock failures and no dynamic
data candidates. See [the DSP trace](hw/gsm-l1-dsp.md).

The next two-phase run (5dc4daa, `mmfull-packet`) reached TN2 on
both phones. EL71 acknowledged at 3505 and activated 172.16.32.2/30
with no late frame, midpoint or commit. S75 acknowledged at 3011.
The first reported tick was 3033 for a start at 3020. S75 selected
seven data blocks from 250 candidates before release. A subsequent
assignment at 6336 failed to establish the channel. GMM logged four
T3310 timeouts before reporting cause 20 locally. The run had clock
shutdowns, but their contribution to the initial losses is unknown.

With 5d38792 the paired `gsmnet_access.py --no-build --packet`
run passed on both phones. EL71 and S75 sent TN7 requests at 6006
and 7024, acknowledged their TN2 grants at 6049 and 7067, and activated
172.16.32.3/30 and 172.16.32.2/30 respectively. Both reported zero
late frames, midpoints and commits. This run did not exercise recovery
from a T3310 timeout.

#### One-phase assignment

With SieGSM 9f89c8f and PCU debug logging, S75 RACH frame 3482 matched
PCU 1 on ARFCN 517. The PCU logged one-phase packet access, an unknown
class (0/0), Rx=4 and Tx=4. Its installed VTY reference
(`osmo-pcu --vty-ref-mode expert --vty-ref-xml`) gives class 12 as
the default when unknown. Algorithm B assigned a single uplink slot
on TN4 (mask 0x10). S75 confirmed uplink frame 3570 and PCU 1 received
the same block on TN4 with zero reported bit errors.

The PCU then received downlink class 0/0 and allocated four downlink
slots (0x3C, TN2–5) including TN4. That explains how this mask arises
without a Packet Resource Request. The driver selects TN4 because it
belongs to both masks. EL71 logged this pair of masks on the phone.
The S75 trace establishes the network allocation, without confirming
that S75 decoded this particular downlink assignment. Both phones
subsequently logged attach failure.

SieGSM 01e419c fixes a GMM length error in Attach and Routing Area
Update. The encoder took the payload pointer before reserving the
length, overwriting the first octet with 10. The final octet came
from outside the vector. The original Python check tested the vector
alone. The new `osmocom.gmm_capability` test uses the patched GMM
encoder on a partially filled message. It failed before the fix and
passes with the length and value appended together.

OsmoPCU 1.5.3 `decode_gsm_ra_cap` decoded the shifted example
`d3022840407c5cc80000` as one entry without a multislot class.
It decoded `14d3022840407c5cc800` as two entries with GPRS class 1.
The initial one-phase request precedes this information. The later
BSSGP downlink class was 1/0 on both PCUs in a paired report run
with the corrected images. Both phones registered, attached to GPRS
and received PDP Context Accept. Both selected TN4. The PCU retained
[an earlier four-slot reservation](emu-gaps/2026-12-16-pcu-one-phase-reservation.md).

`gsmnet_access.py --no-build --one-phase` checks the class against
each IMSI, matches the two masks with the handset and checks its
selected slot, warning on an excessive grant. Add `--packet` to
require a running tunnel with an address and check TPU timing.
The paired one-phase run passed on both boards with EL71 at
172.16.32.3/30 and S75 at 172.16.32.2/30. All three late counters
were zero on both phones.

## When memory runs out

The stack shares the firmware's heap. When an app takes all of it, the stack's allocations fail
during whatever it is doing, often a GPRS attach. Two failure modes are bad. Osmocom asserts on
many failed allocations (`OSMO_ASSERT`, then `osmo_panic`); the port ends only the stack's thread
then ("telephony: the app exited"), and telephony stays down until a restart. Other allocations
were used unchecked, and a NULL dereference in the stack's thread is a data abort that stops the
firmware. Both were seen in the emulator: an abort in `gprs_llc_prim_alloc` during an attach, and
one in a LAPDm resend (`lapd_send_resend`) during a location update's release.

There are about 500 such sites across libosmocore, LAPDm, layer23 and libosmo-gprs, so they are
not all patched. The stack gets its own allocator instead
(`third_party/siegsm/third_party/osmocom/port/osmo_mem.c`). Talloc's `malloc`, `realloc` and
`free` are its functions (`port/talloc/replace.h`), and every msgb and talloc object of the stack
goes through it:

- The heap is tried first. If it fails, a request of up to 5 KiB (`OSMO_MEM_SMALL`) is served
  from a reserve that telephony takes at its start (`STACK_RESERVE`, 48 KiB,
  services/telephony/src/telephony.c). A 4 KiB LLC frame, every msgb, FSM, timer and LAPDm
  buffer fits under the cap. When the reserve is used up, the request fails.
- A request above the cap fails at once. These are an RLC/MAC TBF's block store (14 KB) and the
  decoded downlink control block (124 KB). Their callers are patched to refuse the TBF or drop
  the block (`rlcmac-alloc-fail.patch`). The LLC and SNDCP primitive and frame allocators return
  NULL, and a frame that has no memory is dropped (`llc-alloc-fail.patch`,
  `sndcp-alloc-fail.patch`, `modem-tun-alloc.patch`). A dropped frame is a frame the radio
  lost: GMM's and SM's timers repeat the procedure.
- While memory is short, new load is shed so that the reserve goes to the procedures already
  running. Packets from the TUN are dropped. The queue towards the TUN is capped at 8 packets.
  Once three quarters of the reserve is used and the heap has no 5 KiB block, layer 1's data
  indications are dropped before they are copied (`l1ctl_inproc.c`, the report's `shed=`).
- The stack reports each episode once on the console:
  - "telephony: memory short, on the reserve (...)";
  - "telephony: memory short, N refused (...)", for the first refusal;
  - "telephony: memory back (reserve peak ...)", once the heap has failed nothing for 10 s.

  `fw89 telephony report` prints the counters: "telephony: memory reserve= used= peak=
  served= refused= episodes= short=".

The decision is the reserve, not a patch at every `OSMO_ASSERT` site. Patching every site would
touch hundreds of upstream lines in four projects, and none of them could be tested one by one.
The reserve turns a failure into a delay for everything small. The patches cover the few large
requests that the reserve cannot serve, and the reported abort site. A reserve can still be used
up, for example by a long exhaustion with heavy downlink traffic. Then a small request fails as
it did before. The shedding is meant to keep that from happening.

In the emulator, `fw89 heap leave 0` takes the whole heap during the attach, and the stack
lives on the reserve. Its peak is about 15 KiB, mostly an LLC frame and the attach's timers and
FSMs. The attach fails while the heap is empty: the UL TBF is refused, T3310 runs out and GMM
reports the attach as failed. The modem app then retries it. After `fw89 heap release`, the
attach succeeds and a page loads over GPRS (`test/emu/telephony_oom.py`, check.sh
`telephony-oom`).
The host tests run each patched function without memory (`test/host/osmocom/test_gprs_alloc_fail.c`)
and the allocator alone (`test_osmo_mem.c`).

## Emergency dialling

The dialler selects Layer23 emergency setup for exact 112 and 911,
up to five three-byte EF-ECC records (DF GSM, 6FB7) and the two
two-byte records in device block 0x4A. Each BCD number must match in
full. Empty entries, partial records, nondecimal digits and digits after
padding are ignored. The device records come from a read-only version-zero
block and survive SIM removal. Layer23 clears the SIM list on removal,
failure or subscriber teardown, and drops a queued request if its
classification changed before dispatch. Call status keeps the original
digits. A camped but unregistered phone may submit these requests.
When activation received no ATR, the service permits only the device
records and the eight EL71 defaults (000, 08, 110, 112, 118, 119, 911
and 999). This requires an idle NO IMSI state, a selected cell with
SI3 in C7 and no valid card, stale IMSI or pending PIN. A missing ATR
can also indicate a supply failure. Radio off, searching and PIN entry
remain blocked. The [EL71 classification](hw/gsm-call.md#emergency-number-recognition)
does not consult a separate network list. The [setup trace](hw/gsm-call.md#emergency-setup-without-a-subscriber)
and host tests cover the software gates with a mock MNCC handler.
No emergency call was placed.

## Broadcast overlap and skip checks

The loaded test (`gsmnet_cbch.py --no-build --sdcch8 1 --loaded`)
requires a protected paging read, a matched page and grant, MSC
acceptance, RR release and a new serial and body after release. With
a0c6d75, EL71 protected FN 5055 on TN1, answered the page at 13776
and read serial 16418. S75 protected 6942, answered the page at 18372
and read 16417. On TN2 and TN3 EL71 passed. S75 answered both pages,
then searched for a neighbour on 512 and monitored every overlapping
paging opportunity without resuming full broadcast reception.

The search cleared the driver's schedule. Layer 23 could cache an
update issued before the driver had returned to the serving cell on
517. SieGSM 7437bec refreshes the mask on synchronization confirmation
and retains the last cell for revocation. 7a62b8b also withholds the
mask while synchronization is pending. The idle selection test covers
the failed search and return with combined and noncombined CCCH.

With 6341458 both phones passed the loaded TN2 and TN3 tests. S75
received the new serial 16418 after grants at 21630 and 20253
respectively. Its failed neighbour searches preceded these pages.
In a separate TN3 repeat the test withheld the new bulletin until
after RR release and a failed search on 512 at FN 30301. S75 read
clean blocks at 31016, 31067, 31118 and 31169 and returned the new
serial and text. The equivalent TN2 repeat stopped before paging.
EL71 saw only empty headers and both BTSs restarted with clock errors.

A further TN2 repeat on 135946b passed on both phones. S75 protected
FN 6942, received its grant at 17499, released and failed the neighbour
search on 512 at 18314. Only then did the test send the new bulletin.
The phone decoded 19592, 19643, 19694 and 19745 and returned serial
16418 with the new text. The extra order check used a temporary
version of the loaded test that waited for the failed search after
RR release before changing the bulletin on S75.

`gsmnet_cbch.py --no-build --sdcch8 --unreserved` sets zero reserved
blocks and a nine-multiframe paging period on both cells. It checks
the active BSC configuration and the recorded CBCH frame numbers,
including failed decodes, for overlap with either possible page.

With SieGSM 4910ccd, both phones passed this TN1 test on 2026-12-16.
EL71 received serial 16402 at frames 13064/13115/13166/13217 and S75
received 16401 at 13880/13931/13982/14033. All eight CRCs were clean.
Neither handset logged a CBCH block in a protected paging multiframe.

On 051eea6, the same unreserved check passed on TN2. EL71 received
16402 and S75 received 16401. On TN3 EL71 received 16402. S75 logged
four clean blocks starting at 15920 and ending at 16073, then a search
at 16123 before the next mailbox read. The old sync handler cleared
the latest bulletin even on a failed search.

The [stock delivery path](hw/gsm-l1.md#broadcast-payload-lifetime-on-el71)
copies the payload out of the receive buffer. For the SieGSM read API,
a search now discards unfinished blocks and pages while preserving
the latest complete message. A change in the SI3 cell identity or
location area, invalid or changed SI4 channel, new subscription list
or radio shutdown clears the message. With c8846fa the unreserved
TN3 test passed on both phones, EL71 receiving 16402 and S75 16401.

SieGSM 5d38792 checks for a same-band neighbour carrier on combined
cells before GSM322 leaves the serving cell. While the request waits,
RR still owns the serving SI and can accept a page. After receiving the
CCCH block at T3=16, L1 can begin the check at T3=20–22 if no access,
channel change or scheduled TN0 CBCH block needs the interval.
[EL71 idle synchronisation](hw/gsm-l1.md#idle-synchronisation-between-scheduled-jobs-on-el71)
leaves more than 17 free frames and checks up to 12 FCCH windows.

The queue expires after one 408-frame broadcast cycle. A missed command
deadline or an interruption reports carrier −1 and leaves the neighbour
eligible for measurement. Carrier 0 counts as a miss. Two misses put the
neighbour back on GSM322's 30-second retry timer without resetting the
serving lock or CBCH assembly. Carrier 1 requests full FCCH, SCH and
BCCH validation. Cross-band searches and non-combined cells retain the
regular search path. Receiving all nine CCCH blocks leaves no such gap
on a non-combined cell.

Host tests `platform.test_l1_scan` and `osmocom.cs_leave_idle` cover
the command, window limit, queue expiry, retries and serving state.
[Paired downlink routing](emu-gaps/2026-12-16-gsm-neighbour-downlink.md#idle-search-during-a-one-shot-broadcast)
allows a missing carrier to be tested. Successful neighbour acquisition
and restoration of serving timing still need both signals.

With 5d38792 both phones passed the multipage and loaded TN2 tests.
EL71 reported absent carriers at 4726 and 4777 during the multipage
run. S75 reported misses at 4573 and 4624, rejected the unwanted
header at 7784, skipped 8192 and received both pages from 8600.
These misses preceded the one-shot pages. The earlier overlap remains
unconfirmed. The [TN3 repeat](emu-gaps/2026-12-16-gsm-neighbour-downlink.md#host-sctp-requirement)
on this revision stopped before registration.

`gsmnet_cbch.py --no-build --multipage` sends two one-shot pages on
an unsubscribed topic, then two subscribed pages. The first rejected
header must be followed by a 408-frame page with no receive attempts
and two complete four-block sequences beginning 816 and 1224 frames
after that header. Both subscribed texts must match.

In the first paired run EL71 rejected the first header at 5744, skipped
6152 and read complete pages at 6560 and 6968. S75 saw the header at
8600, skipped 9008 and logged only the last block of the 9416 page at
9569. Its following page at 9824 was complete. This does not establish
why the first three blocks were missing.

The paired repeat on 051eea6 passed on both boards. EL71 rejected
5336, skipped 5744 and decoded full pages starting at 6152 and 6560.
S75 rejected 7784, skipped 8192 and decoded full pages at 8600 and
9008. Each handset returned both subscribed texts in order.

## Cell broadcast on SDCCH/8

SI4 may select a fixed serving carrier on subchannel 2, TN1–3.
The [stock timing](hw/gsm-l1.md#cbch-slot-correction-on-el71)
shifts the frame for the four bursts, then restores TN0. The
scheduler protects [normal and extended paging](hw/gsm-l1.md#paging-overlap-with-cbch-on-el71)
when SI3 does not reserve the first CCCH block. Layer23 sends the period
and a mask of protected multiframes for the selected cell. No subscriber
identity crosses this interface. An unknown group, inconsistent SI3,
GMM procedure, READY timer, pending circuit page or packet transfer
keeps the unreserved block for CCCH. Both configurations yield to an
access burst, the five-second grant wait, reset and dedicated service.
`gsmnet_cbch.py --no-build --sdcch8` uses the default TN1 network.
An explicit slot, e.g. `--sdcch8 3`, moves CBCH on both cells. The test identifies each
serving cell from successful synchronization.
[Early completion](hw/gsm-l1.md#cbch-early-completion-on-el71) frees
the remaining receive windows in the same 408-frame period on either
layout. A missing, invalid, duplicate, empty or filtered block ends
assembly. The scheduler checks both the channel and the period so a
delayed request cannot extend the skip window. A valid filtered or
duplicate header skips the declared remaining pages, up to 14 more.
The [EL71 schedule path](hw/gsm-l1.md#whole-page-skips-and-schedule-messages-on-el71)
ignores sequence 8 and resumes at the next bulletin. Corrupt headers
cannot request a whole-page skip. Host tests exercise both
layouts and the transition to the next period.
The four blocks must start at FN 8, 59, 110 and 161 modulo 408.
The host checks cover the selector, reservation and conflict cases.
The paired TN1 test passed after registration on 2026-12-16. EL71
decoded serial 16401 at frames 4904/4955/5006/5057 and S75 decoded
16402 at 5720/5771/5822/5873. All eight blocks passed CRC and both
messages matched their cell's text.

On TN2, EL71 received serial 16402 and S75 received 16401 after
registration. Both matched the text of the serving cell.

On TN3 the phones attached in reverse order. EL71 received 16402 at
4904/4955/5006/5057. S75 discarded the failed final block at 5465,
then decoded all four blocks for 16401 at 5720/5771/5822/5873.
EL71 also received null blocks at 1640 and 2048 with no intervening
tail blocks.

## Cell broadcast on the combined channel

On the local network, `gsmnet_cbch.py --no-build` moves CBCH to TN0
on each combined CCCH/SDCCH4 cell and subscribes both phones to topic
50. It sends synthetic GSM-7 pages via the local BSC and checks each
serial number, page index, complete text and four clean CRCs separated
by 51 frames. EL71 received serial 16401 and S75 received 16402. The
first radio run verified the timing from the saved logs. Both phones
acknowledged unsubscribe. See [EL71 decoder and delivery](hw/gsm-l1.md#cbch-decoder-and-delivery-on-el71).
This covers the fixed serving carrier on TN0. The ordinary local cell
uses SDCCH/8 on TN1, which overlaps an existing receive window.

## Messages

The [SMS store](sms-dat.md) supports GSM-7 and UCS-2, multipart send
and receive, named senders, partial failures and reboot recovery (18).
The user confirms the segment count. Each requested delivery report
has a separate entry. Sent records the service centre acknowledgement.
See [Messages](ui/README.md#messages) for the controls.

### Copy to SIM

On EL71 and S75, `test/emu/sim_sms_test.py --copy` used a disposable
virtual SIM and a failed outgoing SMS from the built-in cell. Cancel
left the destination empty. Confirmation skipped occupied slot 1,
wrote slot 2 and read it back. All other SIM records and the original
phone message, including error 21, stayed unchanged. This checks storage
independently of network delivery. Host tests cover a full SIM, canceled
updates and mismatched readback. See [Copy to SIM](sms-dat.md#copy-to-sim).

With SieGSM `9f89c8f`, run `test/emu/sim_sms_test.py --multipart` with
`--board el71 --no-build` and repeat with `--board s75`. Both phones
copied a 161-character GSM-7 text into free slots 2 and 5. The 16-bit
concatenation reference leaves 152 characters in the first part.
Cancel left both slots empty. After confirmation the test read both
parts, the joined SIM text and the unchanged phone original. All
other card records matched the fixture. Host cases cover insufficient
space, a slot becoming occupied before either update, a second readback
mismatch and reverse arrival order in the phone mailbox.

### Multipart SIM messages with siegsm fd525e4

EL71 and S75 read a disposable virtual SIM with the second part in
slot 2 and the first in slot 4. Both displayed one unread `Привет` at
slot 4 followed by the separate text in slot 20. The test checked the
end of the list, the empty phone mailbox and all unchanged card records.
Host tests also cover duplicates, different service centres, a changed
record count and an interrupted scan. See [SIM messages](sms-dat.md#sim-messages).

### SIM messages with siegsm 8d352e9

On EL71 and S75 the virtual card test read an empty slot and showed
unread Cyrillic text in slot 2 and a read message in slot 20. Reopening
slot 2 preserved its unread flag. The handset mailbox stayed empty and
all card records matched the initial fixture. The keypad walk opened
Messages, advanced to the last text and returned to the mailbox. See
[SIM messages](sms-dat.md#sim-messages) for reproduction and limits.

### Paging and access while subscribed to CBCH

Run `third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 1 --loaded`
on the isolated two-cell test network. Repeat with 2 and 3. The
`gsmnet-cbch-loaded-tn1`, `gsmnet-cbch-loaded-tn2` and
`gsmnet-cbch-loaded-tn3` cases in `scripts/check.sh` run separately.

Each phone reads an initial broadcast with no reserved AGCH blocks and
a nine-multiframe paging period. While the subscription remains active,
the MSC pages that subscriber. The check requires a CCCH page in its
normal or extended position, a paging RACH and an Immediate Assignment
matching the access value and reduced request frame number. SAPI 0 must
establish and release and the MSC must count one accepted paging response.
After release the BSC changes the serial and text. Four clean blocks
and the new mailbox contents must follow.

The debug trace also has to show a successful CCCH block-zero read in
a protected multiframe that overlaps a possible CBCH receive window.
Any CBCH attempt in a protected multiframe fails the test, including
failed decodes. Synthetic tests cover these checks. The loaded runs
require fresh debug images and a separate live result.

### Paired SMS acknowledgement checks

The disposable network retains delivered messages with
`database delete-delivered 0` in the MSC's `smsc` section. The paired
SMS test records the latest database ID before each submission. It
requires one new original row per part for the exact sender and recipient,
each with a `sent` timestamp. Earlier rows and report rows cannot satisfy
this check. For delivery reports it uses the same acknowledged row's
TP-MR and checks TP-SRR. The handset contents, reboot and MSC counter
checks still apply. The test reads only the local `build/gsmnet/sms.db`.

Synthetic host fixtures cover stale rows, wrong peers, a missing second
acknowledgement, report rows and duplicate submissions. Earlier live
results below predate this check. The counter alone can advance during
a failed delivery.

### Alphanumeric SMS sender on EL71 and S75

With siegsm 1541f1e the local MSC accepted SMPP submissions with source
TON 5. Both phones stored the unread message from `FWTEST` with UCS-2
text `Привет`. Booting each saved flash without a SIM returned the same
sender and text. The test checks reception and persistence. The MSC
delivery counter advanced for both submissions, but the [queue still
reported failures](emu-gaps/2026-12-16-gsm-trx-clock-skew.md#named-sender-run).

### Optional SMS delivery reports with siegsm 66a103f

Both debug images built. Four SMS host suites passed, including request
flags, reference wrap, report decoding and mailbox recovery. The live
`gsmnet_sms.py --no-build --report` run confirmed TP-SRR and TP-MR 1 at
the MSC and exact text on S75. No return report was generated before
timeout. Live receipt and reboot verification remain open. See the
[network trace](emu-gaps/2026-12-16-gsm-trx-clock-skew.md#delivery-report-run).

## Network results

### Checks with siegsm 356ef45

Both debug images built. The linked EL71 and S75 binaries contain the
packet capability, page receiver and RR handoff. All 34 selected host
checks passed, including `audiod.unit`, both `ui.calls` profiles, the
real RLC/MAC decoder and the patched MNCC state machine. The last bare
run on d6fc170 passed 32/32 on each board. Display tests passed on S68,
EL71 and S75. The subsequent two-phase change affects the upper stack.

* A5/0 FR with `--dtmf reject` sustained 1144 active frames. The local
  MSC rejected both STARTs. Both calls cleared with cause 16. EL71
  reported six bad FACCH decodes from FN 6074 to 6108 between responses
  at 6056 and 6182. S75 reported zero. The zero-error assertion failed.
* A5/1 with `--packet --calls --codecs efr,fr` activated IPv4 on both
  phones with zero late frame, INT1 and commit counters. EFR mode 33
  lasted 728 active frames and cleared normally. S75 reported one bad
  FACCH at FN 10203 with 69 errors. EL71 reported zero. The reverse
  call did not run after the assertion failed.
* Both runs closed handset audio without the earlier output error.
  Zeroing the tone generator had armed a fade with sample rate zero.
  The output thread now resets it using the normal initializer. The
  idle release test failed before the change and passed afterwards.
* On d6fc170, A5/0 setup ended with cause 27 before ringing. No log
  confirmed a targeted PACCH handoff. Multipart submission received
  both acknowledgements, but S75 again showed three copies of the first
  segment. The complete receive, reverse and persistence checks remain open.

These results supersede earlier trials. Neither the Ghidra
evidence nor the emulator runs establish physical RF or microphone behavior.

### Live checks before the packet-page handoff (siegsm 15cbe5d)

| Scenario | Result |
|---|---|
| GSM off/on | MSC confirmed detach and both phones registered again. |
| A5/1 packet service | Both phones received IPv4 addresses in the FR and EFR runs. All four reports showed zero late frame, INT1 and commit counters. An earlier EFR attempt recorded one late INT1. The timing report now includes the first delayed counter and target if this happens again. |
| A5/1 FR | Both directions sustained 728 frames. The first passed, the reverse call cleared with cause 16 and S75 reported two bad FACCH blocks. |
| A5/1 EFR | Mode 33 and 728 frames, normal clear, three bad FACCH blocks on S75. The strict test stopped before the reverse call. |
| A5/0 pair | EL71 received cause 27 before S75 rang. See gap 35. |
| Single SMS | Incoming GSM-7 arrived, then additional deliveries displaced the Cyrillic reply during the sender check. |
| Multipart SMS | Previously the second segment reached MM during release and was rejected. After the wait, EL71 received both acknowledgements. S75 received repeated copies of segment one. The reverse and reboot steps did not run. |

See [TRX clock skew and redelivery](emu-gaps/2026-12-16-gsm-trx-clock-skew.md).
A clock restart at startup does not explain all later FACCH errors. Keep
the zero-error and exact mailbox checks. No physical handset was tested.

### Receive-only registration

On S68 a missing transmit calibration leaves location updating disabled.
The stack tried to forbid the home PLMN, which the SIM layer refuses,
then re-entered idle selection. That chose the same update repeatedly
until the stack overflowed. With SieGSM e19b66e a local restriction
clears the pending update, retry and periodic flags, stops T3212 and
enters limited service directly. It leaves both home and visited PLMNs
out of the forbidden list. This is a local policy. The [EL71 network
reject path](hw/sim.md#rejecting-registration-on-the-home-plmn)
also ends the attempt independently of a SIM write.

The real MM handler hit the host test's transition limit before the fix.
`osmocom.mm_disabled` now requires one transition, an inactive T3212
and no queued registration failure or forbidden list mutation. On S68
the phone reached the 30-second report, remained camped and passed
the PIN check. The driver still refused a separate packet RACH request
even though its accepted RACH counter stayed at zero.

SieGSM cc997cb guards automatic packet attachment at the shared
SIM and radio callback when location updating or transmission is
disabled. The receive-only test now fails even on a refused RACH.
With 5dc4daa all three `telephony.py --no-build` board runs passed,
including PIN unlock and the About screen. S68 stayed camped without
a packet request and received 1304 downlink bursts with zero uplink.
On the built-in cell EL71 and S75 registered, activated their PDP
contexts and fetched the test page over GPRS before and after a
call attempt. This does not exercise a traffic channel.

### SIM network lists

The [EL71 SIM trace](hw/sim.md#preferred-and-forbidden-networks)
establishes the order of the user and operator access-technology lists
before the legacy selector. FW89 decodes the SIM's BCD records, skips
empty slots and accepts GSM or unspecified technology. The previous
layer23 readers encoded their empty destination into the SIM reply
buffer. A present list with no eligible entries suppresses the legacy
fallback. Network ranking and forbidden checks match two-digit MNCs
against the first two digits, with an implied third zero for MCC 310–316.
The home network is derived from the IMSI.

The forbidden list excludes the home network, moves a repeated entry
to the end and keeps twelve entries in memory. SIM updates right-align
the four most recent records in EF-FPLMN. `osmocom.sim_plmn` drives the
patched SIM callbacks and captures the bytes queued to the transport.
It covers sparse records, eligibility, fallback, home removal, eviction,
deletion and reloading. `osmocom.registration` checks the roaming
indicator. The host checks do not measure physical SIM persistence.

### Idle cell reselection

The [stock calculation](hw/gsm-l1.md#idle-neighbour-ranking-on-el71)
uses positive C1, signed C2 offsets and a 620-second age limit. The
six strongest monitored neighbours each have an age and a winning
streak. Leaving the set resets both. A fresh measurement set counts
once even when system information triggers a second evaluation. The
required streak is the larger of four and 25 divided by the paging
period, rounded down. Normal service uses the serving cell's hysteresis
across location areas. The low-priority fallback no longer overrides
a normal candidate. The `osmocom.cs_leave_idle` host test covers C1 zero,
C2 penalty expiry, age, streaks, hysteresis and competing priorities.
The [emulator limitation](emu-gaps/2026-12-16-gsm-neighbour-downlink.md)
prevents measuring the timing with two simultaneous downlinks.

### In-call signalling and playback

The isolated `gsmnet_services.py` test uses OsmoMSC's external MNCC v8
socket. EL71 and S75 run the regular debug images. The controller can
route one full-rate call between the two test subscribers, mute held
speech and encode the test tones into the far leg with host libgsm.
The [stock events](hw/gsm-call.md) distinguish start from completion.
The playback assertion requires both dual-frequency pairs in the
receiving phone's WAV capture, in order.

On 2026-12-16 each caller held and resumed the call, received START
and STOP acknowledgements for both digits and stayed connected for
another 728 GSM frames. Both handsets cleared with cause 16. Each
direction ran separately with `--no-build --trace-meas`.

| Caller | Additional flags | Relay frames / muted / tones | Receiver WAV | Bad FACCH on EL71 / S75 |
|---|---|---|---|---|
| EL71 | none | 929 / 97 / 32 | S75 received 1 then 2 | 3 / 6 |
| S75 | `--first s75 --a5 1` | 956 / 100 / 32 | EL71 received 1 then 2 | 0 / 3 |

The first row uses an offline recheck of the saved WAV. The original
amplitude threshold missed both quiet tones. The detector now checks
both frequencies against competing rows and columns over consecutive
windows. Neither caller recording nor the earlier direct-media control
recordings matched. Both runs still failed the clean FACCH requirement
of the [paired call check](research/gsm-gap-list.md#network-regressions).

### Call waiting

The phone tracks a foreground call and a second call identified by its
own MNCC reference. An additional offer is accepted for alerting only
when the first call is active or held and the second slot is free.
A third offer receives busy. The displayed number is the waiting
caller's during the offer and the active party's after connection.
The audio route stays open while an active call has a waiting peer.

Answer requests HOLD and waits for HOLD CONFIRM before answering.
A rejected hold or a withdrawn offer cancels that pending action.
Swap holds the current leg before retrieving the second. Disconnect
or release of either leg keeps the survivor and its caller ID. The
request queue invalidates stale keys on a change of call identity.

`osmocom.call_control` exercises confirmation, rejection, cancellation,
the third-call limit, swap and separate releases. `ui.calls` exercises
the keys on both screen sizes. The local controller offers a second
signalling-only call from 1002 to the connected receiver with
`gsmnet_services.py --no-build --waiting`.

On 2026-12-16 with `--first s75 --a5 1 --trace-meas`, EL71 declined
1002 and returned to 1001. On the next offer it held 1001, answered
1002, ended that leg and retrieved 1001. Both phones stayed connected
for another 728 GSM frames and cleared with cause 16. S75 reported
13 bad FACCH blocks, stopping the test before the reverse direction.

In the b02ddf1 run with `--first el71`, S75 rejected 1002 and
returned to the original call, then showed the second offer.
BTS 0 reported a stale clock at 6917 and S75 failed the next SACCH
at 6980. The test did not observe the second answer. A separate
conference run verified S75 could answer and hold the first call.

### Joining calls

For one active and one held participant, `fw89_telephony_join` invokes
GSM 04.80 BuildMPTY over the active call's FACILITY. The [EL71 call
trace](hw/gsm-call.md#conference-request-lifecycle) distinguishes
request start from completion. FW89 checks the call reference and
invoke ID. A matching success brings the held participant into the
conference. A return error, reject or local 30-second timeout leaves
the calls separate. The timeout is a FW89 choice. End requests normal
clearing on both conference legs. A peer disconnect leaves the other
party active.

Host tests cover the encoded request, unrelated and stale results,
rejection, timeout, success and both disconnect requests. The UI tests
cover Centre to join and End to release. The paired `gsmnet_services.py --conference` controller
answers the specific BuildMPTY invocation with its invoke ID and mixes
a third local participant's two tones into both FR paths. The test
checks both handset recordings, removes the guest and requires the
original call to continue. On 2026-12-16 EL71 accepted 1002 while
1001 was held and reached conference after the matching result.
Both BTS processes restarted and the original leg dropped. Neither
recording confirmed both tones. Host tests validate the mixed payloads
independently.

With b02ddf1 and `--first el71 --conference --trace-meas`, S75
answered 1002 while talking to 1000 and entered conference. Both
recordings contained both tones during 728 frames of active speech.
After the guest left, S75 returned to 1000 for another 728 frames.
Both handsets cleared with cause 16. The strict call check still
failed with nine bad FACCH results on EL71 and four on S75.

### Registration during a call

When mobility management leaves idle for a call, layer23 saves the last
idle substate. The phone continues to report registration for an active
connection and while setting up an additional one if the previous service
was normal, the SIM is updated and its registered location is valid.
It uses that location's network identity even if cell selection clears
its current cell. Limited service, PIN and SIM checks still apply.
This lets the SMS service request a second MM connection during speech.

After the initial report, L1 signals each complete TCH measurement
period to layer23 at the RXQUAL boundary, every 104 frames (480 ms).
This leaves eleven frames before the next SACCH write. The event carries
the channel number so RR can discard it after release or a channel change.
RR refreshes the measurements on its own thread and restarts the existing
one-second timer as a fallback. SDCCH keeps its timer. See
[gsm-l1-dsp.md](hw/gsm-l1-dsp.md) facts 36 and 57.

SACCH keeps a second block when layer23 supplies SAPI 3 signalling
behind a queued measurement report. A newer report replaces an unsent
one. Signalling may displace a queued report. Neither operation changes
a block already written to the DSP. Before a TCH/F block enters the
DSP, the driver writes the applied power level and timing advance to
its [two-byte header](hw/gsm-call.md#traffic-channel-sacch-header-and-sapi-3).
The host test exercises both writes 104 frames apart with different
levels and timing values.
The [two-cell test](emu-gaps/2026-12-16-gsm-trx-clock-skew.md#in-call-sms)
reached that request. Delivery remains unverified.

## How the checks are run

Build both debug images and prepare Osmocom with `scripts/setup-gsmnet.sh`.
Run these commands from the repository root with the donor paths set for your machine.

```sh
export FW89_FULLFLASH_EL71="/path/to/EL71v45.bin" FW89_FULLFLASH_S75="/path/to/S75v40lg1.bin"
python3 third_party/siegsm/test/emu/gsmnet_call.py --board el71 --no-build    # A5/0, one cell
python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 --unreserved
python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --multipage
python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8
python3 third_party/siegsm/test/emu/gsmnet_reassign.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas --hr-subslot 1
python3 third_party/siegsm/test/emu/gsmnet_access.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build               # A5/1, two cells
python3 third_party/siegsm/test/emu/gsmnet_services.py --no-build           # local MNCC v8, GSM FR
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --dtmf reject   # A5/0, two cells
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --in-call --trace-meas
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --named
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --multipart
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --report
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build --packet --calls --codecs efr,fr
python3 third_party/siegsm/test/emu/gsmnet_detach.py --no-build
```

Each script starts the network itself and must run alone (the network's ports are fixed).


## Stock coverage audit (2026-12-15)

The comparison used EL71v45 in Ghidra and the idle, TCH, PDCH and A5/1
traces described in [the emulator study](research/emulator-gsm.md).
The upper-layer comparison used observed calls and signalling. See
[the EL71 review](research/el71-research-review.md) for the earlier
assessment. The implementation sections above include later corrections.

| Area | Evidence and limits |
|---|---|
| Access | The built-in cell and Osmocom exercised BCCH and CCCH scheduling, paging, RACH, Immediate Assignment, SDCCH/4 and LAPDm. SDCCH/8 has host coverage. |
| Cell selection | Osmocom Layer 23 handles C1/C2, HCS, PLMN selection and forbidden lists. The paired test camps one phone on each cell. |
| Subscriber | The virtual SIM exercised ATR, PPS, software T=0, CHV, file access and authentication. The cipher test checks the key request, location update and TMSI. |
| Cipher modes | Stock advertises A5/1. The DSP supports A5/2 and A5/3. Layer 23 does not request A5/2. The A5/3 path sends eight key words. See [radio capabilities](hw/radio-capabilities.md). |
| Calibration | In addition to the radio blocks above, FW89 reads temperature and battery block 67. The stock loads blocks 64, 307, 5006 and 5436 without an established purpose in this audit. Engineering mode defaults were outside the comparison. |

## Earlier test evidence

These results describe the revisions tested. Use the [network results](#network-results)
for the latest outcomes and the [gap list](research/gsm-gap-list.md)
for outstanding checks.

### Verification on 2026-12-16 with siegsm e8aa4d7

Both debug image profiles built. All 22 selected host tests passed (GSM network,
RF, L1, telephony and Osmocom). The bare L1 tests passed 32/32 per board during
the carrier work. Final emulator runs used separate EL71 and S75 instances.

| Check | Result |
|---|---|
| `gsmnet_cipher.py --no-build --packet --calls` | A5/1 registration, GPRS attach and two active IPv4 interfaces. FR calls in both directions held 728 frames and released normally. |
| Same with `--codecs efr,fr` | Mode 33 on both phones in both directions. One reverse call released normally but failed the check with 16 failed FACCH decodes on EL71. The last valid FACCH was UA at frame 14788. An independent repeat passed with zero failed FACCH decodes. Keep gap 1 open for intermittency. |
| `gsmnet_sms.py --no-build` | GSM-7 and UCS-2 delivered and retained after reboot. |
| `power_menu_test.py --no-build --board el71` | GSM off stopped L1, persisted across restart and allowed GSM on again. |
| `fw89 radio` on the FR pair | No late frame or INT1 callbacks. Late window commits numbered 363 on EL71 and 364 on S75. These baseline counts predate the INT1 change below. |

Packet checks verify dynamic allocation and interface state. They do not
establish end-to-end IP throughput, GEA encryption or multislot operation.
The phones used one carrier per cell. Hardware RF levels, timing advance,
AFC tracking and speech quality remain unverified.

### Timing trials

* Gap 9. The 9850-tick packet callback left 49 ticks before the deadline.
  With the 8960-tick callback (siegsm d28b9f8), both phones reported zero
  late frames, INT1 callbacks and window commits after a PDP activation and
  EFR call. The packet test now checks all three counters after activation.
* Gap 5. Rechecked A0A6BC22 and A0A6BFF4 in Ghidra (DSP fact 54).
  A trial applying the bounded correction passed 32 bare L1 checks on each
  board. The first call cleared normally in all three paired tests but
  EL71/S75 reported 7/3 bad FACCH decodes on A5/0 FR, 0/5 on A5/1 FR
  and 1/0 on A5/1 EFR. This trial was withdrawn. The later fix in `774048e`
  is covered under [radio and calibration](#radio-and-calibration).

### Earlier checks with siegsm e6d5dbd

Both debug profiles built. All 24 selected host tests passed and the
standalone L1 test passed 32/32 on each board. The network checks below
used fixed SCH timing, one carrier per cell and separate test databases.
The hopping test covers 1,048,576 vectors against libosmocore
([TS 45.002 §6.2.3](https://www.etsi.org/deliver/etsi_ts/145000_145099/145002/17.00.00_60/ts_145002v170000p.pdf)).
Live hopping and timed reassignment still need a suitable network.

| Scenario | Observation |
|---|---|
| A5/1 packet, FR and EFR runs | Both phones authenticated sufficiently to activate IPv4. All four post-activation timing reports showed 0 late frames, 0 late INT1 and 0 late commits. The full call scenarios failed before the final authentication-log checks. |
| A5/0 FR | The first call lasted 1144 frames and cleared normally. EL71 recorded 3 failed FACCH decodes. The earlier fr-clean control images recorded 4 with the same test. A repeat with current images ended with cause 27 before S75 rang. |
| A5/1 FR | The call lasted 728 frames and cleared normally. EL71 recorded 6 failed FACCH decodes. |
| A5/1 EFR | Mode 33 on both phones. The downlink failed to sustain the call during repeated BTS restarts. |
| SMS | Both texts arrived, but redelivery displaced the outgoing message in the reboot check. A second run failed establishing RR for the S75 submission (cause 47, SMS error 21). Keep the end-to-end case open alongside gap 34. |

See [TRX clock skew](emu-gaps/2026-12-16-gsm-trx-clock-skew.md) for
a reproduction. The failed FACCH counts on the control and current images
leave the cause open. Do not use the older passes below as acceptance of
this revision.

### Initial ciphering investigation

The baseline was main `08c9ef8c` on 2026-12-15. This trace predates the
T1 and SDCCH release corrections.

**What the DSP trace showed on the unmodified image** (`--trace-io DSP --trace-log DSP`, the one
CIPH_KEY of a location update):

```
WRITE[2] F600107A: 0006   command 6 (CIPH_KEY)
WRITE[2] F600107C: 0003   SWITCH 3
WRITE[2] F600107E: 0021   CIPH: 0x21 is the channel number of SDCCH/4 sub 0
WRITE[2] F6001080..1090: 0000 × 9   the key: empty
```

Two faults, both fixed:

1. `src/l1.c` read `L1CTL_CRYPTO_REQ` from the start of the message; layer23 puts a
   `l1ctl_info_ul` (4 bytes) in front of it (`l1ctl_tx_crypto_req()`), as it does for the data,
   release, parameter and RACH requests. The algorithm was the channel number and the key empty.
2. `l1_dsp.c` sent CIPH = algorithm + 1 in CIPH_KEY and in every CCH_RX/CCH_TX/TCH_26; A5/1
   went out as 2. The stock EL71 on the same network sends CIPH **1** for A5/1 and keeps 0xFFFF
   in every channel command (hw/gsm-l1-dsp.md fact 44, from its trace and Ghidra A0A74EAC).

After the T1 fix and withdrawal of the initial SCH timing trial, the
2026-12-15 rerun recorded these results. The GPRS failure in the
reverse call was investigated separately under gap 33.

| Check | Result |
|---|---|
| `gsmnet_pair.py` (A5/0) | **PASS**: both calls dialled, answered, active 1144 frames each, cleared both ways (so the earlier FAIL was either the move or the BTS restart: one run each, not isolated) |
| `gsmnet_call.py` (A5/0) | PASS |
| `gsmnet_sms.py` (A5/0) | PASS |
| `gsmnet_cipher.py --no-build --calls` (A5/1) | both phones registered; call 1, el71 → s75: active 728 frames on both, ciphered FACCH 10/10 and SACCH 8/18 on the caller, none bad, cleared (cause 16) on both; call 2, s75 → el71: active on both, SACCH good for 2400 frames (11 s), then on the callee `GMM_MS: GPRS attach procedure failure (T3310 timeout attempts=4)` and `GMMREG-ATTACH.confirm: Attach rejected, cause=20 (MAC failure)`, and the call ended (MM cause 47) before End: **FAIL**. New gap 33 |

### Neighbour search and immediate assignment

Worktree `FW89-wt/sms`, branch `gsm-sms-fix`, main 4283f3d6. On merged main `gsmnet_sms.py`
(A5/0) failed in a verification run twice, although it had passed on `gsm-coverage`.

The failure had the same signature each time. The first text arrives and the
second (s75 → el71) is sent, `telephony: rach fn 9398` (9400, 9454 in other runs), no
`RR_EST_CNF`, five seconds later `RR_REL_IND ... Aborting connection with cause 47` and
`sms: id=2 state=3 error=21`. The network did answer: the BSC's log ends with
`lchan(0-0-0-CCCH_SDCCH4-0){WAIT_RLL_RTP_ESTABLISH}: (type=SDCCH) lchan allocation failed ...
Timeout (rll_ready=no)` (present in each failing run's `bsc.log`, in none of the passing ones).
A run with RR and the cell selection at info (a temporary change of the telephony app's `-d`
mask and a temporary trace in `src/l1.c`, both removed again) shows the mechanism, with the
S75 camped on ARFCN 517:

```
DCS INFO Sync to ARFCN=512(DCS) rxlev=<=-110 (No sysinfo yet, ccch mode NONE)   fn 9207: neighbour
fw89 sms send 1000
DRR INFO (ms 1) Message 'RR_EST_REQ' received in state idle (sapi 0)
DCS INFO Event 'EVENT_LEAVE_IDLE' for Cell selection in state 'C3 camped normally'
DCS INFO new state 'C3 camped normally' -> 'connected mode 1'
DCS INFO Going to camping (normal) ARFCN 517(DCS).
DCS INFO Sync to ARFCN=517(DCS), but there is a sync already pending
DRR INFO new state idle -> connection pending
DCS INFO Channel sync error, try again                                  fn 9238: the neighbour's result
DCS INFO Sync to ARFCN=517(DCS) rxlev=-67 (Sysinfo, ccch mode COMB)     ... retried on the serving cell
DCS INFO Channel synched. (ARFCN=517(DCS), snr=0, BSIC=0)
telephony: rach fn 9454
telephony: cell fn 9492 i crc 0 2d 06 3f 03 20 02 05 f8                  IMMEDIATE ASSIGNMENT, our RA
DRR INFO IMMEDIATE ASSIGNMENT ignored, we are have not proper selected the serving cell.
DRR INFO timer T3126 has fired
```

So the RACH is on the right frame and the burst is good (the BTS decoded RA 0xf8 and assigned a
channel); A5/0 is not involved; the failure is that the assignment is discarded. The layer 1
keeps the RACH request queued while it searches the neighbour and sends it when back on the
serving cell (`l1_sched.c` `GSM_L1_RACH_REQ`, camp mode only), which is why the RACH appears
hundreds of frames after `sms send` in the failing runs and at once in the passing ones.

| Images | Conditions | `gsmnet_sms.py` |
|---|---|---|
| main's (`17e0f4d2`, debug) | alone on the host | PASS 9 of 9 (one more with 24 busy processes: PASS) |
| main's | emulators and network pinned to six CPUs (`taskset -c 0-5`) | PASS 2, FAIL 1 |
| main with the trace | pinned, six busy processes | FAIL 2 of 2 |
| the fix | pinned, six busy processes | PASS 6 of 6 |

Command of the last row: `LOAD=6 EL71=<fixed el71 flash> S75=<fixed s75 flash> taskset -c 0-5`
over `gsmnet_sms.py --el71 ... --s75 ...` (a loop script outside the tree). The verification run
that failed 2 of 2 was `scripts/check.sh`'s `--alone` row on a host with other builds.

With the fixed images, once each, in the worktree: `gsmnet_call.py` PASS, `gsmnet_pair.py` PASS,
`gsmnet_cipher.py` PASS (A5/1); the host tests `osmocom.*` pass (7), among them the new one.
Not run: `gsm-l1/run.py` (the worktree has no bare build; the patch is layer23's and does not
touch layer 1), `gsmnet_release.py`, a second run of the three.

The same repair now covers limited service (siegsm 2709a7c).
`osmocom.cs_leave_idle` covers both selection states and both sync outcomes.
The same host test now passes a Paging Request 1 through the RR decoder
after the third of four neighbour measurements, in normal and limited
service. A matching TMSI moves RR to connection pending. The fourth
sample leaves the search on the serving cell and sync completes there.
An unrelated TMSI allows the same fourth sample to trigger the neighbour
search. This checks the L1 request queue without changing radio timing.
