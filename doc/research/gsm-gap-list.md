# Open GSM gaps

Updated 2026-12-16. See [GSM implementation and verification](../gsm.md)
for completed work, [test commands](../gsm.md#how-the-checks-are-run)
and [network results](../gsm.md#network-results). IDs stay stable for
existing references. Related items share a row.

## Where to resume

FW89 `961d9049` pins SieGSM `5d38792`, the revision used for the last paired runs.
See [the packet results](../gsm.md#dynamic-allocation-checks) and
[the broadcast traces](../gsm.md#broadcast-overlap-and-skip-checks)
for the baseline. The remaining work needs separate checks for network
availability, intermittent failures and hardware behaviour.

1. **Check SCTP before running paired tests.** The last host returned
   error 93. OsmoMSC and OsmoCBC exhausted their restarts even though
   the supervisor and BSC were running. Use the [socket check and log
   locations](../emu-gaps/2026-12-16-gsm-neighbour-downlink.md#host-sctp-requirement).
   The last TN3 run stopped before registration.
2. **Repeat the affected scenarios on an isolated network.** Follow the
   [build and network setup](../gsm.md#how-the-checks-are-run). Run each
   command separately from the FW89 root. The tests share fixed ports.
   Save `build/gsmnet/logs/` and the matching `build/run/<name>*/serial.log`
   before starting the next run.
3. **Correlate the phone and network frame numbers.** Check BTS clock
   shutdowns against the first missing block. A restart later in the
   trace cannot explain an earlier loss on its own.

| Gap | First rerun | What to capture |
|---|---|---|
| 32 | `python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 3 --loaded` | Both phones must protect paging, answer a matched page, release and read the new serial and body. |
| 32 | `python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --multipage` | Compare S75 idle neighbour search frames with the skipped period and both four-block pages. The last successful run had misses before the pages and left overlap untested. |
| 36 | `python3 third_party/siegsm/test/emu/gsmnet_access.py --no-build --packet` | Match RACH and assignment references, the TN7 request, TN2 acknowledgement and first decoded grants at the PCU. Check both PDP contexts and timing counters. Capture recovery if T3310 expires. |
| 31 | `python3 third_party/siegsm/test/emu/gsmnet_services.py --no-build --first el71 --waiting --trace-meas` | EL71 calls first so S75 receives the waiting call. Record the second offer, hold, answer, retrieval and final releases. |

## Network regressions

Run each scenario alone. [TRX clock skew and SMS redelivery](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md)
complicate diagnosis. The logs do not establish a common cause.

| ID | Remaining check | Acceptance |
|---|---|---|
| 1 | Intermittent FACCH failures on A5/0 and A5/1 | Sustain and release calls in both directions with zero bad FACCH blocks. Repeat FR and EFR runs to check intermittency. |
| 18 | Single and multipart SMS redelivery | Confirm the complete GSM-7 and UCS-2 messages in both directions, correct mailbox ordering and persistence after reboot. See the [per-segment MSC evidence](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#per-segment-acknowledgement-with-retained-msc-rows). |
| 18 | [Delivery report return path](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#delivery-report-run) | Observe the MSC mark the original sent and generate the report. Match TP-MR and TP-ST on the sender and retain both entries across reboot. |
| 36 | [Packet access reliability](../gsm.md#36-gprs-capability-during-two-phase-access) | Trace EL71 access attempts that never establish PDCH in the [two-phase repeat](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#two-phase-packet-run) and intermittent loss of initial TN2 data grants on S75. Verify [recovery from S75 T3310 timeouts](../gsm.md#dynamic-allocation-checks). See the separate [one-phase PCU limitation](../emu-gaps/2026-12-16-pcu-one-phase-reservation.md). |

## Implementation and protocol coverage

| ID | Remaining work | Evidence needed |
|---|---|---|
| 17 | Live reassignment | Sustain both links through an in-call timeslot change on each phone, release and return to camp. |
| 28 | Half-rate speech | Sustain FW89 calls on each subchannel and verify release on both boards. See [DSP fact 59](../hw/gsm-l1-dsp.md) and [active-call clock failures](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#half-rate-and-reassignment-under-clock-loss). |
| 31 | In-call services | Verify [in-call SMS delivery](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#in-call-sms) and the complete [reject, reoffer, answer and retrieve sequence on S75](../gsm.md#call-waiting). |
| 32 | Other cell broadcast layouts | Verify hopping. Confirm [S75 multipage reception during a neighbour search](../gsm.md#broadcast-overlap-and-skip-checks) and repeat loaded TN3 on the new scheduler with [host SCTP support](../emu-gaps/2026-12-16-gsm-neighbour-downlink.md#host-sctp-requirement). |

### Checks requiring additional evidence

| Area | Evidence still needed |
|---|---|
| [Idle cell reselection](../gsm.md#idle-cell-reselection) | With both signals at one receiver, verify carrier detection, SCH identity, BCCH validation, reselection timing and return to the serving cell after a failed attempt. Cross-band and non-combined searches still use the regular search path. |
| [SIM network lists](../gsm.md#sim-network-lists) | On a physical test SIM, verify that preferred and forbidden network records survive a power cycle and the home network remains excluded from the forbidden list. |
| [Emergency dialling](../gsm.md#emergency-dialling) | Establish actual camp without a SIM and determine stock PIN-locked behaviour. Verify signalling only in isolation. Current host coverage uses a mock handler. A missing ATR alone cannot establish SIM absence. |
| [Ciphering](../gsm.md#calls-and-ciphering) | Verify A5/3 and packet encryption separately with a compatible test network. Record the negotiated algorithm and successful traffic in each direction. |
| [Packet throughput](../gsm.md#packet-service) | Measure sustained IP transfer in both directions, including duration, bytes transferred and interruptions. PDP activation alone leaves this open. |

## Emulator and hardware limits

| ID | Remaining work | Constraint |
|---|---|---|
| 3 | Verify hopping, off-BCCH assignment and timed frequency changes over the air | Each local cell has one TRX. |
| 4, 26 | Implement the per-frame AFC loop and measure residual offset and correction | [AFC has no effect in the emulator](../emu-gaps/2026-12-06-afc-no-effect.md). |
| 7, 17 | Decode fresh neighbour BSIC and quality during a call, verify inter-cell handover | [One downlink per receiver](../emu-gaps/2026-12-16-gsm-neighbour-downlink.md). Confirm the [SI5 schedule](../hw/gsm-l1.md#dedicated-monitor-timing-on-el71) with two signals at one receiver and check for lost SDCCH uplink bursts. |
| 10 | Verify shutdown of the separate VRF rail | [EL71 RF shutdown](../hw/gsm-l1-rf.md#rf-shutdown-on-el71) needs physical measurement. |
| 11, 25 | Calibrate serving and neighbour RXLEV in camp | Fixed-gain measurements require a known RF input. |
| 12, 13 | Measure actual RF output during power orders and verify nonzero timing advance | The emulator provides no propagation delay. |
| 14 | Validate CS-2 through CS-4 on air and implement multislot ramps and EDGE | [EGPRS uplink is silent](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md). |
| 15 | Verify speech through the microphone and earpiece | [Microphone input is silent](../emu-gaps/2026-12-06-microphone-input-silent.md). |
| 16 | Establish a working AMR reference before enabling AMR calls | [Stock also loses the radio link](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md). |
| 19 | Check unciphered S75 measurement reports on hardware | [Stock reports are invalid in the emulator](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md). |
| 29 | Verify detach from the physical power button | Requires a handset. |
