# GSM gap list for FW89 (2026-12-16)

Current work is on branch `gsm-closure` in `FW89-wt/gsm-closure`. The tables
track gaps identified in [emulator-gsm.md](emulator-gsm.md), the
[EL71 review](el71-research-review.md) and subsequent tests. Historical
results retain their original revisions. Paths under the radio stack are
relative to `third_party/siegsm`.

States: **fixed** (changed, with a test that fails without it), **partial**, **open**, **blocked**
(with what), **hardware only** (cannot be observed in the emulator: the model has no such effect).

## Current results on gsm-closure

### SIM messages with siegsm 8d352e9

On EL71 and S75 the virtual card test read an empty slot and showed
unread Cyrillic text in slot 2 and a read message in slot 20. Reopening
slot 2 preserved its unread flag. The handset mailbox stayed empty and
all card records matched the initial fixture. The keypad walk opened
Messages, advanced to the last text and returned to the mailbox. See
[SIM messages](../sms-dat.md#sim-messages) for reproduction and limits.

### Optional SMS delivery reports with siegsm 66a103f

Both debug images built. Four SMS host suites passed, including request
flags, reference wrap, report decoding and mailbox recovery. The live
`gsmnet_sms.py --no-build --report` run confirmed TP-SRR and TP-MR 1 at
the MSC and exact text on S75. No return report was generated before
timeout. Live receipt and reboot verification remain open. See the
[network trace](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md#delivery-report-run).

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

The linked results above supersede earlier trials. Neither the Ghidra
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

See [TRX clock skew and redelivery](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md).
A clock restart at startup does not explain all later FACCH errors. Keep
the zero-error and exact mailbox checks. No physical handset was tested.

## How the checks are run

From the repository root of the worktree, with the Osmocom network of `scripts/setup-gsmnet.sh`:

```sh
export FW89_FULLFLASH_EL71=<EL71v45 fullflash> FW89_FULLFLASH_S75=<S75v40lg1 fullflash>
python3 third_party/siegsm/test/emu/gsmnet_call.py --board el71 --no-build    # A5/0, one cell
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build               # A5/1, two cells
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --dtmf reject   # A5/0, two cells
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build --multipart
python3 third_party/siegsm/test/emu/gsmnet_detach.py --no-build
```

Each one starts the network itself and must run alone (the network's ports are fixed).

## Layer 1 and radio (what blocks service on a real network first)

| # | Gap | Where | Done means | State |
|---|---|---|---|---|
| 1 | A5/1 on SDCCH and TCH/F | l1_dsp.c and l1_tch.c | Both directions connect and clear without bad FACCH | Ciphered FR and EFR reach active. Intermittent FACCH errors remain, including on A5/0. See current results. |
| 2 | FR and EFR reach TCH_26 on assignment and mode changes. The mobile does not advertise AMR. | siegsm d9f0371 | `gsmnet_cipher.py --no-build --packet --calls --codecs efr,fr` negotiated mode 33 on both phones in both directions. Each call sustained 728 frames, ended with cause 16 and had zero reported bad blocks. Audio content remains unverified. | EFR fixed, AMR blocked by gap 16 |
| 3 | Fixed and hopping SDCCH, TCH/F and PDCH assignments, including timed dedicated frequency changes. Common channels stay on the BCCH. | siegsm 1b169db | test_hopping checks all 64 HSNs and allocation sizes 1–64 against libosmocore, plus reduced frame wrap and TSC changes. test_l1_pdch covers explicit ARFCN 0 and BCCH fallback. | Host verified. Multi-carrier operation still needs an air test because each local cell has one TRX. |
| 4 | AFC tracking after search | l1_afc.c | Measure residual carrier offset and correction on hardware | Start value calibrated. See 26 and [the emulator limit](../emu-gaps/2026-12-06-afc-no-effect.md). |
| 5 | Frame timing after SCH | l1_sync.c, DSP fact 54 | Apply equaliser position relative to the stock reference with negative wrap | Fixed in siegsm 774048e after the earlier trial below. Both bare L1 suites passed. |
| 6 | Any FCCH result with status 2 is accepted | `l1_sync.c:271` | \|freq\| > 359 is refused and the search retried (stock A0A6BC22) | see §Results |
| 7 | Neighbour BSIC and dedicated quality | l1_tch.c, mobile-rxqual.patch, mobile-leave-idle-neighbour.patch | Fresh SI5 neighbours with known BSIC and separate FULL and SUB values | FR/EFR use speech, FACCH and SACCH errors (DSP facts 55–58). RR ranks six permitted neighbours with recent system information. The full 64-entry request fits one queue message. Dedicated measurement windows remain open because the observed SDCCH schedule conflicts with transmit bursts (DSP fact 29). |
| 8 | RACH masked on non-combined cells and four slots omitted on combined cells | `l1_camp.c`, siegsm 7509344 | [TS 45.002 §7](https://www.etsi.org/deliver/etsi_ts/145000_145099/145002/17.00.00_60/ts_145002v170000p.pdf) RACH, SDCCH/4 and SACCH/C4 uplinks | **fixed**. All 51 frames on non-combined cells. Combined cells use 4–5, 14–36 and 45–46. The host test checks both layouts over 102 frames. EL71 and S75 passed gsm-l1. |
| 9 | Late frame, INT1 and window commit counters | `hal/src/tpu/tpu.c` | `fw89 radio` reported 0, 0 and 289 respectively during EL71 packet registration. See DSP fact 49 and test_l1_pdch | fixed |
| 10 | PM_RF2_EN remained high | `hal/src/rf/rf.c` | Lowered on L1 stop (including flight mode) and failed start, tested by test_rf_power on both boards. Stock SwitchToIdle drops the pin before baseband shutdown. Separate VRF rail shutdown remains unverified, see [RF shutdown](../hw/gsm-l1-rf.md#rf-shutdown-on-el71) | pin fixed |
| 11 | RXLEV has no calibration | `l1_sched.c:55-70` | Levels from the phone's calibration, or marked uncalibrated | partial: the AGC gain is calibrated (gsm-l1-rf.md fact 22), the level scale is not |
| 12 | MS power orders | l1_txpower.c, calibration fact 47 | Apply orders at reporting boundaries | EL71 received PCL 7 through 15 during SDCCH and reflected the levels in uplink headers. Host tests cover both SDCCH layouts and all eight full-rate slots. RF power needs hardware. |
| 13 | Timing advance other than 0, level steps | `l1_tch.c`, `l1_txpower.c` | – | hardware only (the emulator has no propagation delay: emu-gaps) |
| 14 | EDGE and multislot ramps (CS-2..4 record sizes fixed, see DSP facts 47–48) | `l1_pdch.c` | – | blocked in the emulator ([egprs-uplink-tbf-silent](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)) |

## Upper layers and calls

| # | Gap | Where | Done means | State |
|---|---|---|---|---|
| 15 | Speech: the emulator's microphone is silent, so no call carries sound | – | – | blocked in the emulator ([microphone-input-silent](../emu-gaps/2026-12-06-microphone-input-silent.md)); the physical microphone and earpiece need the owner |
| 16 | AMR calls drop in the emulator on the stock phones too | – | – | blocked in the emulator ([amr-call-radio-link-timeout](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)) |
| 17 | TCH reassignment used the requested slot when undoing the old offset. L1 now tracks the applied slot through release and cancels pending restarts on shutdown. | `l1_tch.c`, `test_l1_tch` | The host test failed before the fix on a move from TN2 to TN5. It now passes that move, same-slot restart, cancellation and immediate shutdown. | partial, live in-call reassignment untested |
| 18 | Point-to-point SMS | sms_dat.c, sms_book.c, l23_sms.c | GSM-7 and UCS-2 through both stores | Host tests cover multipart send and receive, named senders, partial failures and reboot. Consent bounds the segment count. Live results below. Optional status reports use separate mailbox entries per part. EF-SMS browsing is read-only. Card writes, SIM multipart grouping and live alphanumeric sender validation remain open. |
| 19 | The S75 sends invalid measurement reports on unciphered channels | – | – | blocked in the emulator ([s75-tch-measurements-invalid](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md)); FW89's reports are its own |

## New gaps found in the second pass (2026-12-15)

| # | Gap | Where | State |
|---|---|---|---|
| 20 | **MODU_INIT was one fixed table, the EL71's, on every phone.** The stock takes the I/Q offsets (a pair a band), the amplitudes and UNK8 from EELITE 65 and sends the cell's band's pair after a change of band (hw/gsm-l1-calibration.md facts 40–43). On an S75 FW89 would have transmitted with another phone's modulation | `platform/gsm-l1/l1_dsp.c` (`MODU_INIT[]`), `l1_sync.c` | **fixed**: `l1_modu_cal.[ch]`, the block read at the layer's start (layer 1 refuses to start without it, as the stock stops), the band's pair at every rearm; host test `test_l1_modu_<board>` (built block, and the phone's own with `FW89_FULLFLASH_<BOARD>`); `gsm-l1` passes on both boards |
| 21 | **The third frame word before every channel command was the constant 1.** The stock writes T1 there (hw/gsm-l1-dsp.md fact 45), and the DSP's cipher unit keys A5 with T1, T3 and T2 from the three words: every ciphered block was keyed for another frame. This was the cause of gap 1's "second ciphered block lost" | `l1_dsp.c` (`l1_dsp_frame()`) | **fixed**: T1 = FN div 1326 mod 2048; `gsmnet_cipher.py` registration passes and a ciphered call reaches active |
| 22 | **The bare (HAL test) images had carried no DSP stream since 43b5a721**: `os/bare/build.sh` never wrote `gen/fw89_dsp_stream.h`, so the `gsm-l1` and `gsm-sync` rows fail on main too ("the image carries no DSP stream") | `os/bare/build.sh` | **fixed**: `tools/dsp_bundle.py --board --out` from the bare build; `gsm-l1` passes |
| 23 | New L1 drivers were omitted from the NuttX source list | os/nuttx/arch/pmb887x/Make.defs | **Fixed**. Telephony profiles discover the same directory as gsm-l1/run.py. A missing staged gsm_l1.c fails the build. Checked with an additional scratch source and GSM on and off. |
| 24 | SDCCH release now sends BB_OFF once before common-channel reads (gsm-l1-dsp.md facts 44, 46). An inactive release sends nothing and TCH retains its IDLE sequence. | `l1_sched.c` (`GSM_L1_DM_REL_REQ`), siegsm 386b084 | **fixed**. EL71 and S75 passed all 32 gsm-l1 checks including fresh SI3, SI4 and paging after release. A5/1 GPRS attach remains a separate question (33). |
| 25 | Camp RXLEV | l1_camp.c and l1_agc.c | Stock scan conversion confirmed (RF fact 35). The fixed-gain camp monitor does not reproduce the scan response (RF fact 22). Camp readings remain marked uncalibrated pending RF measurement. |
| 26 | Closed-loop AFC | l1_afc.c | Calibration facts 44–46 correct the earlier attribution. DSP word 0x57A is a receiver reference. The AFC path runs through A0B2110A and the callback at A8F1D6D8. Loop response needs hardware verification. |
| 33 | **GPRS attachment on A5/1.** Retuning for neighbour search interrupted packet access, L1 truncated CS-2 uplinks and a slot change could leave TPU timing on the old slot. Also fixed GMM SIM response ownership and dynamic IPv4 allocation (a zeroed sockaddr had requested static 0.0.0.0). | `gsmnet_cipher.py` requires both attachments. With `--packet` on 2026-12-16 both received PDP Accept and active TUN addresses, 172.16.32.2 and .3. This checks A5/1 on the circuit side, not GEA encryption. A subsequent reverse call had a BTS radio link timeout (gap 1). | fixed for this network |
| 27 | `l1_dsp_mon_level()` returns the raw value for negative readings and `>> 2` otherwise; the stock's `l1mon_convert_result_batch` A0A74546 maps 0xFF80 to 0 and shifts non-negative values by 2, and leaves negatives as they are (so the two agree); noted because the comment in `l1_dsp.c` says "quarter dB" for both | `l1_dsp.c` (`l1_dsp_mon_level()`) | no change (agrees) |

## Follow-up on gsm-closure (2026-12-16)

* Gap 9. The 9850-tick packet callback left 49 ticks before the deadline.
  With the 8960-tick callback (siegsm d28b9f8), both phones reported zero
  late frames, INT1 callbacks and window commits after a PDP activation and
  EFR call. The packet test now checks all three counters after activation.
* Gap 5. Rechecked A0A6BC22 and A0A6BFF4 in Ghidra (DSP fact 54).
  A trial applying the bounded correction passed 32 bare L1 checks on each
  board. The first call cleared normally in all three paired tests but
  EL71/S75 reported 7/3 bad FACCH decodes on A5/0 FR, 0/5 on A5/1 FR
  and 1/0 on A5/1 EFR. The trial was withdrawn. These observations alone
  do not isolate a cause.
* Gap 30. The enabled ranges are documented in
  [the EL71 calibration notes](../hw/gsm-l1-calibration.md#enabled-monitor-bands-el71-ghidra).
  The host test checks all 64 low-bit combinations against Osmocom’s
  frequency map. All four donors lacked the optional block.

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

See [TRX clock skew](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md) for
a reproduction. The failed FACCH counts on the control and current images
leave the cause open. Do not use the older passes below as acceptance of
this revision.

## Verification on 2026-12-16 with siegsm e8aa4d7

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

## Additional receive path corrections (2026-12-16)

* The bridge maps failed CCH decodes to the layer 23 loss value 2 and excludes
  them from cached system information. Packet blocks with invalid CRC no longer
  supply payloads or uplink grants.
* FACCH availability is at word 0x141. The result and acknowledgement belong at
  0x143. The old driver wrote 3 over the availability flag and could forward
  invalid data. See DSP facts 51–52 and the recording memory test in test_l1_pdch.
* One concurrent build and FR run lost BTS1 to TRX clock skew during the second
  call. Run the network checks alone. The independent A5/1 FR and EFR runs
  both sustained and released calls in each direction.

## A gap found on merged main: the second SMS of gsmnet_sms.py (2026-12-16)

Worktree `FW89-wt/sms`, branch `gsm-sms-fix`, main 4283f3d6. On merged main `gsmnet_sms.py`
(A5/0) failed in a verification run twice, although it had passed on `gsm-coverage`.

| # | Gap | Where | Done means | State |
|---|---|---|---|---|
| 34 | **Leaving idle while a neighbour cell is searched.** The cell selection process searches a neighbour cell a moment after it has selected a cell. If RR's request for a connection (`EVENT_LEAVE_IDLE`: a mobile-originated SMS, a call) comes while that search is in flight, `gsm322_c_conn_mode_1()` puts `cs->arfcn` back on the serving cell but cannot sync (`gsm322_sync_to_cell()` returns: a sync is pending), and the neighbour's result is then handled as the serving cell's: a failed search is retried on the serving cell with `cs->neighbour` still set, a found one goes back to it the same way. Nothing clears `cs->neighbour` in connected mode, so `gsm48_rr_rx_imm_ass()` ("IMMEDIATE ASSIGNMENT ignored, we are have not proper selected the serving cell") throws away the network's answer to the RACH the layer 1 sent once back on the cell; T3126 fires and MM aborts with cause 47 (the SMS: state 3, error 21) | `third_party/siegsm/third_party/osmocom/patches/mobile-leave-idle-neighbour.patch` against `osmocom-bb/src/host/layer23/src/mobile/gsm322.c` 3604-3631 (`gsm322_c_conn_mode_1`), 2946-2955 (the retry), 3407-3412 of `gsm48_rr.c`; the lines are the fetched tree's | The neighbour is given up when idle is left during its search (marked not synced, `cs->neighbour` cleared), both results return the layer 1 to the serving cell, and the assignment is taken | **fixed**: host test `osmocom.cs_leave_idle` (`test/host/osmocom/test_cs_leave_idle.c`, fails on the first check without the patch); `gsmnet_sms.py` 6 of 6 under the load that failed before (table below) |

**Verified.** The failure on main's images, same signature each time: the first text arrives; the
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

**Not established.** Which commit made it likelier: the GSM pass (`311ca45`, `0287286`) and the
cell monitor (`dffea99`) were not compared by running, because siegsm `dffea99` does not build on
main (`os/nuttx/arch/pmb887x/Make.defs` lists `l1_modu_cal.c`, which `311ca45` added), and the
SRT, drivers and build-fix merges do not touch this code. The code that fails is layer23's,
unpatched by any of them; what a merge may have changed is only the timing (in the traced run the
search of the empty neighbour ARFCN ends 31 frames after it began). 1 of 3 against 9 of 9 says
the window is host-timing dependent; it does not say a merge opened it. The earlier "a phone that
accesses in that window gets no Immediate Assignment" of the network-flakiness paragraph above
may be this gap as well as a BTS restart; not re-examined.

The same repair now covers limited service (siegsm 2709a7c).
`osmocom.cs_leave_idle` covers both selection states and both sync outcomes.
A mobile-terminated request immediately before neighbour search remains
untested. The original search window is unchanged.

### 35. Circuit paging while a packet channel is active

In the EL71 to S75 attempt that ended with cause 27 before ringing, S75
ignored Packet Paging Requests on TS4 at frames 3965 and 4181. The earlier
log did not include their destination, so it cannot establish either was
for S75. [TS 44.060 §7](https://www.etsi.org/deliver/etsi_ts/144000_144099/144060/05.06.00_60/ts_144060v050600p.pdf#page=45)
allows circuit pages on PACCH during packet transfer.

The decoder now passes these messages to the mobile. Only a matching
circuit page is retained, for up to five seconds locally. On the first
serving block after packet release, an ordinary RR setup takes priority.
Otherwise the subscriber, location and serving cell are checked again
before RR starts the requested access. An ongoing TBF is allowed to
finish. A long transfer can still outlast the page. `osmocom.packet_page`
injects encoded control blocks with mixed page types and both identity
forms. A live test must observe a targeted PACCH page and its RR response.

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
attempt on d6fc170. That trace does not establish a two-phase request
preceded the assignment. The driver still operates one slot. Verify
the PCU allocation separately from the capability round trip.

## Stock coverage audit (2026-12-15)

What the stock EL71 does, whether FW89 does it, and how it is tested. "Stock" is EL71v45 in Ghidra
and in the emulator's traces (T-EL71-IDLE, T-EL71-TCH, T-EL71-PDCH, the A5/1 network trace); the
upper layers of the stock (its MM/CC/SS) were not re-read in this pass: their behaviour is taken
from doc/research/emulator-gsm.md §"What the stock phones do".

| Behaviour | Stock | FW89 | Tested against the real stack | Gap |
|---|---|---|---|---|
| Power scan over the bands, four passes with the gain moving | yes | yes (EELITE 55/56/58/285 for the gain and the level) | built-in cell (`gsm-l1`) | |
| FCCH search, SCH decode, frame alignment (the long frame after the SCH from the equaliser's position, \|freq\| ≤ 0x167) | yes | yes, both rules since this pass | built-in cell (`gsm-l1`, both boards); the refused FCCH result not triggerable | 6 fixed (code); 5 open (the move tried and withdrawn) |
| AFC start value from EEFULL 5439/5437 and EELITE 306 at the VCXO temperature; the per-frame loop | yes | the start value yes; the loop no | `afc` (stock against FW89, both boards); the loop hardware only | 4, 26 |
| BCCH and CCCH scheduling (CCH_RX per block, the command pattern) | yes | yes | built-in cell and Osmocom | |
| Paging, RACH (T3 mask), Immediate Assignment, SDCCH/4 and SDCCH/8, LAPDm | yes | yes (SDCCH/4 on the networks; SDCCH/8 written) | `gsmnet_call/sms/pair` | 8 |
| A5/1 ciphering on SDCCH and TCH (CIPH_KEY on pipe 2, CIPH 0xFFFF in the channel commands, the frame's T1 in word 4) | yes | yes since this pass | `gsmnet_cipher.py`: registration and a call to active | 1 (the call's end open) |
| A5/3 (eight key words) | the DSP supports it (CKEY4–7); the stock phones offer A5/1 only (hw/radio-capabilities.md, emulator-gsm.md §3) | the words are sent (`gsmnet_cipher.py --a5 3` exists) | not run in this pass | untested |
| A5/2 | DSP supports it | not asked for by layer23 | – | untested |
| TCH/F FR: TCH_26 with CHT 1, FACCH, SACCH, release (IDLE) | yes | yes | `gsmnet_call.py`, `gsmnet_pair.py` | |
| EFR, AMR (CHT 2, 3, 10; the AMR words 0x241, 0x196) | yes | FR and EFR | gsmnet-cipher, AMR blocked | 2 |
| Half rate | yes | no | – | new 28 |
| Timing advance and power orders | yes | programmed | EL71 SDCCH PCL changes, host timing coverage. Live TA was zero. | 12, 13 |
| TX power: level by band class, ramps from EELITE 1–7 and 15, AM loop EELITE 27, the channel correction | yes | yes (one timeslot, GMSK) | `tx-power` (stock against FW89) | |
| Modulator set-up from EELITE 65, per band | yes | yes since this pass | host test, `gsm-l1` | 20 fixed |
| Frequency hopping and assignments away from BCCH | yes | implemented | host vectors, air verification pending | 3 |
| Neighbour measurements: BSIC decode, SCH of neighbours, RXQUAL | yes | level only | – | 7 |
| Cell selection and reselection (C1/C2, HCS), PLMN selection, forbidden lists | yes | Osmocom layer23's (not read against the stock) | two cells (`gsmnet_pair.py` camps each) | not audited against the stock; 34 fixed |
| Location update, TMSI and IMSI detach | yes | implemented | gsmnet_detach on EL71 and S75 | 29 |
| Authentication (RUN GSM ALGORITHM, XOR and COMP128), ciphering key request | yes | yes (virtual SIM) | `gsmnet_cipher.py` | |
| Classmark (classmark change on the SACCH, band support) | yes | layer23 capabilities restricted by EELITE 299 (see gap 30) | – | new 30 (unchecked) |
| MO and MT calls, DTMF, in-call SMS, hold, multiparty | yes | MO/MT yes; DTMF not audited; in-call SMS and hold not done | `gsmnet_pair.py` | new 31 |
| Emergency calls | yes | the dialler's (not in this pass) | – | not audited |
| Handover | yes | not in layer 1 | – | 17 |
| Supplementary services (CLIP: the stock shows the caller's number) | yes | CLIP via the network's SETUP (seen in `gsmnet_pair.py`); call waiting, hold no | – | new 31 |
| GSM-7, UCS-2 and cell broadcast | yes | point-to-point SMS including concatenation | host tests and network observations above | 18, 32 |
| SIM: ATR, PPS, T=0, CHV, the EFs layer23 reads | yes | yes (software T=0, the virtual SIM) | `sim_menu_test`, telephony | 17 of gsm-l1-calibration (SIMDET) |
| GPRS: attach, PDP, CS-1 one timeslot | yes | yes | `telephony`, HTTP over GPRS | |
| GPRS: CS-2–4, multislot, EDGE | yes | no | – | 14 |
| RF calibrations from the EEPROM: AGC (55, 56, 58, 285), AFC (306, 5437, 5439), TX (1–7, 15, 27), modulator (65), temperature and battery (67) | yes | all read through `eelite_find()`/`eefull_read()` from the kept EELITE/EEFULL regions; blocks 64, 307, 308, 299, 143 and the AFC's per-channel table are not (the stock loads 64, 307, 5006, 5436 without a known use) | host tests with the phones' own flashes; `afc`, `tx-power` against the stock | the AFC loop (26) |
| Engineering/test modes (service mode's default tables) | yes | no | – | out of scope |

New rows above that are not in the tables before:

| # | Gap | State |
|---|---|---|
| 28 | Half-rate speech | DSP fact 59 narrows the candidate to CHT 9. Still need a stock two-subchannel trace and live TCH/H coverage. |
| 29 | IMSI detach | GSM off and user shutdown request detach before stopping L1. gsmnet_detach.py verified MSC detach and re-registration on both phones. The physical power button path needs hardware. |
| 30 | The L1CTL bridge now accepts E-GSM 975–1023 as the RF, power-ramp and gain code do. Mobile support no longer offers R-GSM, ER-GSM or half-rate speech, all absent in L1. | siegsm a27d493 applies EELITE 299 before operation and rebuilds the layer 23 scan map. EL71 defaults to 0x1B. Other boards retain previous capabilities when absent pending verification of their stock fallback. |
| 31 | In-call controls | DTMF, hold and resume reach MNCC, with host and UI tests. Both callers recovered from repeated START rejection on the local MSC. Successful tone playback, live hold, in-call SMS, waiting and multiparty remain unverified or unsupported. |
| 32 | Cell broadcast | [Stock dispatch](../hw/gsm-l1.md#cell-broadcast-on-el71) and SI4 parser identified. Scheduled reception, page assembly and subscriptions remain open. |

## What the documents claim that the code or the tests did not back up

- el71-research-review.md "Already right in FW89: GSM: … ciphering": ciphering was shown for the
  signalling channel only. The traffic channel was never ciphered (gap 1).
- telephony-plan.md G4 says ciphering on the traffic channel is "not done"; that was right, but no
  check.sh row ran a ciphered call, so a regression there would go unnoticed.

## Results (2026-12-15, worktree `FW89-wt/gsm-coverage`)

The following observations predate the frame-counter fix (gap 21) and the SDCCH
release fix (gap 24). For the later A5/1 results see the second pass below.

All runs were made on the Osmocom network of `scripts/setup-gsmnet.sh` (VM guest, Osmocom's
Ubuntu 26.04 packages, the patched osmo-sgsn), with the emulator binary the checkout
`/workspace/pmb887x-emu` resolved to at the time, EL71v45 and S75v40lg1 fullflashes, debug images.

**Baseline before the changes (main 08c9ef8c):**

| Check | Result |
|---|---|
| `gsmnet_cipher.py` (A5/1, two phones) | **FAIL**: neither phone registers. The authentication response goes out, then nothing: the network's Ciphering Mode Command is followed by silence until T3210. Same on three runs. |
| `gsmnet_pair.py` (A5/0) | not rerun on the unmodified image (time); its row in check.sh was green on the owner's last full run |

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

After the two fixes, with the test image rebuilt:

| Check | Result |
|---|---|
| `gsmnet_cipher.py` (A5/1): both phones authenticate, LU accepted on the ciphered SDCCH, TMSI, one key each | **PASS** (2 of 2 runs after the fix) |
| `gsmnet_pair.py` (A5/0): calls both ways | PASS once, FAIL twice, both times with the network's BTS shutting itself down during the run (supervisor.log: "bts0 exited with 0, restart 1/2"; the BTS: "PC clock skew too high: elapsed_us=348014, error_us=343399", "TRX clock skew too high"). First failure: the caller ends with RR cause 47 during the first call; second: the cell is lost while the number is typed, the dial is refused (-101, no network) |
| `gsmnet_call.py` (A5/0, one cell) | PASS: TCH/F assigned, established on FACCH, released |
| `gsmnet_sms.py` (A5/0) | PASS: GSM-7 and UCS-2 both ways, confirmed by the MSC |
| `gsmnet_sms.py --a5 1` | FAIL: CM Service accepted on the ciphered channel, then the SAPI 3 SABM is never acknowledged |

**Still open after the fixes (gap 1 is therefore "partial"):** on a ciphered channel the first
ciphered block each way is good (Ciphering Mode Complete, Location Updating Accept or CM Service
Accept), the next one is lost: the phone never gets the Channel Release after TMSI Reallocation
Complete (T3240 fires) nor the UA for SAPI 3; and after the channel the layer loses the cell
(signal 0, a new search). Two variants were tried and behave the same: the algorithm in every
channel command (CIPH = 1), and naming the command's own frame in words 2–3 instead of the block's
first frame (that one did not even register). The stock's words before each command on the
ciphered SDCCH are word 2 = FN mod 104, word 3 = T3, word 4 = 0x13; FW89 writes word 4 = 1. Not
tried: BB_OFF after the channel as the stock sends it (FW89 sends none on DM_REL_REQ); a CIPH_KEY
with CIPH 0 at release (the stock's `dsp_cipher_disable_and_set_key` A0A752C8); word 4 = 0x13;
network-side evidence (the BTS's LAPDm debug goes to its own log target and could not be switched
on through `gsmnet.py vty`, and there is no tshark on the host).

**Network flakiness seen in every long run:** osmo-bts logs "We were N FN faster/slower than TRX"
continuously, and at an emulator's start sometimes "TRX clock skew too high" or "PC clock skew
too high" (the host stalled for 343 ms in the quoted line) and shuts down; the supervisor
restarts it, and a phone that accesses in that window gets no Immediate Assignment for a minute
or more, or loses the cell it had (seen in four manual runs and two pair runs). The "cell lost
after the channel" of gap 1 was seen on an A5/0 network too, during such a restart, so it is not
ciphering's alone; the lost second ciphered block is, it came in every A5/1 run. Tests that start the emulators right after the network
(as the pair tests do) are less exposed. One Osmocom network per host; nothing else GSM may run.

### States

| # | State | Note |
|---|---|---|
| 1 | **partial** | Second pass: the frame words carried T1 = 1 instead of the frame's T1 (new gap 21, fixed): the second ciphered block is no longer lost. On A5/1 both phones register and a ciphered call reaches active, and one of two calls ran its full length with every ciphered block good (two `--calls` runs, §Results); a GPRS attach failure on that network ended the other (gap 33). The check.sh row (registration) passes in both runs |
| 2 | partial | EFR passes, see above. |
| 3 | partial | Fixed assignments supported, see above. |
| 4 | open | hardware only for the effect; the stock's per-frame loop traced to its addresses (hw/gsm-l1-calibration.md facts 44–46), not ported |
| 5 | open (tried, withdrawn) | The stock's rule was applied in this pass (10000 + 0x1ADB + position − 0x256 from word 103; host-tested) and `gsm-l1` passed on both boards, but with it `gsmnet_pair.py` (A5/0) failed once: seconds into an active call both phones read blocks the DSP flagged as FACCH with good CRCs and garbage in them, and the call dropped. The same image's `gsmnet_call.py` and `gsmnet_sms.py` passed. A BTS restart (TRX clock skew) also fell in that run, so the move is not proven to be the cause; it is withdrawn until the pair test passes with it (FW89's two cuts, L1_SCH_BOUNDARY and 16266, were placed without it). The rule and its addresses are kept (hw/gsm-l1-dsp.md fact 45; `l1_sync.c`) |
| 6 | **fixed** (code) | `l1_fcch_freq_ok()`: |freq| > 0x167 refuses the result and the search is made again; host test `test_l1_camp_tx`. Not triggerable in the emulator (the built-in cell's results are within ±15) |
| 7 | open | |
| 8 | **fixed** | See the layer 1 table above. |
| 9 | fixed | See the layer 1 table above. |
| 10 | pin fixed | See the layer 1 table above. |
| 11 | partial, narrower | The scan's levels are calibrated (`l1_agc_measured()`), the camp's are not: the serving cell's and the neighbours' RXLEV in camp come from `l1_rxlev_of()` on a monitor at a fixed gain (new gap 25) |
| 12 | blocked | emulator gap |
| 13 | hardware only | |
| 14 | blocked | emulator gap |
| 15 | blocked | emulator gap; hardware with the owner |
| 16 | blocked | emulator gap |
| 17 | partial | Host regression, see above. |
| 18 | open | |
| 19 | blocked | emulator gap (stock phones); FW89's own reports untested on hardware |
| 34 | **fixed** | Patch of layer23's cell selection and a host test; `gsmnet_sms.py` 6 of 6 under the load that failed before (§A gap found on merged main) |

## Results of the second pass (2026-12-15, worktree `FW89-wt/gsm-coverage`, main 1fb8c038 plus the changes above)

Images rebuilt with the changes above (`fw89.py build --board el71|s75 --debug`, main's `.venv`:
the worktree has none). The emulator is the default of `tools/emu/emu.py`, `/workspace/pmb887x-emu-bt`.
The host was busy (two other builds in other worktrees ran at the same time).

| Check | Result |
|---|---|
| host `test_l1_modu_el71`, `test_l1_modu_s75` (with EL71v45 and S75v40lg1: the phones' own EELITE 65) | PASS |
| host `test_l1_camp_tx` (new `check_sync_rules`: the FCCH limit; at this point also the frame after the SCH), `test_l1_afc_*`, `test_l1_agc_*` | PASS |
| `gsm-l1/run.py` el71, s75 | PASS on both (before the bare build's fix both failed on main's and this tree's images: no DSP stream). Run with the after-SCH move of gap 5 still in; rerun after its withdrawal below |
| `gsmnet_cipher.py --no-build --calls` (A5/1, two cells): both phones authenticated, LU accepted on the ciphered SDCCH, TMSI, **registered**; the call el71 → s75: TCH/F assigned, SABM/UA, I-frames, CONNECT, **active on both**; ciphered FACCH and SACCH blocks decoded with their CRC good on both phones (the caller's count at the end: facch 5/7, sacch 4/10, none bad) | then **FAIL**: 0.5 s after active the caller read two blocks the DSP flagged as FACCH with a good CRC (`5e d3 e2 31 5d 95`, `08 e7 43 62 c1 90` at fn 9631 and 9636), layer 23 released the RR connection (RR_REL_IND, MM cause 16), and the phone lost the cell (signal 0) after the channel. The callee was still on its channel with SACCH flowing 1.6 s later. The BSC logged two RLL REL_IND on each TCH/F (message type 0x0b). The second run (below) had no such blocks; candidates not isolated: a BTS restart (the supervisor's log has both BTS exiting at 21:19:15, around that run), the after-SCH move of gap 5 that was still in, the DSP's FACCH detection on a speech frame |

| `gsmnet_call.py` (A5/0, one cell), `gsmnet_sms.py` (A5/0) | PASS, PASS (GSM-7 and UCS-2 both ways) |
| `gsmnet_pair.py` (A5/0) | **FAIL**: el71 → s75 active on both for 1144 frames, then the same garbage-FACCH blocks on both phones (the caller at fn 6598, the callee at 6771; SACCH good up to then) and the call dropped (MM cause 47). The supervisor's log has bts0 and bts1 exiting at 21:33:59 and bts0 again at 21:34:14 ("TRX clock skew too high") inside this run (21:34:00–21:34:27). Because the same symptom came in the ciphered call, the after-SCH move of gap 5 was withdrawn and the tests run again (below) |

Not run in this pass: `tx-power`, `telephony`, `gsmnet_cipher.py --a5 3`.

### After the withdrawal (the images built again)

The same images as above less the after-SCH move (gap 5). The host still had other builds.

| Check | Result |
|---|---|
| `gsmnet_pair.py` (A5/0) | **PASS**: both calls dialled, answered, active 1144 frames each, cleared both ways (so the earlier FAIL was either the move or the BTS restart: one run each, not isolated) |
| `gsmnet_call.py` (A5/0) | PASS |
| `gsmnet_sms.py` (A5/0) | PASS |
| `gsmnet_cipher.py --no-build --calls` (A5/1) | both phones registered; call 1, el71 → s75: active 728 frames on both, ciphered FACCH 10/10 and SACCH 8/18 on the caller, none bad, cleared (cause 16) on both; call 2, s75 → el71: active on both, SACCH good for 2400 frames (11 s), then on the callee `GMM_MS: GPRS attach procedure failure (T3310 timeout attempts=4)` and `GMMREG-ATTACH.confirm: Attach rejected, cause=20 (MAC failure)`, and the call ended (MM cause 47) before End: **FAIL**. New gap 33 |
| `gsmnet_cipher.py` without `--calls` (the check.sh row) | not rerun on these images; its checks (authentication, LU accepted, TMSI, a key request) all passed inside the run above, twice |

| `gsm-sync/run.py` el71, s75 | PASS on both (15 tests each): the bare build's DSP stream again |
| `afc_test.py --no-build` el71, s75 | PASS on both: the AFC start value from the phone's EEFULL 5439/5437 and EELITE 306 at three VCXO temperatures equals the stock's (the emulator proof that layer 1 uses the EEPROM's calibration, not a constant) |

Gap 1 is therefore: **SDCCH and TCH ciphering work** (two runs: registration both times, a ciphered call to active both times, one of two calls its full length); what fails is the GPRS attach on that network and what follows it (gap 33); the garbage-FACCH blocks of the first run did not come back (they came in the A5/0 pair run of the same image too, with a BTS restart in the window).

### What a real network needs first

Updated: A5/1 ciphering now gets through registration and to an active call; what is left of it
is the call's end (above). Then the assignment's carrier and hopping (gap 3), the AFC loop (26),
the calibrated RXLEV of the camp (25), then timing and power orders (12, 13) on hardware.

#### The earlier list

A5/1 ciphering end to end (gap 1), then the traffic channel's ciphering, then the assignment's
carrier (gap 3: most networks put TCHs on carriers other than the BCCH's), then timing and
frequency tracking (gaps 4, 5, 12, 13) on hardware.
