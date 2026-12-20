# Telephony plan: GSM and GPRS (draft, 2026-12-06)

Status: **accepted by the owner on 2026-12-06 (D30):** Osmocom upper stack (AGPL-3.0 when
telephony is built in), spikes S8.1–S8.3 now alongside v1, the rest after v1, GPRS data before
SMS and calls. Version 1 is unchanged (D11).

## 1. Goal

FW89 registers on a GSM network, sends and receives SMS, makes and takes voice calls, and uses
GPRS for IP data, on the EL71 and the S75. Everything is developed and accepted in pmb887x-emu
first; real radio use comes last, with the owner.

## 2. What already exists

**In the emulator** (`/workspace/pmb887x-emu`, `docs/usage.md` "GSM network", `docs/sim-card.md`,
`bts/README.md`):
- The radio is modelled at the **IQ-sample level**: GMSK bursts into the baseband's receive path,
  the real TeakLite DSP and mask ROM doing the equalising (`qemu/hw/gsm/gsm-air.c`, `iq-bus.c`).
  An FW89 layer 1 drives the same TPU, RF and DSP interfaces as on a real phone.
- **Built-in cell** (default, no setup): network 001-01 on ARFCN 512 (DCS1800, configurable to
  GSM850/900/1800/1900), **GPRS through the host**, no calls or SMS. GSMTAP copy of the air
  traffic for Wireshark (`--gsm-gsmtap`).
- **Osmocom network** (`bts/`, Docker): OsmoBTS-TRX, BSC, MSC, HLR, SGSN, GGSN, PCU, SMSC, MMSC.
  Calls, SMS, MMS and internet; several emulators on one network (`--gsm-trxmux`, own
  `--sim-imsi` each; **each emulator gets its own cell**, so no handover). DCS1800, GPRS (no EDGE).
  The configuration is ours to vary (A5/1, EFR/AMR, EDGE) without touching the emulator project;
  S8.1's `tools/gsmnet` runs it natively when Docker isn't available (no GGSN without
  `/dev/net/tun`).
- **SIM:** a virtual SIM by default (IMSI, Ki with the TS 34.108 test algorithm, PIN/PUK, files kept
  in a JSON file), or a real card through a PC/SC reader.
- **What the stock phones do (S8.1, [research/emulator-gsm.md](research/emulator-gsm.md)):** on
  the built-in cell they register and attach to GPRS (no calls or SMS by design; large uplink
  frames are lost, so browsing fails). On Osmocom they register, text and call each other on FR and
  EFR (no speech: the microphone gap; AMR calls drop) and attach to GPRS with the bts project's
  patched osmo-sgsn. GSMTAP traces come from the built-in cell.

**In the bsp (MIT, pinned in `third_party/bsp`):** `unit/dsp/hle/gsm-l1/` and
`gsm-channel-scan.c`: a validated layer-1 start on the ARM with the stock DSP startup stream:
baseband and transceiver init, TPU timer programming, HD155153NP channel telegrams over RFSSC,
power scan, FCCH search with AFC, SCH decoding. It is the reference for FW89's first layer-1 steps,
as the bsp's audio tests were for T3.6.

**In FW89:** the DSP boots with the stock stream, which contains the GSM functions (D12, D29);
DSP pipe 0, FIQ and ITCM are reserved for layer 1 (architecture §7); `hal/gpio`, `hal/i2c`, the
PMIC audio paths, `/data` for settings, the bus, the UI framework (T4.2).

**Hardware:** both v1 phones use the Hitachi HD155153NP transceiver with a front-end module, a PA
and a 26 MHz VCXO (`research/hardware.md`); SIM on the SGOLD2's SIM interface with `VDD_SIM` from
the PMIC (`hw/board-el71.md` fact 38).

**Stock firmware (facts only):** layer 1 runs on the ARM and drives the TPU and the DSP (A0984836,
A0A6BD5A–A0A78898, A0B1FD7A–A0BB1CF0 in EL71v45); layers 2/3 and GPRS sit around
A0D33000–A0E32000 (`research/stock-firmware.md`).

