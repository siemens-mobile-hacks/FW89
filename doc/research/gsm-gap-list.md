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
| 35 | [Circuit paging during packet transfer](../gsm.md#35-circuit-paging-while-a-packet-channel-is-active) | Capture a live PACCH page addressed to the phone and its RR response. Check whether a long TBF can outlast the page. |
| 36 | [Two-phase access](../gsm.md#36-gprs-capability-during-two-phase-access) | Correlate the Packet Resource Request with the PCU allocation. Establish why the S75 saw mask 0x3C while using TN4. |

## Implementation and protocol coverage

| ID | Remaining work | Evidence needed |
|---|---|---|
| 7 | Dedicated neighbour measurements | Schedule fresh SI5 measurements without overlapping SDCCH transmit bursts. Verify BSIC and quality reports during a call. See [DSP fact 29](../hw/gsm-l1-dsp.md). |
| 17 | Handover and live reassignment | Exercise an in-call timeslot change, release and return to camp. Verify inter-cell handover separately. |
| 18 | SMS coverage | Verify a live alphanumeric sender. Add multipart grouping and write support for [SIM records](../sms-dat.md#sim-messages). |
| 28 | Half-rate speech | Confirm the CHT 9 candidate with a stock trace showing both subchannels, then exercise TCH/H. See [DSP fact 59](../hw/gsm-l1-dsp.md). |
| 30 | Band fallback | Confirm the stock defaults outside EL71 when EELITE 299 is absent and compare the advertised classmark with the scan map. |
| 31 | In-call services | Verify successful DTMF playback and live hold/resume. Cover in-call SMS, call waiting and multiparty calls. |
| 32 | Cell broadcast | Schedule CBCH reception, assemble pages and apply subscriptions. See [stock dispatch](../hw/gsm-l1.md#cell-broadcast-on-el71). |
| 34 | Incoming access during neighbour search | Exercise a mobile-terminated request immediately before the search starts. |

The [stock audit](../gsm.md#stock-coverage-audit-2026-12-15) also left
cell reselection, PLMN and forbidden-list handling, and emergency dialler
behaviour unreviewed against stock. A5/3, packet encryption and sustained
IP throughput lack end-to-end verification.

## Emulator and hardware limits

| ID | Remaining work | Constraint |
|---|---|---|
| 3 | Verify hopping, off-BCCH assignment and timed frequency changes over the air | Each local cell has one TRX. |
| 4, 26 | Implement the per-frame AFC loop and measure residual offset and correction | [AFC has no effect in the emulator](../emu-gaps/2026-12-06-afc-no-effect.md). |
| 10 | Verify shutdown of the separate VRF rail | [EL71 RF shutdown](../hw/gsm-l1-rf.md#rf-shutdown-on-el71) needs physical measurement. |
| 11, 25 | Calibrate serving and neighbour RXLEV in camp | Fixed-gain measurements require a known RF input. |
| 12, 13 | Measure actual RF output during power orders and verify nonzero timing advance | The emulator provides no propagation delay. |
| 14 | Validate CS-2 through CS-4 on air and implement multislot ramps and EDGE | [EGPRS uplink is silent](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md). |
| 15 | Verify speech through the microphone and earpiece | [Microphone input is silent](../emu-gaps/2026-12-06-microphone-input-silent.md). |
| 16 | Establish a working AMR reference before enabling AMR calls | [Stock also loses the radio link](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md). |
| 19 | Check unciphered S75 measurement reports on hardware | [Stock reports are invalid in the emulator](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md). |
| 29 | Verify detach from the physical power button | Requires a handset. |
