# GSM gap list for FW89 (2026-12-15)

Every GSM behaviour that [emulator-gsm.md](emulator-gsm.md), [el71-research-review.md](el71-research-review.md)
and the documents they lead to (telephony-plan.md, hw/gsm-l1*.md, emu-gaps/) say is unimplemented,
wrong, untested or divergent from the stock firmware, with where it is in the code (lines of
`third_party/siegsm` at ae37c8b unless a path says otherwise), what "done" means, and its state
after this pass. Work was done in the worktree `FW89-wt/gsm-coverage`, branch `gsm-coverage`.

States: **fixed** (changed, with a test that fails without it), **partial**, **open**, **blocked**
(with what), **hardware only** (cannot be observed in the emulator: the model has no such effect).

## How the checks are run

From the repository root of the worktree, with the Osmocom network of `scripts/setup-gsmnet.sh`:

```sh
export FW89_FULLFLASH_EL71=<EL71v45 fullflash> FW89_FULLFLASH_S75=<S75v40lg1 fullflash>
python3 third_party/siegsm/test/emu/gsmnet_call.py --board el71 --no-build    # A5/0, one cell
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build               # A5/1, two cells
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build                 # A5/0, two cells
python3 third_party/siegsm/test/emu/gsmnet_sms.py --no-build
```

