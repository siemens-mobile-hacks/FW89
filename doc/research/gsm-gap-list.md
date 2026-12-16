# Open GSM gaps

Updated 2026-12-16. See [GSM implementation and verification](../gsm.md)
for completed work, [test commands](../gsm.md#how-the-checks-are-run)
and [network results](../gsm.md#network-results). IDs stay stable for
existing references. Related items share a row.

## Network regressions

Run each scenario alone. [TRX clock skew and SMS redelivery](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md)
complicate diagnosis. The logs do not establish a common cause.

| ID | Remaining check | Acceptance |
|---|---|---|
| 1 | Intermittent FACCH failures on A5/0 and A5/1 | Sustain and release calls in both directions with zero bad FACCH blocks. Repeat FR and EFR runs to check intermittency. |
| 18 | Single and multipart SMS redelivery | Confirm the complete GSM-7 and UCS-2 messages in both directions, correct mailbox ordering and persistence after reboot. Reproduce the missing acknowledgement and repeated first segment. |
| 18 | [Delivery report return path](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#delivery-report-run) | Observe the MSC mark the original sent and generate the report. Match TP-MR and TP-ST on the sender and retain both entries across reboot. |
| 35 | [Circuit paging during packet transfer](../gsm.md#35-circuit-paging-while-a-packet-channel-is-active) | Confirm the handset used the saved page for the [live RR response](../gsm.md#35-circuit-paging-while-a-packet-channel-is-active). Check whether a long TBF can outlast the page. |
| 36 | [Packet access reliability](../gsm.md#36-gprs-capability-during-two-phase-access) | Trace EL71 access attempts that never establish PDCH in the [two-phase repeat](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#two-phase-packet-run) and intermittent loss of initial TN2 data grants on S75. See the separate [one-phase PCU limitation](../emu-gaps/2026-12-16-pcu-one-phase-reservation.md). |

## Implementation and protocol coverage

| ID | Remaining work | Evidence needed |
|---|---|---|
| 17 | Live reassignment | Sustain both links through an in-call timeslot change on each phone, release and return to camp. |
| 28 | Half-rate speech | Sustain FW89 calls on each subchannel and verify release on both boards. See [DSP fact 59](../hw/gsm-l1-dsp.md). |
| 31 | In-call services | Verify [in-call SMS delivery](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#in-call-sms), [call waiting on S75](../gsm.md#call-waiting) and [conference on S75, mixed audio and guest release](../gsm.md#joining-calls). |
| 32 | Other cell broadcast layouts | Verify SDCCH/8 TN1–3 under paging and access load. Cover hopping and repeat unreserved TN3 on S75 after the mailbox lifetime fix. Investigate the intermittent [S75 loss on resumption](../gsm.md#broadcast-overlap-and-skip-checks). |

[Idle cell reselection](../gsm.md#idle-cell-reselection) needs live timing
with simultaneous signals. [SIM network lists](../gsm.md#sim-network-lists)
need a physical persistence check. [Emergency dialling](../gsm.md#emergency-dialling) still needs
proof of camp without a SIM, PIN-locked behaviour and isolated
signalling verification. A5/3, packet encryption and sustained
IP throughput lack end-to-end verification.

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