## 3. Architecture

```
apps/        dialer, call screen, SMS, contacts, call log, network and data settings
services/    telephony (L2/L3: LAPDm, RR, MM, CC, SMS, SS; GMM, SM, LLC, SNDCP, RLC/MAC)
             simd (SIM access, PIN, phonebook)          net (NuttX TCP/IP over SNDCP)
platform/    gsm-l1: TDMA scheduler, sync, idle, access, dedicated, packet; L1CTL-style interface
hal/         tpu, rf (HD155153NP over RFSSC), sim (ISO 7816), dsp (pipe 0, burst buffers), afc
```

- **Layer 1 is FW89's own code (MIT)**, written from hardware facts (stock traces and the bsp
  reference), like every other driver. It runs from the TPU frame interrupt: FIQ or a top-priority
  IRQ with its hot path in ITCM; NuttX masks FIQ in threads (T2.1), so the choice is part of the
  first layer-1 task. Its upper interface is a message interface modelled on OsmocomBB's L1CTL
  (sync, CCCH, RACH, dedicated mode, traffic, packet TBFs, measurements), so either upper stack in
  §6 can sit on it.
- **Layers 2/3** run as `services/telephony` over the bus; see decision 1 for which stack.
- **IP:** NuttX's network stack (Apache-2.0) with an SNDCP network device; DNS; sockets for apps.
- **Audio:** the call path uses the DSP's speech codec (FR first) with the PMIC's microphone and
  earpiece paths; audiod gives calls priority (architecture §7).
- **IMEI** is read from the phone's own protected data, never written (facts first).
- **Build switch:** telephony is a build option. Without it the firmware stays as v1 (MIT and
  permissive); with it, the licence of the chosen upper stack applies to the whole binary.

### GSM off (the END menu, D20 amended 2026-12-11)