Each one starts the network itself and must run alone (the network's ports are fixed).

## Layer 1 and radio (what blocks service on a real network first)

| # | Gap | Where | Done means | State |
|---|---|---|---|---|
| 1 | The traffic channel is always started unciphered: `TCH_26` is sent with CIPH 0 whatever the channel's algorithm. On a network that ciphers (nearly all), the FACCH after the assignment is discarded and every call fails at the assignment. | `platform/gsm-l1/l1_tch.c:122,126` (`l1_dsp_tch26(l1.dm_tsc, 0, …)`) | An A5/1 call between two FW89 phones on the Osmocom network (`--a5 1`) connects, carries FACCH and SACCH and clears | see §Results |
| 2 | The channel mode is dropped: `L1CTL_TCH_MODE_REQ` is answered without being passed on, so EFR and AMR channels run as FR (CHT 1) | `src/l1.c:1106-1112` | A call on `--codecs efr,fr` and on `--codecs amr,fr` connects with the BSC's channel mode | open |
| 3 | Dedicated and packet channels always use the BCCH carrier; frequency hopping is refused | `src/l1.c:916-919`; `l1_camp.c:422-442`, `l1_tch.c:164-169`, `l1_pdch.c:445-451` (`l1.cell`) | The assignment's ARFCN (band included) tunes the windows; MA/HSN/MAIO give the RF slot per burst; DM_FREQ_REQ changes it | open (review item 5) |
| 4 | AFC is set once per search and never tracked | `l1_sched.c:87-91`; `l1_sync.c:271,352` | A bounded correction of AFCVAL from the FCCH error, logged | hardware only for the effect ([afc-no-effect](../emu-gaps/2026-12-06-afc-no-effect.md)); open |
| 5 | Frame timing after the SCH ignores the equaliser position | `l1_sync.c:334-340` | The long frame after the SCH is `0x1ADB + eq_pos − reference` (stock A0A6BC22) | see §Results |
| 6 | Any FCCH result with status 2 is accepted | `l1_sync.c:271` | \|freq\| > 359 is refused and the search retried (stock A0A6BC22) | see §Results |
| 7 | Neighbours are measured for level only: no BSIC, no SCH decode, RXQUAL not reported | `l1_camp.c:138-163` | BSIC per neighbour, RXQUAL in the measurement report | open |
| 8 | RACH only at T3 14..36 on every cell, a workaround for the emulator's built-in cell | `l1_camp.c:78-87` | The mask applies with a combined CCCH only | open (built-in-cell tests still need it) |
| 9 | Late frame interrupt and late window commit are not counted | `l1_sched.c` | Counters in `fw89 radio` | open |
| 10 | PM_RF2_EN is raised at start and never lowered | `hal/src/rf/rf.c:252` | Lowered on L1 stop and in flight mode, after the VRF rails | open |
| 11 | RXLEV has no calibration | `l1_sched.c:55-70` | Levels from the phone's calibration, or marked uncalibrated | partial: the AGC gain is calibrated (gsm-l1-rf.md fact 22), the level scale is not |
| 12 | Power control orders (MS power level in the SACCH header, the 2 dB steps) are never seen | `l1_txpower.c` | – | blocked in the emulator ([no-power-control-orders](../emu-gaps/2026-12-11-no-power-control-orders.md)) |
| 13 | Timing advance other than 0, level steps | `l1_tch.c`, `l1_txpower.c` | – | hardware only (the emulator has no propagation delay: emu-gaps) |
| 14 | EDGE, CS-2..4, multislot ramps | `l1_pdch.c` | – | blocked in the emulator ([egprs-uplink-tbf-silent](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)) |

## Upper layers and calls

| # | Gap | Where | Done means | State |
|---|---|---|---|---|
| 15 | Speech: the emulator's microphone is silent, so no call carries sound | – | – | blocked in the emulator ([microphone-input-silent](../emu-gaps/2026-12-06-microphone-input-silent.md)); the physical microphone and earpiece need the owner |
| 16 | AMR calls drop in the emulator on the stock phones too | – | – | blocked in the emulator ([amr-call-radio-link-timeout](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)) |
| 17 | Channel mode modify and reassignment to another timeslot are written, not exercised | `l1_sched.c:205-219`, `l1_tch.c:117-143` | A test in which the network does both | open (the local network's calls don't) |
| 18 | SMS: no EF-SMS, multipart, delivery reports, alphanumeric senders | telephony-plan.md §G3 | – | open (by design for now) |
| 19 | The S75 sends invalid measurement reports on unciphered channels | – | – | blocked in the emulator ([s75-tch-measurements-invalid](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md)); FW89's reports are its own |

## What the documents claim that the code or the tests did not back up

- el71-research-review.md "Already right in FW89: GSM: … ciphering": ciphering was shown for the
  signalling channel only. The traffic channel was never ciphered (gap 1).
- telephony-plan.md G4 says ciphering on the traffic channel is "not done"; that was right, but no
  check.sh row ran a ciphered call, so a regression there would go unnoticed.

## Results (2026-12-15, worktree `FW89-wt/gsm-coverage`)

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
| 1 | **partial** | SDCCH ciphering: key and algorithm right, LU accepted; second ciphered block and the cell afterwards lost; traffic channel not reached. Test: `gsmnet_cipher.py` (registration). |
| 2 | open | |
| 3 | open | |
| 4 | open | hardware only for the effect; no code change made |
| 5 | open | RE confirmed the stock's formula (A0A6BC22, A0A6BFF4: frame = 10000 + (0x1ADB + eq_pos − reference), taken mod 10000); FW89's constant 16266 = 10000 + 6266 embeds eq_pos − reference = −11. Not changed: the emulator's positions are −60..3, so no run would show a difference. |
| 6 | open | RE confirmed (A0A6BC22: \|freq\| > 0x167 → `dsp_fc_init(1,0x23,…)` again). Not changed. |
| 7 | open | |
| 8 | open | |
| 9 | open | |
| 10 | open | |
| 11 | partial | |
| 12 | blocked | emulator gap |
| 13 | hardware only | |
| 14 | blocked | emulator gap |
| 15 | blocked | emulator gap; hardware with the owner |
| 16 | blocked | emulator gap |
| 17 | open | |
| 18 | open | |
| 19 | blocked | emulator gap (stock phones); FW89's own reports untested on hardware |

### What a real network needs first

A5/1 ciphering end to end (gap 1), then the traffic channel's ciphering, then the assignment's
carrier (gap 3: most networks put TCHs on carriers other than the BCCH's), then timing and
frequency tracking (gaps 4, 5, 12, 13) on hardware.