The user turns GSM off and on in the idle screen's END menu ("Turn GSM off" / "Turn GSM on").
- **API:** `TELEPHONY_REQ_RADIO` (`struct telephony_radio_req`, `telephony/telephony.h`) to
  services/telephony; apps use `fw89_telephony_radio(bool on)` (SDK 0.20). The reply comes once
  the choice is kept; layer 1 switches within a work turn. `fw89 radio off|on` on the debug
  console is the same switch without keeping it (the owner's tool on hardware).
- **Kept:** the settings namespace `telephony` (`SETTINGS_NS_TELEPHONY`, key `radio`, default on),
  written only when the user changes it. At start services/telephony reads it before layer 1
  starts: with GSM off the layer never starts ("telephony: l1 start 0, radio off") and the stack
  runs without it. Settings' reset does not touch it, as flight mode survives a reset of the
  settings on a stock phone.
- **Off** requests logical SIM removal in Layer 23. The worker pumps L1 for
  up to three seconds while MM attempts IMSI detach. It then stops scheduling,
  idles the DSP and releases its power and CPU requests. The service reports
  `TELEPHONY_RADIO_OFF` and refuses calls and PIN requests.
- **On** restarts L1 and resumes the subscriber through the SIM worker.
  `gsmnet_detach.py` checks network-side detach and a fresh registration
  on both EL71 and S75. A virtual SIM does not verify physical supply switching.
- **No emergency calls while off**, as on a phone in flight mode: the dialler refuses every
  number with "GSM is off.".

### The console (2026-12-11)

A phone that finds no network searches for as long as it runs, so the service prints nothing
by itself after start but a `telephony: summary` line at 1, 5 and 30 s (heap, and the layer's
pm, fbsb, ccch_mode, dm_est and data_ind counts). The whole report (heap, L1 traffic by message,
the layer's counters, the in-process transport) comes on the debug console's request:
`fw89 telephony report` once, `fw89 telephony report SECONDS` periodically, `... off` to stop
([development.md](development.md#debug-commands)). Since 2026-12-19 (the owner: "log fw89 telephony report
automatically ... when it matters") it also comes by itself after a failed location update or
GPRS attach, a lost camp, a search with no cell, or a refused dial, SMS, USSD or transmitter, with
a `telephony: state` line before it, the first of each kind and then at most one every ten
minutes per kind, so a log that rotates still has the state next to each failure. The search's own debug lines (`telephony: pm
scan`, `fbsb sweep`, the tries of a search) come at most once a minute and sum up the scans and
sweeps since the last; the Osmocom MM's "no cell found" is logged at debug.

The cell monitor ([gsm-cell-monitor.md](gsm-cell-monitor.md), `fw89 cellmon`) shows the serving
cell, its system information, layer 1's values and the neighbours live, from the same
structures the status above is read from.

The console stays responsive while the phone searches: the stack's thread and layer 1's worker
(SCHED_FIFO 120, above the command thread's 100) block in poll and on the layer's semaphore
between messages, and the UART sends from its interrupt. In the emulator, with no network and
the stack power-scanning about twice a second, the CPU ran 4 % of the time and a console command
answered as fast as on an idle phone (0.25 s round trip through `emu.py serial`, before and
after this change). The owner's "can't type anything" on the S75 (2026-12-11) is most likely the
typed text's echo lost among the lines; the hardware's searches that never see an FCCH can't be
reproduced in the emulator (its cell is found, or there is no signal at all), so that case is
not measured.

## 4. Phases

| Phase | Content | Accepted in the emulator by |
|---|---|---|
| G0 Spikes (read-only) | [S8.1](tasks/S8.1-emulator-gsm-audit.md) emulator GSM audit; [S8.2](tasks/S8.2-gsm-l1-facts.md) stock layer-1 facts; [S8.3](tasks/S8.3-osmocom-port.md) upper-stack port spike | write-ups, GSMTAP traces, a go/no-go per spike |
| G1 Camp and register | SIM driver and PIN; L1 sync (power scan, FCCH, SCH), BCCH/CCCH, paging; RACH and SDCCH; location update; operator name and signal in the status bar | registered on the built-in cell and on the Osmocom network (HLR shows the IMSI attached) |
| G2 GPRS data | PDCH, USF, TBFs, CS1–CS4; GMM attach, PDP context; SNDCP netdev in NuttX; DNS | ping and HTTP to the host through the built-in cell's GPRS and through the Osmocom GGSN |
| G3 SMS | SMS over SDCCH, SIM and `/data` message store, SMS app | send and receive between two emulators |
| G4 Voice | TCH/F FR, FACCH, SACCH, timing advance, power control; DSP speech path; dialer and call screen; DTMF | a call between two emulators with audio both ways (WAV capture) |
| G5 Real-network features | A5/1 ciphering, EFR and AMR, cell reselection and neighbour measurements, handover, multiband, EDGE if the DSP supports it (planned, the owner 2026-12-12; first undo `rlcmac-gprs-sns.patch` as D77's note of that day says) | the Osmocom network reconfigured for each feature |
| G6 Hardware | RF calibration data from the phone's own EEPROM, AFC, PA ramps; owner-run tests only, in a shielded or licensed test setup first. Done: the receive AGC from EELITE 55/56/58/285 on the EL71 and S75 (hw/gsm-l1-rf.md fact 22), after the S75's first hardware run found no cell at the fixed gain (facts 19-21). Approved (D38, 2026-12-11): the RAM-boot transmit switch, `fw89 radio tx on`, refused without the phone's own IMEI or with its transmit calibration failing its check. Done (2026-12-15): the modulator's set-up from EELITE 65, per band ([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 40–43). Not done: the stock's per-frame AFC loop (facts 44–46) and the camp's calibrated RXLEV (gap list 25, 26). Done (2026-12-11): the transmit power the stock's way on the EL71 and S75: the ordered level with the band's limits, the ramp from EELITE 1-7 and 15 into the TPU's ramp RAM, the AM loop's EELITE 27 in R6 4-7, MS_TXPWR_MAX_CCH for the access burst, an order on a channel in 2 dB steps from the next reporting period (hw/gsm-l1-calibration.md facts 27-38, gsm-l1-rf.md facts 25-26); equal to the stock's in the emulator (`test/emu/tx_power_test.py`). Done (2026-12-11): the AFC start value from the VCXO temperature, the phone's EEFULL 5439 model and EELITE 306 curve, at layer 1's start and each search (hw/gsm-l1-rf.md facts 27-34; equal to the stock's in the emulator, `third_party/siegsm/test/emu/afc_test.py`). Done (2026-12-11): the ramp's temperature state from the board temperature (D38; hw/battery.md facts 28-36). Open: AFC tracking after the FCCH, multislot ramps, power steps in the emulator (emu-gaps/2026-12-11-no-power-control-orders.md), the S68's transmit (no block 27, chip unknown; until then its emulator tests expect receive-only: camped, the SIM read, the refusal once, no uplink burst, no registration, D38 G6 amendment of 2026-12-11), the owner's first transmit in a shielded box | T7.4-style checklist; `tmp/NEXT-s75-gsm.txt`, `tmp/NEXT-gsm-tx.txt` |

G2 comes before calls because the built-in cell already supports GPRS without Docker and GPRS is
in the request; G3 and G4 need the Osmocom network. The order of G2–G4 is decision 3.

### G3 point-to-point SMS (2026-12-16)

SieGSM submits text on SAPI 3 with the service centre from SIM SMSP or
Layer 23 configuration. One part fits 160 GSM default alphabet septets
including escapes or 70 UCS-2 characters. A 16-bit concatenation reference
leaves 152 septets or 66 UCS-2 characters per part. An escape pair stays
together. The service accepts up to 480 UTF-8 bytes and eight parts.

`fw89_sms_send` permits one part. Messages uses `fw89_sms_parts` and
`fw89_sms_submit` to limit the send to the confirmed count. The first
part and all following parts share one mailbox ID. Each RP-ACK permits
one more submission. Layer 23 waits for the preceding connection to
release and checks transmit permission before dispatch. Sent means
every part was acknowledged by the service centre. Delivery to the
recipient requires separate evidence.

FW89 reads and updates the [stock 100-slot SMS.dat mailbox](sms-dat.md).
It also reads up to 64 legacy messages in `/data/fw89var/sms`. The incoming
callback saves a message before acknowledging it. A full store returns
RP memory capacity exceeded. An interrupted pending send becomes failed
at next startup without resubmitting. The telephony status thread publishes
the changed id. See `services/telephony/include/telephony/sms.h` for the
UTF-8 API. Existing radio, registration and transmit checks still apply.
Use `fw89_sms_submit_report` for optional per-part delivery reports.
The debug command `fw89 sms send-report NUMBER TEXT` requests one for a
single part. Run `gsmnet_sms.py --report` to check the request at the MSC,
the returning status and persistence across reboot. The SIM browser reads
EF-SMS with `fw89_sms_sim_next` and releases the grouped snapshot with
`fw89_sms_sim_close`. The debug command `fw89 sms sim N` reads one-based
raw records. `fw89 sms sim-view N` reads zero-based grouped entries.
After confirmation, `fw89_sms_sim_copy` and `fw89_sms_sim_result` copy
one complete saved text into free SIM records and verify each by readback.
See [Copy to SIM](sms-dat.md#copy-to-sim) for interruption handling.
Incoming alphanumeric addresses are display names and cannot be used for replies.
The debug-only `fw89 sms send2 NUMBER TEXT` permits up to two segments.
Use `gsmnet_sms.py --multipart` for both directions and reboot checks.
See the [network results](gsm.md#network-results) for live limitations.

The isolated debug test `third_party/siegsm/test/emu/gsmnet_sms.py --no-build`
uses the two-cell setup of the voice pair. `telephony_broadcast_topics` reads the current session list. Messages
uses the SDK calls `fw89_broadcast_topics`, `fw89_broadcast_subscribe`
and `fw89_broadcast_read` to manage subscriptions and view pages.

The debug console supports
`fw89 sms send NUMBER WORD` (one UTF-8 token) and `fw89 sms get INDEX`
(newest first, index zero). Readback explicitly prints the number and
message, so keep serial captures private. The single-cell built-in network
cannot forward SMS.

In the earlier single-part test both directions exchanged exact GSM extension
characters and Cyrillic text. Some attempts failed during SDCCH setup
before SAPI 3, with MM cause 47 and a failed outgoing record reporting
cause 21. A fresh send after registration could succeed. The service never
automatically resends a failed message. A separate S75 boot from the saved
disposable flash without a SIM retained the unread incoming text and the
failed outgoing text with error 21. The S68 test image refused to
transmit with the calibration check failing and did not queue the send.
There was no physical RF testing.

### G4 traffic channel

The following table records the original 2026-12-13 checks. For current
FR/EFR, A5/1, quality, audio and control results see the
[GSM implementation and verification](gsm.md#calls-and-ciphering).

Layer 1 runs a TCH/F (`third_party/siegsm/platform/gsm-l1/l1_tch.c`, [hw/gsm-l1.md](hw/gsm-l1.md) fact 23,
[hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) facts 34-37): the Osmocom network assigns it, the image answers
the assignment on the FACCH, carries the SACCH both ways and takes the release back to idle
(`third_party/siegsm/test/emu/gsmnet_call.py`, alone in check.sh). What is verified and what rests on the spec alone:

| Part | State |
|---|---|
| Assignment to TCH/F answered (SABM and UA on FACCH), I-frames and RR frames both ways, CHANNEL RELEASE, back to camp | historical emulator runs against Osmocom. The [revised test](research/gsm-microsandbox.md#single-handset-call) requires a positive MSC assignment log and CONNECT ACK |
| SACCH: measurement reports up (layer23's block with its L1 header), SI5/SI6 and the timing advance down | verified in the emulator (1-6 blocks a way in calls of 0.2-3 s) |
| Timing advance other than 0, transmit power changes | the window moves by the TA (the HAL's rule of eight ticks a bit), the level steps 2 dB every 13 frames from the next reporting period; not seen: the emulator's cell gives TA 0 and a fixed level 5 (emu-gaps/2026-12-11-no-power-control-orders.md) |
| A channel asked for again (channel mode modify: the command once more) and a reassignment to another timeslot (back to timeslot 0, then the new channel) | written, not exercised: the network's calls end before |
| Ciphering | The original check covered signalling only. Later [A5/1 tests](gsm.md#calls-and-ciphering) reached active FR and EFR calls in both directions. [Intermittent FACCH errors](research/gsm-gap-list.md#network-regressions) remain under investigation. |
| Speech | audiod reserves the DSP output on an active call. EL71 and S75 run the stock handset Call profile on pipes 1 and 2, using the script's PMIC path ([audio-scripts.md](hw/audio-scripts.md) facts 48, 49 and 60). The DSP runs full-rate speech on pipe 0. Raw ARM traffic injection remains unsupported. The [emulator microphone](emu-gaps/2026-12-06-microphone-input-silent.md) supplies silence. The physical microphone and earpiece still need testing. |
| Sustained calls | `third_party/siegsm/test/emu/gsmnet_pair.py` provisions both virtual subscribers and checks both directions. Both phones reach active, exchange SACCH, and return home after End with cause 16. The SDCCH scheduler now leaves pending SACCH reports to TCH/F. The receiving phone handles MNCC_SETUP_COMPL_IND. |

### Spike results

- **S8.1 (D36):** the emulator audit: model table, five gaps (large uplink LLC frames on the
  built-in cell, silent microphone, AMR calls dropping, EGPRS uplink silent, S75 measurements on
  unciphered calls). FW89 announces GPRS only and A5/1 until the EDGE gap is fixed; test calls use
  FR or EFR; one Osmocom network per machine.
- **S8.3 (go, D33):** the Osmocom upper stack builds and boots on FW89's NuttX behind
  `--telephony`, and registers and attaches to GPRS on the host. G1 starts with its own task and a
  panic hook (`exit()`/`abort()` in layer23), then the layer-1 bridge. G2 needs a combined
  GSM+GPRS app (upstream has two separate programs), NuttX networking with a TUN-like device, DNS
  and a GGSN in the host network. Upper-layer effort: G1 8–10 tasks, G2 15–25, G3 4–6, G4 4–6.
  The combined app exists since 2026-12-10 ([D64](decisions.md)): the mobile app with the modem
  app's GPRS stack in it, one boot with GSM service and GPRS data (registration with the SIM's
  number, a page over GPRS, a call dialled); since D66 it is in every image, the only app.
  [development.md](development.md), "Telephony (in every image)", says what it does not do yet.

## 5. Risks

| Risk | Mitigation |
|---|---|
| The DSP's GSM command set is undocumented beyond what the bsp uses | S8.2 traces the stock firmware in the emulator (facts only); the bsp reference covers the first steps |
| Hard real time under NuttX (4.615 ms frames, sub-ms deadlines) | layer 1 in interrupt context with ITCM code; latency measured in S8.2/G1; FIQ design settled in G1 |
| Emulator fidelity: RF timing and analogue effects are idealised | G6 on hardware with the owner; the emulator's gaps reported, not worked around (D13) |
| RF calibration is per phone (AFC, power tables, PA ramps) | read from the phone's own EEPROM/calibration blocks, never committed; facts first |
| Upper-stack licence (AGPLv3 parts in Osmocom's GPRS) | decision 1; telephony as a build switch |
| Transmitting with new firmware on public networks | radio tests on real phones only by the owner, in a shielded or licensed setup, after the emulator acceptance; the IMEI is never changed |
| RAM: an upper stack plus IP on 16 MiB | measured in S8.3; budgets in T7.2 |

## 6. Decisions (settled in D30; the options as they were put)

1. **Upper stack (layers 2/3 and GPRS):**
   - *Osmocom* (**chosen**): OsmocomBB `layer23` (`mobile` for GSM voice and SMS, mostly
     GPL-2.0-or-later) and `libosmo-gprs` (RLC/MAC, LLC, GMM, SM, SNDCP: AGPL-3.0-or-later),
     on libosmocore. Proven against real networks and the same Osmocom network the emulator uses.
     A firmware with telephony built in is then **AGPL-3.0** as a whole (Apache-2.0 NuttX and MIT
     FW89 code are compatible); without telephony it stays as v1. D6 allows GPL only with the
     owner's OK, and AGPL isn't covered yet.
   - *Own MIT stack:* keeps the licence, but rewrites LAPDm, RR, MM, CC, SMS, GMM, SM, LLC, SNDCP
     and RLC/MAC: several times the work of layer 1, and far less proven.
   - Layer 1 is FW89's own MIT code either way.
2. **When:** start the read-only spikes (G0) now in spare agent slots alongside v1, or only after
   v1 ships. **Chosen: spikes now, G1 onwards after v1.**
3. **Order after G1:** GPRS data first (testable on the built-in cell), or SMS and voice first.
   **Chosen: GPRS data first.**

## Cell broadcast

`telephony_broadcast_subscribe` replaces the session list with up to eight
topic IDs. Passing zero topics switches reception off. Changes take effect
on the next SI4. `telephony_broadcast_read` returns one page of the most
recent complete message. Page numbers start at one. A missing page or
empty receiver returns `-ENOENT`. The receiver accepts GSM-7 and UCS-2
text and checks the first-block topic before collecting further blocks.
It keeps one in-progress message and one complete message. Interleaved
messages may supersede an incomplete one.

`telephony_broadcast_topics` reads the current session list. Messages
uses the SDK calls `fw89_broadcast_topics`, `fw89_broadcast_subscribe`
and `fw89_broadcast_read` to manage subscriptions and view pages.

The debug console supports `fw89 cbch subscribe 50`, `fw89 cbch read 1`
and `fw89 cbch off`. Use the serving cell's fixed SDCCH/4 subchannel 2,
TN0, for the [EL71 receive schedule](hw/gsm-l1.md#layer-1-receive-schedule).
