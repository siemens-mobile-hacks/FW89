# GSM and GPRS

How FW89 does GSM service, SMS, calls, cell broadcast and GPRS data: its side of the SieGSM library,
the behaviour that matters to the rest of the firmware, how to test it, its limits and what is open.

The radio is SieGSM's layer 1 on the DSP; the signalling is OsmocomBB's layer23 and libosmo-gprs,
also in SieGSM (`third_party/siegsm`). SieGSM's own docs cover its API and port
(`third_party/siegsm/doc/api.md`), known defects (`third_party/siegsm/doc/gsm-issues.md`), the
stock's GSM features (`third_party/siegsm/doc/stock-gsm.md`), microphone routing
(`third_party/siegsm/doc/microphone.md`) and the upstream sources, patches and licences
(`third_party/siegsm/third_party/osmocom/PROVENANCE`). Paths below that start with `src/`,
`platform/gsm-l1/` or `test/emu/gsmnet_*` are SieGSM's; those with `port/` or `patches/`, and bare
`*.patch` names, are in its `third_party/osmocom/`.

Related: [SMS storage](sms-dat.md), [cell monitor](gsm-cell-monitor.md),
[test network](gsm-test-network.md), and the hardware facts in [hw/gsm-l1.md](hw/gsm-l1.md) (TPU and
schedule), [hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md), [hw/gsm-l1-rf.md](hw/gsm-l1-rf.md),
[hw/gsm-l1-rf-bright6pla.md](hw/gsm-l1-rf-bright6pla.md) (E71),
[hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md), [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md),
[hw/gsm-call.md](hw/gsm-call.md), [hw/gsm-layer3.md](hw/gsm-layer3.md), [hw/sim.md](hw/sim.md), [hw/imei.md](hw/imei.md).

Unless a statement says otherwise, "tested" means in pmb887x-emu. Emulator runs can't establish RF
levels, speech quality or the behaviour of a real network.

## FW89's side of SieGSM

SieGSM knows nothing of FW89 or NuttX. It asks the firmware for a port, resolved at link time:

| SieGSM port | FW89 implementation | Built into |
|---|---|---|
| `siegsm/port/l1hw.h` (TPU, RF, AFC, DSP, calibration, board, sensors, CPU) | `platform/gsm/siegsm_l1hw.c` over `hal/{tpu,rf,afc,dsp}.h`, `platform/dsp.h`, `platform/power.h`, the EELITE (`platform/gsm/eelite_copy.c`, blocks kept in RAM) and EEFULL readers and `board.h`; `platform/gsm/siegsm_cpu.c` over `platform/cpu.h` | NuttX chip library (`os/nuttx/arch/pmb887x/Make.defs`) |
| `siegsm/port/simhw.h` | `platform/gsm/siegsm_simhw.c` over `hal/sim.h` | chip library; `os/bare` (with `siegsm_os.c`, `siegsm_cpu.c`) for the `sim` haltest suite and the gsm-l1 payload |
| `siegsm/port/os.h`, `siegsm/port/log.h` | `platform/gsm/siegsm_os.c` over `hal/os.h` | chip library |
| `siegsm/port/net.h` (DNS) | `os/nuttx/siegsm/net.c` | `osmo_core` |
| Osmocom port directory (`SIEGSM_OSMO_PORT_DIR`) | `os/nuttx/siegsm/`: `config.h`, `prefix.h` (NuttX getopt macros), `include/` header shims, `osmo_tun.c` (TUN over `/dev/net/tun`), `osmo_nuttx.c` (getopt bridge, `getppid`) | `osmo_core` |

- The Osmocom port directory includes NuttX headers, so it lives under `os/`, although SieGSM's CMake
  compiles it into the Osmocom libraries.
- The `platform/gsm` files have prefixed names because the chip library compiles by file name
  (`VPATH`). Compile-time asserts check that the port's constants and structures match the drivers'.
- FW89 compiles SieGSM's layer 1 and SIM sources itself (chip library and `os/bare`).
- `SIEGSM_DEBUG` follows `FW89_DIAGNOSTICS`. `SIEGSM_RECEIVE_ONLY` exists, but no image sets it.
- NuttX options: `telephony.defconfig` in `os/nuttx/boards/pmb887x/configs/` (eventfd, timerfd,
  constructors, a fallback DNS server, an initial TCP retransmission time of 10 s). The DNS server
  of a PDP context is the first one in the network's PCO (`port/inproc/l23_pdp.c`), as NuttX's
  resolver has one place. libosmocore registers its
  authentication algorithms, GEA ciphers and log categories from constructors, so without them (or
  if a plain static link drops the algorithm objects, which hold nothing else) SIM authentication
  fails with "GSM authentication unacceptable".
- `third_party/siegsm/tools/check_independent.sh` builds SieGSM alone with every FW89 and NuttX
  header poisoned.
- Layer 1 has one file set per chip family, `platform/gsm-l1/sgold2/` and `platform/gsm-l1/sgold/`, chosen
  by the build (`SIEGSM_L1_CHIP`); everything else in `platform/gsm-l1/` is common. The SGOLD part finds
  the phone's transceiver at every start of the radio ([hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md)).

FW89 keeps the telephony service (`services/telephony`), the configuration file, the SMS store,
settings, the transmit policy, the bus events and the UI.

### Sources and licences

The Osmocom sources are fetched at pinned commits and patched as copies at build time; pins, checksums
and patches are in SieGSM's `third_party/osmocom/PROVENANCE`. The licences, from the file headers of
every file the build compiles or includes:

| Component | Licence | Note |
|---|---|---|
| libosmocore core, gsm, vty, codec, isdn and headers | GPL-2.0-or-later | About 100 files (headers, `gsm/gsm0414.c`) have no notice and fall back to `COPYING`, the GPLv2 text without a version restriction, so any version may be chosen (GPLv2 §9) |
| libosmocore, 7 files | AGPL-3.0-or-later | |
| libosmocore `src/gsm/milenage/`, `src/gsm/kdf/` | GPL-2.0 **or** BSD | Taken under BSD |
| libosmocore `src/gsm/tuak/KeccakP-1600-3gpp.*` | "may be freely used or adapted" | 3GPP TS 35.231 annex E |
| libosmo-gprs common, llc, sndcp, gmm, sm, rlcmac | AGPL-3.0-or-later | 39 headers have no notice; the repository's `COPYING` is the GPLv2 text |
| libosmo-gprs `src/csn1/`, RLC/MAC CSN.1 tables, codel, windows, coding scheme, LLC queue, UL controller | GPL-2.0-or-later | From Wireshark and osmo-pcu |
| libosmo-gprs `sndcp/v42bis*` (SpanDSP) | LGPL-2.1-only | LGPL-2.1 §3 allows use under the GPL v2 or later |
| libosmo-gprs `sndcp/slhc.*` | BSD-like | |
| osmocom-bb `src/host/layer23`, `include/l1ctl_proto.h` | GPL-2.0-or-later; `modem/` and a few `common/` files AGPL-3.0-or-later | 40 headers and `common/networks.c` have no notice |
| talloc | LGPL-3.0-or-later | |

All of it can be part of an AGPL-3.0-or-later firmware together with Apache-2.0 NuttX and MIT FW89.
**GPL-2.0-only files are never linked:** libosmocore's `crc16.c/.h` (used only by `isdnhdlc.c`, also
left out), `hashtable.h` and `jhash.h`. The host programs `virtphy` and the network elements are test
tools and never go into an image.

## The app, its configuration and threads

One app runs in every image that has telephony: OsmocomBB's `mobile` (cell search and selection,
RR, MM, CC, SMS) with the GPRS stack of its `modem` app inside it (RLC/MAC, LLC, SNDCP, GMM, SM and
the packet radio-resource FSM). One layer 1 and one cell selection serve both, because two would
each own and reset the radio. The mobile side owns the cell and wins the channel. The join is
`port/inproc/l23_gprs.c`:

- the packet FSM gets the serving cell's BCCH and CCCH blocks from in front of the mobile RR;
- each RACH confirmation goes to the side that asked;
- when the packet FSM has no transfer left the packet channel is released and the camp goes on.

The service starts the app on `/data/fw89var/telephony/both.cfg` and writes a default when the file
is missing (`DEFAULT_CONFIG` in `services/telephony/src/telephony.c`): the SIM through layer 1, any
network, every band of the phone, a location update, the APN `internet` on the TUN `fw89tun0`. The
access point of the settings goes before the file's ([Access point](#access-point)).

- When `/data` is read-only the default goes to `/tmp/both.cfg`. An existing `both.cfg` is kept;
  only one that is a cut-off beginning of the default is written again.
- The IMEI is the phone's own ([hw/imei.md](hw/imei.md)), else the test IMEI 358900000000890 with
  `telephony: imei unknown (<why>), …`. A configuration written with the test IMEI gets the phone's.
- The `location-updating` line follows at every start whether this session may transmit. With
  `no location-updating` the stack only receives ([below](#receive-only-registration)).
- A configuration the app can't parse makes it call `exit()`. The port turns that into
  `telephony: the app exited 1`, ends the app's thread and stops layer 1; the phone goes on.
- The Osmocom VTY command tables (702,744 bytes) are freed once the configuration is read. So there
  is no live VTY, and the configuration can't be read again without a restart.

All Osmocom code runs in one thread, and thread-local storage is compiled away on that basis. That
thread and layer 1's worker run at SCHED_FIFO 120, above the UI's 100: the stack must answer a block
request within ten frames (46 ms), and a TLS handshake in an app would otherwise starve it. Both
block between messages.

## Interfaces to the rest of the firmware

- `BUS_TOPIC_TELEPHONY` carries registration, operator, signal and the SIM's own number (EF-MSISDN);
  the SDK hands it on as `FW89_EV_TELEPHONY`.
- **PIN:** a SIM with PIN1 on makes the registration `TELEPHONY_PIN_REQUIRED` (`telephony: pin
  required`). `fw89_telephony_pin()` goes to layer23's thread; `FW89_EV_PIN` reports `FW89_PIN_OK`,
  `WRONG` (tries left from the card's STATUS, 0 when unknown), `BLOCKED`, `ERROR` (no answer or
  no verdict; the tries as for `WRONG`, because the card may have counted one) or `ASKED`. An entry
  whose result is unknown is never sent again: SieGSM reads the tries and waits for the user. The
  phone sends no PIN that the user didn't just type, with one exception: after a reset of the card
  the SIM driver sends the PIN that this card has accepted once more, only to the same card (EF-ICCID)
  and only with all three tries left ([step 8](hw/sim.md)).
- **PUK:** a blocked PIN, at start or after the last wrong try, sends `FW89_EV_PUK` with `ASKED` and
  the PUK's own tries. `fw89_telephony_unblock()` gives the card the PUK and a new PIN once;
  `FW89_EV_PUK` reports `OK`, `WRONG` (tries left), `BLOCKED` (the SIM is unusable for good) or
  `ERROR` (tries as well; `FW89_EV_PIN` with `ASKED` follows when the card took the PUK after all). The call answers `-EPERM` unless the PIN is blocked and a PUK try is left. The console
  shows results and tries, never a PIN or PUK: `telephony: puk asked|ok|wrong|blocked for good|not
  judged (<n> tries)`.
- **The other codes:** `fw89_telephony_sim_code()` changes the PIN or PIN2, unblocks PIN2 with PUK2,
  and switches the question for the PIN on and off, on a SIM that asks for nothing. `FW89_EV_SIM_CODE`
  tells the operation, the result and the tries left; `fw89_telephony_sim_lock()` whether the PIN is
  on and the tries of all four codes. The card gets each once; an accepted new PIN is then the one of the
  exception above. The PIN's last wrong try makes the
  registration `TELEPHONY_PIN_REQUIRED` with the PUK, without a restart. Codes that begin with `**04`
  or `**05` are refused as calls and as USSD ([the dialler's](ui/README.md#calls)). Console:
  `telephony: pin change|pin2 change|pin2 unblock|pin on|pin off ok|wrong|blocked|not judged (N tries)`.
  Switching the PIN off needs the SIM's service 1, which the card itself checks.
- **Fixed dialling:** the card decides ([stock](hw/stock-sim.md)). While its phone book (EF-ADN) is
  invalidated, calls, SMS and codes only go to numbers that begin with an entry of EF-FDN; others are
  refused with `-EACCES`, and with `-EAGAIN` until the list is read. A SIM file that can't be read counts
  as one that isn't there and doesn't stop the others, as in the stock: a SIM that doesn't tell
  whether fixed dialling is on allows calls, and one that has it on without giving its list refuses
  them. What failed is read again five times, 10 s apart (`telephony: SIM file … not read (…), given
  up`); if the SIM then says that fixed dialling is on, it applies. Emergency numbers, `*#06#` and
  the PIN codes always work, and an answer in an open USSD session isn't checked. A `+` in front only
  matches an international entry; `00` isn't one. The IMSI and location files, which such a card
  invalidates at each start, are rehabilitated when they are used, so it registers.
  `fw89_telephony_sim_lock()` has the state in `fdn`. `fw89_fdn_switch()` switches it (INVALIDATE and
  REHABILITATE of EF-ADN) and `fw89_fdn_write()` changes its list (UPDATE RECORD of EF-FDN), with PIN2 as
  the user typed it, given to the card once; `fw89_fdn_count()` and `fw89_fdn_get()` show the list, also
  while it is off. `FW89_EV_SIM_CODE` tells the end. The screens are in Settings → SIM and network
  ([ui/README.md](ui/README.md#sim-and-network)). Numbers longer than 20
  digits can be shown, not written. Console:
  `telephony: fixed dialling on`, `telephony: fixed dialling: N numbers`, `telephony: dial refused
  -13 (fixed dialling)`.
- **Time:** the network's MM INFORMATION or GMM INFORMATION gives its time, its zone or both
  (`telephony: network time <utc> zone <minutes>`, `(none)` for what it left out). The service
  publishes `TELEPHONY_EVT_TIME` with the monotonic time of arrival, and the UI applies it
  ([ui/README.md](ui/README.md#date-and-time)).
- **Calls:** `fw89_telephony_dial()`, `answer()`, `reject()`, `hangup()`, `call_clear()`, `hold()`,
  `retrieve()`, `dtmf()` and `join()` run on layer23's thread. The port tracks each call in front of
  the app's MNCC handler; the service publishes `TELEPHONY_EVT_CALL`, the SDK `FW89_EV_CALL`.
- SMS and cell broadcast are described [below](#messages).

### GSM on and off

The idle screen's Phone menu turns GSM off and on through `TELEPHONY_REQ_RADIO` (SDK
`fw89_telephony_radio()`). The choice is the key `radio` in the settings namespace `telephony`,
default on, and a settings reset leaves it alone. `fw89 radio off|on` does the same without keeping
the choice.

- **Off** asks layer23 for a logical SIM removal and runs layer 1 for up to five seconds so that MM
  can send the IMSI detach, then idles the DSP, lowers PM_RF2_EN and releases the CPU requests. On a
  cell without IMSI attachment MM only ends the connection, if there is one (`osmocom.mm`). The
  service reports `TELEPHONY_RADIO_OFF` and refuses calls and PIN requests. A user shutdown detaches
  the same way; a missing network can't hold it up.
- **On** restarts layer 1 and resumes the subscriber. With GSM off at boot layer 1 never starts.
- **No emergency calls while GSM is off:** the dialler refuses every number.

## Radio and calibration

Layer 1 follows the stock firmware's schedule, DSP commands and calibration. No fixed values stand in
for a phone's calibration on the transmit side: without it the phone only receives.

| Function | What FW89 does |
|---|---|
| Transceiver | Chosen at each radio start from the phone's calibration (D130): Bright 6PLA when its AFC blocks are present, otherwise HD155153NP (S68: HD155165BP) |
| Search | An FCCH beyond ±359 Hz is refused, but feeds the AFC, and the search repeats. After the SCH the equaliser position corrects the frame ([DSP facts 45 and 54](hw/gsm-l1-dsp.md)) |
| Receive gain | The scan reports each channel's mean of up to five readings ([fact 32](hw/gsm-l1.md)); per-channel gain from EELITE 55, 56, 58 and 285. The camped cell and its neighbours keep a gain each, moved by their measured level as in the stock ([RF facts 22 and 54](hw/gsm-l1-rf.md)). A call's and the packet channel's bursts are measured with the gain of their window, neighbours in a call with their own ([levels](hw/gsm-l1-calibration.md#levels-of-the-received-bursts)) |
| AFC | The start value comes from the VCXO temperature and EEFULL 5439, 5437 and EELITE 306; the stock's tracking loop runs in the search, the idle camp, the access, and on SDCCH, traffic and packet channels ([RF facts 27–55](hw/gsm-l1-rf.md)) |
| EEPROM writes | Two only: EEFULL 5436 +0x12 (E71's AFC sub-range, D130) and 5439 +0x34 (AFC learning on EL71, E71, S68, C81 and S75, D137). See [EEFULL writes](hw/eefull-write.md) for the layout and write limits |
| Modulator | The band's I/Q pair from EELITE 65; without the block layer 1 does not start ([calibration facts 40–43](hw/gsm-l1-calibration.md)) |
| Transmit power | One timeslot, GMSK: band class limits, ramps from EELITE 1–7 and 15, AM loop from 27 on HD155153NP and Bright, channel correction. Power orders step at the reporting boundaries. The packet channel has a level of its own ([below](#packet-service)). The [S68](hw/board-s68.md) has a separate PA gate and no AM loop |
| Timing advance | From the assignment and the SACCH ([stock rule](hw/gsm-l1.md#timing-advance-at-dedicated-assignment)); on the packet channel from the assignment and the PACCH ([below](#packet-service)). Only zero has been seen live |
| Frame deadlines | `fw89 radio` prints late frame, INT1 and window commit counters from `hal/src/tpu/tpu.c` ([DSP fact 49](hw/gsm-l1-dsp.md)) |

What the network is told: GPRS multislot class 1, no EGPRS, no GEA, A5/1 only
([hw/radio-capabilities.md](hw/radio-capabilities.md) has the stock's claims).

## Cell access and mobility

- **Bands.** GSM 900, DCS 1800 and PCS 1900, as in the [stock](hw/gsm-layer3.md#choosing-a-network).
  Layer 23 applies the band mask of EELITE 299 before scanning; without the block the default 0x1B
  applies. GSM 850 needs an explicit bit there
  ([loaders](hw/gsm-l1-calibration.md#band-mask-on-s75-s68-and-e71)) and its power table, EELITE 230. Of
  the dumps in hand only the S66's has both, and no GSM 900.
  `osmocom.bands` compares the frequency map with the classmarks for every mask. The packet
  capability has the serving band as its full entry and the other searched ones after it
  (`osmocom.gmm_capability`).
- **Random access.** Non-combined cells allow all 51 frames; combined cells T3 4–5, 14–36 and 45–46
  ([TS 45.002 §7](https://www.etsi.org/deliver/etsi_ts/145000_145099/145002/17.00.00_60/ts_145002v170000p.pdf)).
- **Access classes.** Classes 11 to 15 count only where the
  [stock](hw/gsm-layer3.md#access-to-a-cell) lets them. An emergency call needs the cell's bit 10, or
  such a class.
- **No answer to a request.** After the last burst the phone waits 0.5 to 2.5 s, by the cell's
  Tx-integer (T3126). Then it takes another suitable cell if it knows one, as the
  [stock](hw/gsm-layer3.md#access-to-a-cell), and doesn't come back for 15 s. Without one it stays.
  A location update is repeated after 4 s on the cell it is on then.
- **Assignment.** Fixed and hopping SDCCH, TCH/F and PDCH, with timed frequency changes. The commands
  for an assignment and a handover may give the carriers as a mobile allocation, a frequency list, its
  short form or a channel sequence. Common channels stay on the BCCH carrier. `test_hopping` checks the
  hopping sequence against libosmocore. No live hopping cell has been available.
- **A channel change that fails** is reported on the old channel with
  [the stock's causes](hw/gsm-layer3.md#changing-the-dedicated-channel). A command's cipher setting
  takes effect with the new channel. Host test: `osmocom.rr`.
- **Handover** between SDCCHs and full-rate TCHs of two cells, as [the stock](hw/gsm-layer3.md#handover)
  does it: the link is suspended, layer 1 leaves the channel, finds the new cell within 4 s and starts
  the channel there with access bursts. Synchronised, non-synchronised and pre-synchronised handovers
  are carried out, a pseudo-synchronised one is refused. If the cell isn't found, nobody answers the
  access (T3124) or the link isn't resumed, the phone goes back to the old channel without another
  search and reports HANDOVER FAILURE there. A hang-up on the way ends the connection. If the old channel
  is gone too, [the radio link is lost](#a-lost-radio-link).
  After the call the phone chooses its cell among the last one's neighbours and that cell itself.
  Host tests: `platform.test_l1_handover` (every burst against the frames of two simulated cells),
  `osmocom.rr`, `osmocom.handover_link` (with the real LAPDm).
- **SDCCH release** sends BB_OFF once before the common channel is read; a TCH release uses IDLE.
- **Leaving idle.** When RR leaves idle during a neighbour search, the pending neighbour is cleared
  and either sync result returns to the serving cell (`mobile-leave-idle-neighbour.patch`,
  `osmocom.cs_leave_idle`). Without this the Immediate Assignment is discarded and the request ends
  with cause 47.
- **Measurement reports.** FULL and SUB quality use speech, FACCH and SACCH errors; up to six
  permitted neighbours with known BSIC are ranked ([DSP facts 55–58](hw/gsm-l1-dsp.md)). Layer 1 adds
  DTX-USED when it left out bursts of silence, which it does where the cell's options allow it
  ([DSP fact 68](hw/gsm-l1-dsp.md)). On a traffic channel layer 1 reads the neighbours' BSICs in the
  idle frames [as the stock does](hw/gsm-l1.md#neighbours-during-a-call-on-el71); until a cell's turn has
  come, the BSIC read in idle mode counts, for 30 s. Three searches in vain take a cell out of the
  reports (`platform.test_l1_neighbour`, `osmocom.cs_leave_idle`). A complete consistent SI5 allocation replaces the idle neighbour list during a dedicated channel.

### Loss of the serving cell

A phone that can no longer decode its own paging block selects a cell again: the counter starts at 90
divided by the paging period, a bad block takes 4 off and a good one gives 1 back, [as in the
stock](hw/gsm-layer3.md#loss-of-the-cell). With paging every 9 multiframes that is the third lost block
in a row, about 6 s (`l1ctl-paging-loss.patch`, `osmocom.paging_loss`).

### Idle cell reselection

It follows the [stock calculation](hw/gsm-l1.md#idle-neighbour-ranking-on-el71): positive C1, signed
C2 offsets, a 620-second age limit. Each of the six strongest neighbours has an age and a winning
streak; the required streak is the larger of four and 25 divided by the paging period. Hysteresis
applies across location areas. On combined cells layer 1 looks for a same-band neighbour's FCCH
between scheduled jobs, at T3 20–22, without leaving the serving cell
([stock timing](hw/gsm-l1.md#idle-synchronisation-between-scheduled-jobs-on-el71)); a request expires
after 408 frames, and two misses put the neighbour on a 30-second retry timer. Cross-band searches
and non-combined cells use the regular search, which leaves the serving cell. The emulator gives each
phone [one downlink](emu-gaps/2026-12-16-gsm-neighbour-downlink.md), so a real reselection has not
been seen.

### A better cell during a transfer

On the packet channel layer 1 measures the serving cell and the neighbours in turn, one carrier a frame, as
[the stock does](hw/gsm-l1.md#another-cell-during-a-packet-transfer-on-el71), and reports the means every
52-multiframe. The comparison runs about once a second, only with neighbours whose system information was
read in idle. The idle frames of the channel read the neighbours' BSICs, as in a call: a neighbour with
another BSIC than in idle, or not found in three searches, is no candidate, and a changed one is read again
after the transfer. After 5 s of a better cell (CELL_RESELECT_HYSTERESIS counts for every cell while the packet
service is READY), or of the serving cell's C1 below zero, the phone leaves the channel and selects the
cell. The packets waiting go on there after the cell or routing area update. A network that moves its phones
itself (NETWORK_CONTROL_ORDER 2) is left only after 10 s of C1 below zero. The new cell's system information
is read before the phone camps on it, so a wrong neighbour costs an interruption and nothing else.

Not done: PACKET CELL CHANGE NOTIFICATION, PACKET CELL CHANGE ORDER, PACKET MEASUREMENT ORDER and packet
measurement reports. Host tests: `osmocom.network_search`, `platform.test_l1_tx_orders`, `platform.test_l1_neighbour_packet`.

### The timing advance during a transfer

The network's messages set it. A network that gives a timing advance index gets an access burst every 416 frames
(1.9 s) on the PTCCH and answers there with the advance, [as in the
stock](hw/gsm-l1-dsp.md#continuous-timing-advance-on-el71). Host tests: `platform.test_l1_ptcch`,
`platform.test_l1_tx_orders`, `osmocom.packet_ta_*`.

### Registering and choosing a network

The values are [the stock's](hw/gsm-layer3.md). Host tests: `osmocom.mm`, `osmocom.network_search`.

- **Failed location updates.** Three retries after 15 s each, then one search for all networks. After
  that the phone tries again on another cell or when T3212 ends. A call or SMS of the user also
  starts a new attempt and waits for its result: it goes on after a success and ends with cause 21
  otherwise. What is asked for during an update, or while a channel is set up or released, waits too.
- **Refused areas.** Reject causes 12, 13 and 15 bar the area. 13 and 15 keep the TMSI, area and key.
- **Without a cell** the phone rests 30 s between two searches of all bands and sleeps meanwhile
  ([sleep.md](sleep.md#without-a-cell)). The stock's fast search (10 s) doesn't exist here.
- **Refused areas are forgotten** every 12 hours, all at once, those for packet data as well.
- **Known channels.** A start looks first on the channels where the last four networks were found, then on
  all bands. They are kept in `/data/fw89var/telephony/1.ba`, written when the phone or GSM is switched off
  and only if they changed: once or twice a day, never while the phone just runs. After a pulled battery
  the older list serves. The stock saves its list at the same time. Host tests: `telephony.channels`,
  `osmocom.network_search`; emulator test `network-choice`.
- **A better network** is searched for after 2 minutes, then at the SIM's interval: the home network in
  its country, elsewhere the ones that the SIM's lists prefer there.
- **Order.** Last network, its equivalents, home network, the SIM's lists, others. Cells of equivalent
  networks count as the network's own. The list comes from LOCATION UPDATING ACCEPT only and is lost at
  switch-off; the stock also reads it from the GPRS accepts and saves it.

- **By hand** (`port/inproc/l23_network.c`, `include/siegsm/l23/osmo_l23_network.h`;
  `services/telephony/src/network.c` gives it to Settings, [stock](hw/gsm-layer3.md#choosing-the-network-by-hand)).
  The search leaves the network, a data transfer ends, and there are no calls until it is over; it is
  refused during a call. A channel that isn't released yet after a call, a location update or a message
  delays it by up to 15 s, then it is refused too. A choice makes the phone try that network, also one that refused the
  SIM before, for up to 3 minutes. It counts when the network registers the phone.
- **Nothing leaves the phone without a network.** The phone goes back to the way and the network it had
  when the search finds nothing (or takes 5 minutes), when it is cancelled, when nobody chooses for 3
  minutes, and when the chosen network isn't there, doesn't answer or refuses. A phone that was on
  automatic is on automatic again.
- **A network chosen by hand stays** when it goes out of coverage: the phone looks for it again as for any
  other. When it refuses the phone later, or a start finds a SIM without a last network, the phone changes
  to automatic. `both.cfg` keeps the way, `network-selection-mode auto` or `manual`, and is written only
  when that changes; the network is the SIM's last one, as in the stock. Console: `telephony: network
  choice manual|automatic, <state>, <n> found`. Host tests: `osmocom.network_search`,
  `telephony.network`, `ui.phone`; emulator test: `test/emu/network_choice_test.py`.

### The network's name

`port/inproc/l23_names.c` takes it from the first source that has one, in the
[stock's order](hw/stock-sim.md#5-operator-name) (host tests `osmocom.sim_files`,
`osmocom.registration`):

1. the SIM's service provider name (EF-SPN), when registered at home and the file asks for no other
   name beside it;
2. the SIM's list of names (EF-PNN) as EF-OPL picks one for the network and the area, then for the
   network alone; at home without EF-OPL its first name;
3. the name that the network sent in MM or GMM INFORMATION, kept for the last four networks;
4. the CPHS names (6F14, 6F18) at home, when the SIM has no EF-SPN;
5. Osmocom's table of networks, but not for the test networks of MCC 001;
6. MCC-MNC.

The idle screen shows it whole: up to 24 characters, and from 19 on the short name, if the source has
one. Below it, while registered, is the SIM's service provider (EF-SPN) when the file asks for both
names or the network isn't the SIM's own; FW89 leaves it out when it is the same text. As in the
stock, SIMs of 214-04, 262-13 and 262-14 show only their provider on the network that stands for their
own (214-01, 262-03). `fw89_network_name()` gives apps both; `fw89_status.operator` keeps 16 bytes, in
which a longer name gives way to the short one or is cut.

### SIM network lists

The preferred and forbidden lists follow the [EL71](hw/sim.md#preferred-and-forbidden-networks): user
and operator lists with access technology before the legacy selector; GSM or unspecified technology
accepted; empty slots skipped; a present list without eligible entries suppresses the legacy one. A
two-digit MNC matches the first two digits, with an implied third zero for MCC 310–316. The home
network comes from the IMSI and is never put in the forbidden list. Twelve forbidden entries are kept
in memory and the last four are written to EF-FPLMN. Host tests: `osmocom.sim_plmn`,
`osmocom.registration`.

A card is refused only when its IMSI (6F07) cannot be read, [as by the stock](hw/sim.md) (fact 26).
Without 2FE2, 6F7E or 6F53 the phone registers: the location update and the GPRS attach then start
without a valid area. 6F52 and 6F53 are written only on a card where they could be read.

### Receive-only registration

When the phone may not transmit (`telephony: transmit …`: the build's
[`fw89 radio tx off`](debug-console.md), no IMEI, or no usable transmit calibration),
location updating is off. The stack then clears the pending update, stops T3212 and enters limited service
directly, without touching the forbidden list, and no packet attach is tried. It still finds cells
and reads system information and the SIM. Host test: `osmocom.mm_disabled`.

### Registration during a call

During call setup, speech, SMS and channel release, MM clears its idle substate.
FW89 uses the last confirmed normal service and the SIM's registered location until
the cell is selected again. This keeps the network name and registration visible
and lets SMS ask for a second MM connection during speech. A pending or failed
location update, limited service, shutdown or an invalid SIM location cannot grant
registration this way. A new network search reports its own state.

## Calls and ciphering

- **Ciphering.** A5/1. The key goes to the DSP in one CIPH_KEY command; channel commands keep
  0xFFFF, and the third frame word must carry `T1 = (FN / 1326) mod 2048`
  ([DSP facts 44–45](hw/gsm-l1-dsp.md)). A5/2 is never offered (3GPP TS 43.020 forbids it). A5/3 is
  not offered, because layer 1's key layout for it is unverified.
- **Traffic channels.** TCH/F uses the DSP's TCH_26 command, CHT 1 for FR and 2 for EFR; TCH/H uses
  CHT 9 with the subchannel in PAR3. The TPU frame is moved onto the timeslot with the stock's
  correction, so every window keeps its timeslot-0 position ([L1 fact 23](hw/gsm-l1.md)). Speech
  stays in the DSP; audiod runs the stock handset profile on an active call
  ([hw/audio-scripts.md](hw/audio-scripts.md) facts 48, 49 and 60). AMR is disabled.
- **Lost signalling frames.** On a traffic channel LAPDm repeats a frame after the
  [stock's time](hw/gsm-layer3.md#the-signalling-link) plus 60 ms, because its timer starts when the
  frame is queued: 220 ms on FACCH/F, 260 ms on FACCH/H. On an SDCCH it stays 1 s.
  After the last unanswered poll, LAPDm reports T200 expiry and stops its timer. If the
  link is still in timer recovery, RR releases it locally. Otherwise a disconnect could
  wait indefinitely even while SACCH reports continue. A failed SMS link releases only
  SAPI 3. Setup and disconnect have their own release messages (test `osmocom.rr`).
- **FACCH.** A queued block waits for the [stock's preparation
  frames](hw/gsm-l1.md#uplink-facch-timing-on-el71); the idle buffer is primed and restored
  ([facts](hw/gsm-l1.md#idle-facch-buffer-on-el71)); speech-only opportunities are acknowledged
  without delivering a block ([facts](hw/gsm-l1.md#facch-result-acknowledgement)).
- **SACCH.** Orders are taken from valid downlink headers, applied at the
  [stock's times](hw/gsm-l1.md#sacch-power-and-timing-orders-on-el71). Layer 1 signals each complete
  measurement period (104 frames, 480 ms) to RR, with RR's one-second timer as the fallback. SACCH
  holds a second block for SAPI 3 behind a queued report; a newer report replaces an unsent one.
- **Caller ID, DTMF, hold and resume** go through MNCC.
- **Data and fax calls** are refused with cause 88, incompatible destination; the phone does not ring.
- **END** frees the phone at once: DISCONNECT goes out, and the call is over for the user. The next number,
  an emergency number too, sends RELEASE for the old call and uses the same channel. Without one the
  timers below close the channel. What the network still says about the old call isn't taken for the
  new one. The same holds for a call that was refused.
- **A changed call.** The network's MODIFY is answered with MODIFY REJECT, cause 58, and the call goes on.
- **No answer from the network.** The call ends 30 s after CALL PROCEEDING without ringing, unless the
  network says that it plays its own tones or an announcement. The call screen ends at the first
  timer; DISCONNECT, RELEASE and its one repeat go on without it. Timers:
  [the stock's](hw/gsm-layer3.md#calls).

### Call waiting

There is a foreground call and a second call, each with its own MNCC reference. A second offer is
accepted only when the first call is active or held; a third gets busy. Answering first asks for HOLD
and waits for its confirmation; a rejected hold or a withdrawn offer cancels the answer. Swap holds
the active leg before retrieving the other. When one leg ends, the other and its caller ID stay.

While the only call is held and no HOLD or RETRIEVE waits, a second number can be dialled
(`DIALING_HELD`, `ALERTING_HELD`, then `TWO`); in any other state a dial is `-EBUSY`. When the second
call ends before it was answered, the state is `HELD` again and its cause says why, until the call
goes on. Fixed dialling and the emergency numbers apply as to a first call; without service nothing
is dialled beside a held call.

A HOLD or RETRIEVE that gets no answer for 10 s is given up: the calls stay as the network last
confirmed them, and the next request goes out. A swap has one limit for both of its steps. Key tones
without an answer for 10 s drop the keys that wait. The limits are the
[stock's](hw/stock-sms-ussd.md). The call screen says after 5 s without a change that a hold, swap or
resume didn't work, also when the network refused it.

### Joining calls

With one active and one held call, `fw89_telephony_join()` sends BuildMPTY over the active call's
FACILITY and checks the call reference and invoke ID of the answer. An error, a reject or 7 seconds
without an answer leaves the calls separate. End clears both legs.

### The network's announcement

A DISCONNECT with progress indicator 8 leaves the call `ACTIVE` with the network's cause, so its audio
stays open and the call screen says *Call ending*. End sends RELEASE; the network's RELEASE ends it
too; there is no time limit of the phone's own. Without a speech channel, on hold, in a conference or
after the phone's own DISCONNECT the call is released at once. All of this is
[the stock's](hw/gsm-call.md#disconnect-with-an-announcement). A call with a second caller waiting is
released at once as well, so that the second one rings. Answering a caller who comes during the
announcement releases the old call.

### A lost radio link

A call whose radio link fails is taken up again as [the stock](hw/gsm-layer3.md#call-re-establishment)
does it. The link has failed when the radio link counter of the SACCH is at its end, when layer 2 gives
up, or when a failed assignment or handover finds its old channel gone as well.

- The phone looks for a cell for up to 18 s: the last one and its neighbours, the strongest first, six
  at most, of the same network and with call re-establishment allowed. There it sends CM
  RE-ESTABLISHMENT REQUEST and waits up to 15 s for the answer.
- When the network accepts, the calls go on as they were, held ones too. They end with cause 47 when
  there is no such cell, when the network refuses or doesn't answer, or when the channel request fails.
  The phone then looks for service as after any loss of the cell.
- Only connected calls wait. One that is being dialled, offered or ended is over, and so are SMS and
  supplementary services on the connection. A connection that the network released isn't taken up again.
- Meanwhile the state is `TELEPHONY_CALL_LOST` (`FW89_CALL_LOST`): the sound path is closed, the UI
  sounds the "call dropped" tone and vibrates, keypad tones, hold, joining and a second number are
  refused, and END ends every call. In the call lists it stays one call with its whole time; a second
  caller who wasn't answered yet is a missed one. A log has `telephony: call lost its radio link`, then `telephony: call re-established` or
  the call's end.

Host tests: `osmocom.reestablish` (MM, CC, the call list and the port with the network's messages, through
every way out), `osmocom.rr`, `osmocom.network_search` (the choice of the cell).

### Emergency dialling

The dialler uses layer23's emergency setup for exactly 112 and 911, up to five records of EF-ECC on
the SIM and the two records of device block 0x4A. A number must match in full; malformed records are
ignored. The SIM's list is cleared when the card goes; a queued request is dropped if its
classification changed.

Without registration such a call is possible on any cell that the phone camps on, whatever the reason:
limited service, a refused location update, or a card that the network has refused (reject causes 2, 3
and 6). When no card answers, or the card failed, the numbers are the device records and the EL71's
defaults (000, 08, 110, 112, 118, 119, 911, 999). The request then names the phone by its IMEI.
Classification: [hw/gsm-call.md](hw/gsm-call.md#emergency-number-recognition).

**No emergency calls are possible while the SIM waits for its PIN or is blocked**, while GSM is off,
or before a cell is found. The first is a decided limit, not a defect. Tests use a mock MNCC handler;
no emergency call was ever placed.

## Packet service

### Access point

Settings → SIM and network keeps a name, a user and a password (`access_point` of the telephony
settings; `include/siegsm/l23/osmo_l23_apn.h`). Without them the name is `both.cfg`'s, `internet` in the
default. FW89 has no table of the networks' access points.

- A change ends a running session, and the next one starts a second later with the new values. A network
  that refused the former access point for good is asked again.
- A user or a password goes out as PAP in the protocol configuration options, after the question for the
  DNS servers, as in the [stock](hw/gsm-layer3.md#access-point-user-and-password). CHAP, which the stock has
  too, isn't used: no setting of the stock's own profiles is known that needs it.
- The name follows TS 23.003 9.1: letters, digits and hyphens in parts of up to 63 with dots between
  them. The password is never logged (`telephony: access point set 0`).

GPRS runs on one timeslot in each direction (multislot class 1), CS-1 to CS-4
([DSP facts 38–48](hw/gsm-l1-dsp.md)), without GPRS ciphering. The phone attaches once the SIM is
read and activates one IPv4 context on `fw89tun0`. The network assigns the address. The interface is
up only while the context is active.

- <a id="packet-retries"></a>**When an attach or a context fails** (`port/inproc/l23_gprs_retry.c`,
  `osmocom.packet_data_*`; TS 24.008 §4.7 and §6.1.3, with the stock's counts
  ([facts](hw/gsm-l1.md#gprs-attach-and-pdp-retries-on-el71))). Calls and SMS go on in every case.

  | What happened | What the phone does |
  |---|---|
  | No answer, or a refusal that is not final | An attach request goes out five times, 15 s apart; the next attach comes after 15 s, after five in a row after T3302 (the network's, or 12 min) with the IMSI. Another routing area ends the wait |
  | Congestion with T3346 | That time is waited out |
  | Causes 3, 6, 7, 8 | No packet service until the SIM changes or GSM is switched off and on |
  | Causes 11, 14; 12, 13, 15 | None in this network; in this location area. Forgotten after a day |
  | The network detaches the phone | Data goes off. "Re-attach required" attaches again at once, but a registration under 60 s counts as a failure; without a cause after T3302 |
  | A routing area update fails five times | The phone stays registered and tries again after T3302 or in another cell; data stops until an update is accepted |
  | It is refused for the area (13, 15) | The same, until the phone leaves the area |
  | It is refused otherwise | Data goes off, then as above |
  | The context is refused, unanswered or ended | Again after 1, 2, 4, 8, then every 12 min; at once, but only once, if the network asks for it (cause 39) |
  | Causes 8, 27, 28, 29, 32, 33, 50, 51, 66 | No context in this network until the SIM changes or GSM is switched off and on |

  A switched-off GSM or a removed SIM sends one detach request and waits for nothing. The pauses are
  timers of the stack; the phone sleeps between the paging blocks meanwhile, and the state line says
  `gmm idle`.
- <a id="packet-mobility"></a>**Moving** (`port/inproc/l23_gprs_area.c`, `gmm-mobility.patch`,
  [as the stock](hw/gsm-layer3.md#registration-for-packet-data)). Another routing area gets a routing
  area update with the foreign TLLI, another cell of the same one an LLC frame while the READY timer
  runs. During a call, or without normal service, the update waits. Data in both directions is held from the
  request until the accept.
- **Calls and data registered together.** Where the cell says network mode of operation I, a combined
  attach or update replaces MM's own location update, the periodic one too, and a combined detach its
  IMSI detach (`mobile-combined-update.patch`). MM waits 30 s for it, then registers itself and leaves
  GMM alone in this routing area; the stock waits through all of GMM's attempts. A refusal that counts
  for calls too is MM's as well.
- **The packet identity on the SIM** (`port/inproc/l23_gprs_sim.c`): the P-TMSI, its signature and the
  area in EF-LOCIGPRS, the packet key in EF-KcGPRS, each written when it changes. The next start
  attaches with them. The packet key is separate from the circuit-switched one.
  Tests: `osmocom.packet_data_*`, `osmocom.mm`.
- **Two-phase access.** The Packet Resource Request carries the serving band, the power class, A5/1
  and class 1 (`osmocom.packet_access`). An expired single-block grant is
  released, at once or on the next indication, and queued data asks again (`osmocom.rlcmac_sba_*`).
- <a id="one-phase-assignment"></a>**One-phase access.** The network doesn't know the class yet and
  can reserve four downlink slots; the driver uses the slot common to both directions
  ([PCU limitation](emu-gaps/2026-12-16-pcu-one-phase-reservation.md)).
- <a id="packet-access-retry"></a>**An access that fails.** An access is Max retrans + 1 channel
  requests, spaced by the cell's Tx-integer, then T3146 (TS 44.018 §3.5.2.1.2). Without an answer the
  next one starts after 13 s, as the stock pauses ([facts](hw/gsm-l1.md#failed-packet-access-on-el71));
  after an IMMEDIATE ASSIGNMENT REJECT after its wait indication. The second access in a row without an
  answer makes the phone leave for another suitable cell, if it knows one (`mobile-deaf-packet-cell.patch`,
  `osmocom.network_search`); if not, the pause follows again. Another cell ends the pause. Pages
  and downlink assignments are heard between the requests and in the pause, and no request goes out
  in a circuit connection. A block that is never acknowledged gets four accesses (TS 44.060 §7.1.4).
  An uplink assignment for EGPRS, which the phone doesn't ask for, counts as no answer.
  `rlcmac-access-retry.patch`, `rlcmac-egprs-assignment.patch`; `osmocom.grr`, `osmocom.packet_retry_*`,
  `osmocom.rlcmac_foreign*`.
- **An uplink TBF asked for in a PACKET DOWNLINK ACK/NACK.** The request waits for T3168, but only
  while the downlink TBF lasts: when it ends first (T3192), the access goes to the CCCH (TS 44.060
  §8.1.2.5, and the stock). Layer 1 drops an answer that misses its block and confirms it like a sent
  one; RLC/MAC isn't told, as in the stock ([facts](hw/gsm-l1.md#failed-packet-access-on-el71)).
- <a id="poll-answers-and-the-console"></a>**Poll answers and the console.** From the block with the
  poll, layer23 has 7 frames (32 ms) to hand over the answer. In that time it also carries the LLC
  frame of the block up to GMM and SM, with their log lines, and a full transmit buffer makes it wait
  for the UART, which runs at 115200 baud with or without a cable. The lines of the GPRS attach alone
  are 636 bytes in an image, 33 ms with a buffer of 256; hence `CONFIG_UART0_TXBUFSIZE=2048`.
- <a id="packet-reassignment"></a>**The network changes a transfer** with an assignment or PACKET TIMESLOT
  RECONFIGURE: other carriers, another timeslot, USF, TFI or coding, for one direction or both
  ([as the stock](hw/gsm-layer3.md#messages-that-change-or-end-a-transfer)). The change comes in the message's
  starting frame, or with the third block after it. Until then everything goes on as before, the poll in the
  message is answered on the old channel, and the timing advance, its index and the power wait too. No block
  that was prepared for the old channel, and no answer to a poll there, goes out after it. A message that
  can't be used as a whole changes nothing or ends the TBFs. The phone has one timeslot. Tests:
  `osmocom.packet_order_*`, `osmocom.packet_change_*`, `osmocom.packet_carriers`, `osmocom.l1_bridge`, `platform.test_l1_pdch_switch`.
- **The network ends a transfer** with PACKET TBF RELEASE or PACKET PDCH RELEASE. The phone stops at once, apart
  from the acknowledgement asked for; packets that wait ask for a new TBF. A normal release lets the packet that
  is being sent go out. After a PACKET ACCESS REJECT the next request waits for the time in the message; another
  cell ends the wait. An uplink TBF whose window of 64 blocks stays unacknowledged ends after 5 s. A cell where
  this keeps happening is left for another suitable one, as [N3102](hw/gsm-layer3.md#messages-that-change-or-end-a-transfer)
  counts it from the cell's PAN values (`rlcmac-n3102.patch`; `osmocom.packet_order_n3102_*`,
  `osmocom.circuit_access`).
- **Uplink data.** The allocated USF goes to the DSP before the first record
  ([facts](hw/gsm-l1-dsp.md#pdch-assignment-and-usf-changes-on-el71)). A staged record is kept until
  the DSP selects it and dropped when the allocation goes; control replies survive.
- <a id="packet-timing"></a>**Timing advance and power** of the packet channel are kept apart from a
  call's (`GSM_L1_PDCH_PARAM_REQ`, `platform.test_l1_tx_orders`). The advance comes from the IMMEDIATE
  ASSIGNMENT and then from every PACCH message that carries one: uplink and downlink assignment,
  uplink ack/nack, timeslot reconfigure, power control/timing advance (`osmocom.packet_ta_*`). A timing
  advance index ends with its TBF. While there is no valid
  one, as after a downlink assignment whose TA_VALID is 0, no block goes out (TS 44.060 §7.2), only
  access bursts; the stock gates its bursts the same way (A0BAF780). The log prints each change:
  `telephony: gprs ta <n> pcl <n>`, with −1 for no advance, and `telephony: gprs alpha <n>`.
- **The control acknowledgement** goes out as the cell asks (SI13's CONTROL_ACK_TYPE, or a PACKET
  POLLING REQUEST's own): a block, or four access bursts of 8 or 11 bits without a timing advance,
  from which the network measures it ([DSP fact 62](hw/gsm-l1-dsp.md)). A downlink IMMEDIATE
  ASSIGNMENT's POLLING bit is answered at its starting time and ignored without one (TS 44.018
  §3.5.3.1.2). `rlcmac-control-ack.patch`; `osmocom.packet_ack_*`, `platform.test_l1_tx_orders`.
- **The packet channel's power** follows α and Γ from the filtered level of the serving cell and
  never exceeds MS_TXPWR_MAX_CCH ([rule](hw/gsm-l1-calibration.md#packet-uplink-power)). Without α or
  a calibrated level it is MS_TXPWR_MAX_CCH. `rlcmac-power-control.patch`, `platform.test_l1_pktpwr`.
- **A downlink TBF during the access** aborts it (TS 44.018 §3.5.2.1.2) and frees the waiting uplink
  TBF (`rlcmac-dl-ass-aborts-access.patch`, `osmocom.rlcmac_dl_ass_access`). A packet channel request
  still waiting for its slot is dropped when a packet channel starts (`telephony: rach fn N dropped`).
- **A layer 1 reset during another** joins it: the stack asks for two and then the search, and
  running both lost the search's answer.
- **SNDCP's N201-U is capped at 240** (`port/inproc/l23_pdp.c`). It answered an emulator limit that
  is fixed upstream; it costs extra segments and is otherwise harmless.
- After a packet channel's release the camped cell's system information is replayed to the packet
  FSM, which refuses an AGCH assignment until the cell counts as usable again.

### Calls while packet data is on

A call, SMS, code or location update of the phone's own ends the packet channel at once, before its
first channel request, and queued packets wait until it is over
([as the stock](hw/gsm-layer3.md#a-circuit-connection-and-packet-data)). The part of a packet that was
on its way is lost; the application's protocol repeats it. The phone tells the network with a GPRS
SUSPENSION REQUEST. When the CHANNEL RELEASE doesn't say that the network has resumed the service, a
routing area update follows. Tests: `osmocom.circuit_access`, `osmocom.packet_retry_leave`,
`osmocom.packet_data_suspended`, `osmocom.rr`.

### Circuit paging while a packet channel is active

A circuit page on the PACCH ([TS 44.060 §6.1.4](https://www.etsi.org/deliver/etsi_ts/144000_144099/144060/10.13.00_60/ts_144060v101300p.pdf#page=70))
that matches the subscriber goes to MM at once. SieGSM drains the scheduled poll replies, releases
both directions (at most 100 frames later) and holds queued packet data while the circuit connection
is pending or active. On the first serving block the subscriber, location and cell are checked again
before RR starts the access; a page older than five seconds is dropped. Tests:
`osmocom.packet_page`, `osmocom.rlcmac_circuit_page`, `gsmnet_access.py --page el71|s75`.

## Messages

The mailbox, delivery reports, the SIM's messages and Copy to SIM are in [sms-dat.md](sms-dat.md);
the UI in [ui/README.md](ui/README.md#messages).

- Text goes out on SAPI 3 with the service centre from EF-SMSP or the configuration. One part holds
  160 GSM septets (escapes count) or 70 UCS-2 characters; with a 16-bit reference a part holds 152 or
  66. At most 480 UTF-8 bytes and eight parts; received texts are joined up to [2,047 bytes](sms-dat.md).
- `fw89_sms_send` permits one part. Messages uses `fw89_sms_parts` and `fw89_sms_submit`, or
  `fw89_sms_submit_report`, and sends no more parts than the user confirmed.
- Each RP-ACK permits the next part. The connection of the part before stays open until the next
  part's CP-DATA has taken its place, five seconds at most, as in the [stock](hw/stock-sms-ussd.md)
  (`mobile-sms-send.patch`). **Sent** means the service centre acknowledged every part, not that the
  recipient has the text.
- A part that fails is sent up to twice more at once, with the same TP-MR and marked as a repeat
  (TP-RD), so that the centre can drop doubles; its "duplicate" (TP-FCS C5) then counts as sent. The
  causes that no repeat helps (1, 8, 10, 21, 28, 30, 95–97, 99) end it at once. A message that got no
  answer at all ends with cause 41. After a restart nothing is sent again.
- The validity period is the SIM's (EF-SMSP), or the longest; the saved copy has the same one. The
  message reference goes on from the SIM's EF-SMSS, or without one from the setting `sms_reference`.
- The IMEISV has FW89's own version, major and minor, as its two digits (`platform/version.h`).
- An incoming text is stored before it is acknowledged; a full mailbox answers "memory capacity
  exceeded", which `telephony_sms_held` and `TELEPHONY_EVT_SMS` with the id 0 tell the UI. Any other
  failure, a full `/data` too, answers cause 111 and the network sends the text again.
  `TELEPHONY_EVT_SMS_LOST` tells the UI once, and not again before a message was saved. The first
  delete that makes room is reported to the network (RP-SMMA, `osmo_l23_sms_memory_available`) as soon
  as there is service, and the network then sends what it held back. An alphanumeric sender is a display name and can't be replied to.
- A long message is told (`TELEPHONY_EVT_SMS`) once, when its last part is here, as on the stock. Of one whose
  rest doesn't come, a part is told 60 s after the last that came, once; the stock never tells of it. Parts
  follow each other within some 10 s, also on a call's slow channel, and what the network sends again
  takes minutes. All parts are in the mailbox from the start, and the rest completes the message whenever it
  comes. The parts not told yet are in `/data/fw89var/sms/untold` (their digests), so that a restart in that
  minute doesn't lose the notice; the file is there only while a part waits.
- A long class 0 message is put together in RAM (up to eight parts) and shown whole. After 60 s, or when another
  one comes, it is shown with `…` for what is missing. What doesn't fit in 480 bytes is cut.
- Debug console: `fw89 sms send NUMBER WORD`, `send2` (up to two parts), `send-report`, `get INDEX`
  (newest first, from 0), `sim N` (raw record, from 1), `sim-view N` (joined, from 0). They print
  numbers and texts: keep such logs private. The built-in cell can't carry SMS.

## USSD

The phone's own requests go out as the user typed them, with a limit of 60 s for the answer. A network
that knows only the USSD of phase 1 (it releases with cause 29 or rejects the operation as unknown) gets
the same code once more in that form, in a new transaction and with another 60 s. What the network
starts is answered in `port/inproc/l23_ussd.c`, as the [stock](hw/stock-sms-ussd.md) does
(host tests `osmocom.ussd`, `telephony.ussd`, `ui.ussd`):

- A **notification** is confirmed at once and shown. A **request** waits for the user without a
  limit. After either answer the network has 60 s for its next step, a further text included; then
  the phone sends RELEASE COMPLETE.
- Answers are in the GSM alphabet with DCS 0F, 182 septets at most.
- One session at a time: another gets the error "USSD busy". A text in an alphabet that can't be
  shown gets "unknown alphabet". A component that isn't well formed, or another operation, gets a
  REJECT in RELEASE COMPLETE. For an unknown operation that is TS 24.080's own code (81/1), where the
  stock sends 81/2. A FACILITY while the user still writes ends the session with cause 98.
- Such a session has the bit `TELEPHONY_USSD_NETWORK` in its id. The UI shows it; apps don't see it.

## SIM information

Developer → SIM card ([ui/README.md](ui/README.md), `apps/developer/sim*.c`) tells what the phone
knows of the card and how the line has worked since the switch-on.

**The record.** SieGSM's `platform/sim/sim_info.c` (`siegsm/sim_info.h`) is fed by `card.c` at the
end of each exchange, in the thread that made it: nothing is added to the interrupt, nothing goes to
the card for it and nothing is written to flash. It follows the SELECTs as the card does, so an answer
to a READ, an UPDATE or a STATUS is put where it belongs, whoever asked. About 1.3 KiB of RAM hold:

- the files ICCID, IMSI, Phase, SST, SPN, LP, AD, PLMNsel, PLMNwAcT, FPLMN and HPLMN, and of LOCI and
  LOCIGPRS the area and the status. The TMSI and P-TMSI bytes, Kc, Ki and the PINs' digits are never
  copied. Another card's ICCID clears all of it;
- the PINs' and PUKs' tries, whether fixed and barred dialling are on (EF-ADN and EF-BDN
  invalidated or not), and a USIM application in EF-DIR;
- how many records of ADN, SMS, MSISDN, SDN, LND and FDN are in use, whoever read them: a message by
  its status byte (03 is an unread one), an entry if it has a name or a number;
- the counters, 20 kinds of status words other than success with the command and the file they
  followed, and the last 16 failures with their time.

**An error** is a command without an answer, or a line out of step. `card.c` resets the card and
repeats it: *repeated successfully* means that this worked, *not repaired* that the caller got the
error. The card is switched off for the second and counts as lost until it starts again. Parity errors are repeated
by the sender within the byte and are only counted. A missing file (94 04) is an answer, not an error.

**Reading.** The stack reads what it needs at the start. The screen asks for what is still missing,
and *Read again* for all of it, through `telephony_sim_look()` (`telephony/sim_info.h`):
`l23_look.c` queues one file or record at a time in the queue of all SIM jobs and the next when that
is answered, so another user waits for one of them at most. It holds back while the phone registers
or has a connection, ends with a call, and is refused during one, with GSM off and without a card.
Before the PIN is given it reads only what every card tells without: ICCID, DIR, Phase, LP, AD and
SPN.

The RAM image of the SGOLD phones has no telephony, and there the page says that the card isn't used.

**The card's numbers.** The ICCID and the IMSI are on the screen and in a file saved with numbers,
nowhere else: the stack's own log lines leave them out too (`mobile-number-log*.patch`).

**Not shown**, because nothing in FW89 knows it: a provider lock of the phone. The supply is always
2.9 V and the clock 3.25 MHz ([hw/sim.md](hw/sim.md) facts 4, 11 and 15), so a card that takes
only 1.8 V can't be told from one with a bad contact.

Tests: `platform.test_sim_info`, `osmocom.sim_files` and `osmocom.detach` (the record, the reading),
`apps.sim_decode` (ATR, services, status words, the judgement), `ui.developer.*`, and `sim-info` in the emulator
(`test/emu/sim_info_test.py`).

### Packet system information and attach errors

On a cell without PBCCH, Packet SI 13 on PACCH updates the same cell options, T3168,
T3192 and power parameters as SI 13 on BCCH. After five unanswered attach attempts the
local failure is reported as network failure (17). A received ATTACH REJECT keeps the
network's cause.

## SIM Toolkit

`third_party/siegsm/src/stk.c` talks to the card as the [stock](hw/stock-sim.md#6-sim-toolkit) does;
`services/telephony/src/toolkit.c` gives it a thread while there is something to do, because a card may
work for seconds (host tests `platform.test_stk`, `osmocom.sms_rp`, `telephony.toolkit`; emulator test
`sim-menu`).

- **Menu:** a worker selects an item or acknowledges a displayed text. Only one request
  per menu can be in flight. A successful selection with no proactive command (90 00)
  shows *Done*. The worker retains the menu until the exchange ends if the user leaves.
- **Profile:** a phase 2+ card gets TERMINAL PROFILE once after each start, also after a reset that
  [repaired a lost answer](hw/sim.md). It names only what is done: the menu, texts, polls and messages
  for the card, and REFRESH. No call control.
- **Commands:** 91 xx after any command leads to FETCH. SET UP MENU, DISPLAY TEXT, MORE TIME, POLL
  INTERVAL, POLLING OFF and REFRESH are done, any other is refused, and each gets one TERMINAL RESPONSE. After 32
  in a row the rest waits for the card's next answer. The menu is kept for the SIM menu app. A text
  outside the menu is shown like a class 0 message, from "SIM", and answered at once.
- **Polls:** STATUS goes out only while a card asks for it, every 5 to 255 s as it asks. The stock polls
  every 27 s anyway, so it never uses a longer interval.
- **Messages for the card** (SMS-PP data download): with service 26, PID 7F or 7C and class 2 a message
  goes to the card in an ENVELOPE and is neither stored nor shown. The network's answer waits for the
  card's: RP-ACK or RP-ERROR, with its data in an SMS-DELIVER-REPORT. Without the service it is an
  ordinary message.
- **REFRESH** tells that the card's files changed, by an operator's update for example. For the kinds 0 to 3
  the phone leaves the network, reads the whole card again and registers, a few seconds without service. The card
  isn't reset, so nobody is asked for a PIN and no try is used. It waits for a card that is still being
  read. During a call it is refused (20 02), as in the stock. A reset (kind 4) is
  [not done](stock-differences.md).

## Cell broadcast

`fw89_broadcast_subscribe` (service: `telephony_broadcast_subscribe`) replaces the session's list of
up to eight topics; none switches reception off. `fw89_broadcast_topics` reads the list,
`fw89_broadcast_read` one page of the latest complete message, from page 1 (`-ENOENT`: none).
Subscriptions and texts live in memory only, apart from SMS. Console: `fw89 cbch subscribe 50`,
`cbch read 1`, `cbch off`.

- GSM-7 and UCS-2. One message is assembled while the latest complete one stays readable. A changed
  cell identity, location area, SI4 channel or list, or radio off, clears it; a search only drops
  the unfinished one.
- Only an idle phone receives it. Paging, access, dedicated and packet service come first.
- The four blocks of a page start at FN 8, 59, 110 and 161 mod 408 on SDCCH/8. After a missing,
  invalid, duplicate or unwanted block the rest of that 408-frame period is skipped
  ([facts](hw/gsm-l1.md#cbch-early-completion-on-el71)); a valid unwanted header also skips the
  message's remaining pages, up to 14 ([facts](hw/gsm-l1.md#whole-page-skips-and-schedule-messages-on-el71)).

### Cell broadcast on the combined channel

CBCH on TN0, SDCCH/4 subchannel 2, on the serving carrier
([schedule](hw/gsm-l1.md#layer-1-receive-schedule)).

### Cell broadcast on SDCCH/8

Subchannel 2 on TN1–3 of the serving carrier, not hopping. The frame is shifted for the four bursts
and then restored ([facts](hw/gsm-l1.md#cbch-slot-correction-on-el71)). When SI3 reserves no block
for access grants, layer23 sends layer 1 the paging period and a mask of multiframes in which normal
or extended paging must not be overlapped ([facts](hw/gsm-l1.md#paging-overlap-with-cbch-on-el71)).
An unknown group, an inconsistent SI3, a GMM procedure, the READY timer or a pending page keeps the
block for paging.

## When memory runs out

The stack shares the firmware's heap. When an app takes all of it, the stack's allocations fail
during whatever it is doing. Osmocom asserts on many failed allocations, which ends the stack's
thread (`telephony: the app exited`) until a restart; other sites would dereference NULL and stop
the firmware. There are about 500 such sites in four projects, too many to patch one by one. So the
stack has its own allocator (`third_party/siegsm/third_party/osmocom/port/osmo_mem.c`), which every
talloc and msgb object goes through:

- The heap is tried first. If it fails, a request of up to 5 KiB (`OSMO_MEM_SMALL`) is served from a
  reserve taken at telephony's start (`STACK_RESERVE`, 48 KiB, `services/telephony/src/telephony.c`).
  A 4 KiB LLC frame, every msgb, FSM, timer and LAPDm buffer fits under the cap.
- A larger request fails at once: an RLC/MAC TBF's block store (14 KB) and the decoded downlink
  control block (124 KB). Their callers refuse the TBF or drop the block (`rlcmac-alloc-fail.patch`);
  the LLC, SNDCP and TUN paths drop the frame (`llc-alloc-fail.patch`, `sndcp-alloc-fail.patch`,
  `modem-tun-alloc.patch`). That is a frame the radio lost: GMM's and SM's timers repeat.
- While memory is short, TUN input is dropped and the queue towards the TUN is capped at 8 packets.
  Once three quarters of the reserve is used and the heap has no 5 KiB block, layer 1's data
  indications are dropped (`shed=` in the report).
- Each episode is logged once: `telephony: memory short, on the reserve (...)`, `telephony: memory
  short, N refused (...)`, `telephony: memory back (reserve peak ...)` after 10 s without a failure.
  `fw89 telephony report` prints `telephony: memory reserve= used= peak= served= refused= episodes=
  short=`.

The peak with the whole heap taken during an attach is about 15 KiB. The attach fails while the heap
is empty and succeeds after `fw89 heap release`. A long exhaustion with heavy downlink traffic could
still use the reserve up; a small request then fails as without it. Tests:
`telephony_oom.py` (check.sh `telephony-oom`), and SieGSM's host tests `test_gprs_alloc_fail.c` and
`test_osmo_mem.c`.

## Console lines

- `telephony: summary` at 1, 5 and 30 s after the start. `fw89 telephony report` prints everything
  once, `report SECONDS` periodically, `report off` stops it. `src/l1.c` lists layer 1's lines.
- `telephony: event <kind> <detail>` and `telephony: state transmit … radio … <registration> mm "…"
  lu <attempts>/<cause> gmm … attach-failed <n>/<cause> cell <arfcn> rxlev <dBm> plmn … afc …
  subrange …`, then a report (`services/telephony/src/diag.c`): after a failed location update or
  attach, a lost camp, a search without a cell, a refused dial, SMS, USSD or transmitter. The first
  of each kind in full, then at most one every ten minutes with `(<n> more held back)`.
- `telephony: fbsb 512 fn=1093 result=0 try=0 start=2506 tick=0 counter=10 late=1 count=0 reads=1
  pos=-1 sch=0000,0000 outcome=0` (debug): `result` 0 found, 1 not found, 2 bad SCH, 3 timeout.
  `reads` counts the frames until the SCH's result was there, 4 at most.
  `late=1`: the SCH was let go, because the frame before it would have been too short; the next try has
  it ([gsm-l1.md](hw/gsm-l1.md) fact 34).
  `result=3 try=1 start=0 counter=0 reads=0` on every try is a dead search, not a lost cell. Search
  lines come at most once a minute and sum up.
- `telephony: pdch tn 7 ul=1 rach_fn=830 armed=65 read=63 lost=2 tx=12 rts=142 ul_req=13 blocks=63 …
  tx_late=0 tx_full=0 preempted=0 control=3 dummy=0 tx_busy=0@0 tx_fail=0`, and `pdch end …` at the
  release: lost blocks and late or refused transmissions, and last `neighbours=<searches that read a
  BSIC>/<all>`.
- `telephony: tch tn <n> tsc <n> tch_mode <n>` at an assignment, `telephony: tch end
  facch=<sent>/<received> sacch=<sent>/<received> bad=<n> ta=<n> fn=<n> dtx=<silent bursts left out>
  neighbours=<searches that read a BSIC>/<all>` at the release,
  `audiod: handset call on 0` / `off 0`.

## How the checks are run

Build the images, set `FW89_FULLFLASH_<BOARD>`, and for `gsmnet_*` prepare the
[Osmocom network](gsm-test-network.md) with `scripts/setup-gsmnet.sh`. Each `gsmnet_*` script starts
the network itself and must run alone, because the network's ports are fixed. All take `--no-build`;
`--trace-meas` records the measurement and SACCH blocks. The scripts are in
`third_party/siegsm/test/emu/`; `scripts/check.sh` has a row for each.

| Script | Checks |
|---|---|
| `sim_code_test.py` (`test/emu`) | The dialler's PIN codes against the simulated card's counters. This and the other `sim_*_test.py` take `--board s66 [--phone c75]` for an SGOLD phone |
| `sim_fixed_test.py` (`test/emu`) | A card with fixed dialling on: registers, and refuses calls and codes off its list |
| `telephony.py --board B` | Built-in cell: registration, PIN, the phone's number, attach, PDP context, a page over GPRS, a dialled call (rejected by the cell), the page again |
| `telephony_oom.py` | An attach with the heap empty |
| `gsm-sync/run.py`, `gsm-l1/run.py --board B` | Layer 1 alone, without NuttX |
| `gsmnet_call.py --board el71\|e71\|s68` | One phone calls 1001 on a local MNCC v8 endpoint; needs `libgsm.so.1`. Requires MSC assignment completion, CONNECT ACK, cause 16 and a fresh registration. Signalling only |
| `test/emu/sgold_gsmnet_call.py --board s66 [--phone c75]` | The same from an SGOLD phone, which FW89's package is made for, with a tone each way: the microphone's must be in the full-rate frames the network gets, the network's in the phone's earpiece and loudspeaker |
| `test/emu/sgold_gsmnet_rf.py --board s66 [--phone c75] [--traces DIR]` | The radio of an SGOLD phone in a call against its own stock's ([hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md#fw89-against-the-stocks)). The traces hold the stock's DSP stream: they are deleted, and `DIR` must not be in the repository |
| `test/emu/sgold_gsmnet_sms.py --board s66 [--phone c75]` | An SGOLD phone sends its own number a GSM-7 and a Cyrillic text, gets both back by paging and one more from a sender with a name; the store and the network's database must have each. |
| `test/emu/sgold_gsmnet_tones.py --board s66 [--phone c75] [--traces DIR]` | The ringing and the busy tone of an SGOLD phone against its stock's: the notes' length, distance and level in the DSP's commands ([hw/srt.md](hw/srt.md#call-tones)). |
| `test/emu/sgold_gsmnet_time.py --board s66 [--phone c75]` | The network's time and zone set an SGOLD phone's clock, which was two hours behind. |
| `test/emu/sgold_gsmnet_bluetooth.py --board s66 [--phone cx75]` | An SGOLD phone with a BlueMoon and Bluetooth on: it sleeps between the paging blocks while the played controller sleeps, the controller's call wakes it, a message and a call reach it asleep, the call has speech while the controller calls again. |
| `test/emu/gsmnet_phone.py --board el71\|e71\|s75\|c81\|s68\|s66 [--phone c75] [--sdcch8]` | One phone: the network's time, a call out and one in with speech frames and cause 16, messages both ways, GSM off and on and the switch-off, each with one IMSI detach at the MSC; GSM off and on in a call whose base station is gone. |
| `test/emu/sgold_gprs.py --board s66` | Built-in cell: an S66 gets its address, Agave loads two pages of a server on the host, every byte of them, and the app store looks up its server over the link. |
| `gsmnet_pair.py [--dtmf reject] [--codecs hr [--hr-subslot 1]] [--microphones]` | Two phones call each other from the keypad, both directions, with zero bad FACCH blocks |
| `gsmnet_cipher.py [--packet] [--calls --codecs efr,fr]` | A5/1 authentication, ciphered location update and TMSI. The SGOLD2 check pairs EL71, E71, C81 and S68 in turn with S75. It requires a running PDP interface and checks the TPU deadlines after activation and again after both EFR calls. |
| `gsmnet_release.py`, `gsmnet_detach.py`, `gsmnet_reassign.py` | Reject, cancel, answer and hang up; IMSI detach at the MSC; a timeslot change during a call |
| `gsmnet_services.py [--waiting\|--conference] [--first el71\|s75] [--a5 1]` | Hold, DTMF, call waiting, joined calls, with recorded audio |
| `gsmnet_sms.py [--named\|--multipart\|--report\|--in-call]` | SMS both ways and after a reboot, checked against new acknowledged rows in the MSC's database |
| `gsmnet_cbch.py [--sdcch8 [1\|2\|3]] [--unreserved\|--loaded\|--multipage]` | Cell broadcast; `--loaded` pages the phone while it is subscribed |
| `gsmnet_access.py [--one-phase] [--packet] [--page el71\|s75]` | Two-phase or one-phase access, the tunnel, a page during a transfer |

Further checks: `test/emu/cellmon_test.py`, `test/emu/sim_sms_test.py`, `test/emu/tx_power_test.py`
and `third_party/siegsm/test/emu/afc_test.py` (ramps, telegrams and AFC against the stock's),
`test/emu/gsm_rf_test.py` ([RF comparison](gsm-test-network.md#comparing-the-radio-with-the-stock)),
and the host tests `osmocom.*` and `platform.test_l1_*`.

Paired runs fail now and then because the
[BTS's clock and the emulator's drift](emu-gaps/2026-12-16-gsm-trx-clock-skew.md). Check the BTS
logs for a clock shutdown *before* the first missing block; a later one doesn't explain it. Save
`build/gsmnet/logs/` and `build/run/<name>*/serial.log` before the next run.

## Limits

- One timeslot, GPRS class 1, no EGPRS, no GEA, no AMR, no packet SMS, no circuit data.
- **EDGE is planned.** Shortcuts that assume GPRS only must stay easy to undo. The main one is
  `rlcmac-gprs-sns.patch`: it sizes the RLC arrays for GPRS's 128 sequence numbers, so a TBF's block
  store takes 14,336 bytes instead of 114,688. EDGE needs the patch gone, a store sized per TBF (128
  blocks for GPRS, 1024 for EGPRS) and a higher limit in `port/rlcmac_size.c`, which fails the build
  above 16 KB for the store and 1 KB for the RLC/MAC entity. `rlcmac-dl-ass-no-copy.patch` keeps the
  entity at a few hundred bytes instead of 123,848; it isn't tied to GPRS.
- The packet channel's downlink power control (P0, PR_MODE) is not read. LB_MS_TXPWR_MAX_CCH and
  GPRS_MS_TXPWR_MAX_CCH aren't either: the stock doesn't use the first and takes the second only from
  a PBCCH, which FW89 doesn't support.
- No GSM 850 on the SGOLD2: neither the calibration masks nor the configuration allow it.
- **Transmitting on PCS 1900 is not blocked.** That is decided; keep it in mind when testing with a
  real radio.
- No emergency calls while the SIM waits for its PIN or is blocked, or with GSM off.
- Radio tests on real phones are the owner's. The IMEI is never changed.

## Open

**Seen in software or on the test network**

- An uplink silence of 20–25 s with packets queued after a TBF release was seen on the test network.
  The missing retry of an unanswered access explains it; a run there with
  [the retry](#packet-access-retry) is outstanding.
- Routing area updates, combined procedures and the retries were only tested against a scripted network.
- Bad FACCH blocks occur now and then on A5/0 and A5/1, FR and EFR. Calls survive them, but the
  paired tests' zero-error check fails.
- SMS: the network redelivers messages in some runs, and the return of a delivery report was never
  seen ([evidence](emu-gaps/2026-12-16-gsm-trx-clock-skew.md)). Discarding a text that repeats sender
  and body would lose intentional repeats.
- SMS during a call: the request is made; delivery is unverified.
- Packet access: attempts that never reach the packet channel and a lost first data grant on the S75
  are not explained.
- Half rate is not offered: calls connected on both subchannels but were not held to a clean release.
  `SIEGSM_HALF_RATE` in `mobile-no-half-rate.patch` turns it on again; then hold a half-rate call to its
  clean end on the test network (`--fixed-hr`).
- Reassignment to another timeslot during a call was seen once and the call did not survive.
- Cell broadcast: hopping cells, and the S75 receiving all pages of a message while it looks for a
  neighbour.
- Sustained IP throughput was not measured on the Osmocom network. A local HTTP page has loaded
  through its GGSN on the EL71.

**Needs a compatible network or hardware**

- Hopping, assignment off the BCCH carrier, handover, call re-establishment (only simulated cells and
  network messages have been used), reselection with two signals.
- A5/3 and GEA, each with traffic in both directions; AMR, which
  [the stock loses too](emu-gaps/2026-12-06-amr-call-radio-link-timeout.md) in the emulator.
- The AFC loop, calibrated RXLEV while camped, RF output during power orders, non-zero timing
  advance ([hardware test](hw/gsm-l1-rf.md#hardware-test-the-afc-loop-el71-s75-s68)).
- The packet channel away from a real cell: other advances than 0, the acknowledgement in access
  bursts, and power by α and Γ. All three follow the stock's code and are checked by host tests
  only; the emulator's cell orders advance 0 and no other power, and there is no 2G network to test on.
- RXLEV in a call's measurement reports, and the gains it moves. It follows the stock's code
  ([levels](hw/gsm-l1-calibration.md#levels-of-the-received-bursts)); on hardware nothing has
  confirmed it. If the DSP gave no valid level, the reports would repeat the last one.
- Speech through the microphone and earpiece.
- Whether preferred and forbidden networks survive a power cycle on a real SIM; the stock's
  emergency behaviour with a locked PIN; IMSI detach from the power button.
- Multislot ramps and EGPRS ([emulator gap](emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)).

## To test on a phone

- **SIM card page.** Developer → SIM card with a real card: the page fills within about a minute, the
  registration and a call go on as before, and the errors stay at 0. Then *Save to a file* and send
  the file.

- **The SIM's clock stop:** with several SIMs, old and new, calls, messages and registration work after
  hours of standby, without `sim: reset after` lines in the log. The standby current with and without a
  SIM is of interest too.
- **SIM Toolkit:** the SIM's menu opens as before. With a card that asks for it, the log says
  `telephony: SIM polls every … s`. An operator's update of the SIM over SMS arrives without a message
  on the screen. If the card then asks for it (REFRESH), the phone is without service for a few seconds and
  registers again, without asking for the PIN.
- **END and the next call.** A second number dialled right after END connects, also when the first network
  answer was still missing.
- **USSD on an old network:** a code that the network knows gets its answer, if need be after a second or two
  more.
- **The first search after switching on** at the same place takes seconds. The log of the switch-off before
  has `telephony: channel list saved 0`, unless the list was the same.
- **The operator's name** on the home screen is the one the stock firmware shows with the same SIM,
  at home and, if possible, abroad, with the provider's name below it where the stock has it.
- **Tones after a pause.** A contact with `p` and an extension reaches it: a call centre's menu takes the digits
  about 3 s after it answers, and not before.
- **USSD with letters:** an operator's menu that asks for a word takes it. A message that the
  network sends by itself (a balance after a call) appears with a sound.
- **Voicemail notices** of the operator: the notice comes with a new voice message, and the tape icon in
  the status bar stays until the mailbox is empty, also when the phone is switched off and on.
- **A long message received** sounds and shows its notice once, when all of it is there.
- **Long and failing messages.** A message of several parts goes out faster than one part after the
  other with a new channel each. Sent from the edge of a cell, a message arrives once, not twice.
- **Choosing the network by hand** (Settings → SIM and network). The list has the operators in reach,
  each once, with its name. The own one registers, another operator's says that it does not accept the SIM,
  and the phone is back on its own network a minute or two later. After switching off and on in *By hand* it
  registers on the same network.
- **Access point.** With the operator's own name, user and password data works; with a wrong name it
  fails, and *Use the default* brings it back.
- **Fixed dialling.** With it switched on in another phone, the SIM registers after switching on and
  after GSM off and on, a listed number can be called and written to, and another gives *Fixed
  dialling is on…*. A network's codes such as `*100#` need an entry of their own. Switch it and
  change an entry with PIN2, and see that another phone finds the same.
- **Handover.** A call from a moving car or train goes on from cell to cell with no more than a short gap.
  The log has `telephony: handover event 0` (cell found), and `1` where a cell wasn't found and the call
  stayed on the old one. No call ends or falls silent at such a line.
- **A lost radio link.** In a call, take the phone where it loses the network for a few seconds (a lift, a
  cellar) and back. After some seconds of silence it sounds three short tones and shows
  *Reconnecting…*; back in coverage within about 15 s the call goes on, with sound both ways, if the
  network supports it. Otherwise it ends within half a minute, and the phone registers again and can
  call. End works at every moment. The log has the two lines of [A lost radio link](#a-lost-radio-link).
- **Neighbours during a call.** In a town, where several cells are in reach, `telephony: tch end` after a
  call of a minute shows `neighbours=` with the first number above 0. The sound has no click or gap every
  120 ms, compared with the same place and call in the stock firmware, and `bad=` stays as low as before.
- **Signal level in standby.** The signal bars and the level in `telephony: state` follow the distance to the
  cell, near a mast as well as at its edge, and agree with the stock firmware's field test display in the
  same place within a few dB.
- **Frequency and timing in a long call or transfer.** After ten minutes of one, better on the move,
  the sound is as at the start, and in the log's `telephony: l1 afc track traffic` (or `packet`, `now`)
  lines `word=` stays within a few tens of Hz and `timing=` within ±4; `frame_moves=` may grow.
- **A transfer on the move.** A download of ten minutes in a car or train goes on after a pause of some
  seconds at each change of cell. The log has `Leaving ARFCN … during a packet transfer: better cell` (cell
  selection messages on), and not back and forth between two cells within 15 s.
- **Neighbours during a transfer.** In a town, `telephony: pdch end` after a download of a minute has
  `neighbours=` with the first number above 0. `lost=` stays as low against `read=`, and the download as fast,
  as where no other cell is in reach.
- **Timing advance from the PTCCH.** Only on a network that uses it: the log has `telephony: gprs ta index`
  with a number, and at the transfer's end `ptcch=A/B` counts the advances received and the bursts sent, about
  equal and one for every 2 s.
- **A transfer that the network changes.** On a cell with frequency hopping or several packet channels, during
  long downloads and uploads: each `Rx packet assignment: … start_fn=<n>` (RLC/MAC messages on) without `refused`
  is followed by data without a pause, and `telephony: pdch end` shows no more `lost=` than on another cell. A
  line `, refused` or `Packet assignment with unknown carriers` should not appear; if it does, the lines before
  it are needed.
- **A transfer that the network ends.** On a busy cell, after `Rx Pkt TBF Release`, `Rx Pkt PDCH Release`
  or `Pkt Access Reject` the page or download goes on by itself within a few seconds, or after the wait in the
  message. Another phone's call or download beside it is not disturbed.
- **Finding a cell.** Registration comes as soon as with the stock firmware, also on a weak signal and
  on a phone whose first `fbsb` lines show an `f=` beyond ±359 (an E71 read about −980): there the
  second or third line ends with `afc=`, and the next one's `f=` is small.
- **Pause between searches.** With a SIM and no GSM network in reach, `No cell, search again in 30 s`
  appears once per search in the log (cell selection messages on), and the battery lasts longer than
  before.
- **Lost signalling frames in a call.** On a weak signal, answering, hanging up and a change of channel
  take less time than before. On a good signal `telephony: tch ul facch` in an image's log must
  not show the same frame twice 220 ms apart.
- **A second number.** Hold a call and dial another: the first party hears the network's hold, the second
  one rings and is heard. Swap, join and end each once, and try a busy number: the held call goes on
  after it.
- **Automatic answer.** With the setting on and a wired headset in, a call is answered after 11 s and both
  sides hear each other; without the headset it rings on.
- **Silence in a call.** In a call of a few minutes with pauses, on a network that allows DTX, the other
  side hears no clicks, cut word beginnings or dead pauses, the call doesn't drop while nobody speaks,
  and at its end `telephony: tch end` shows `dtx=` above 0. The phone draws less current than while
  speaking.
- **Data on the move.** With a page or a download open, go from one place to another, best by train.
  Data goes on after a few seconds without a new address. In the log (GMM messages on) `Tx GMM RAU
  REQUEST` follows each change of the routing area, and an accept follows it.
- **Calls and data registered together.** On a network with mode of operation I (`Location updated by
  GMM` in the log) the phone can be called after switching on, after moving to another area, and after
  hours of standby, and another phone hears "not available" soon after switching off.
- **A call during a download.** Open a large page and dial: the call connects as fast as without one.
  The log (RR messages on) has `GPRS SUSPENSION REQUEST (cause 0)`, and the page goes on within a few
  seconds after hanging up. The same with an incoming call and an SMS sent meanwhile.
- **The packet identity.** After switching off and on, the first GPRS attach has a P-TMSI, and the network
  does not ask for the IMSI (`IDENTITY REQ`). The same SIM then works in another phone.
- **Quality reports.** During a long download the network raises the coding scheme on a good signal and
  lowers it on a weak one: the speed follows the distance to the mast instead of staying at the lowest
  scheme's 1 KB/s.
- **A cell that doesn't answer.** At the edge of a cell `No answer from ARFCN <n>, choose another cell`
  (cell selection messages on) is followed by a `telephony: serving arfcn` with another number, and
  the call or update works at the next try. The same line follows two packet accesses without an answer
  (`Packet access failed`, 13 s apart), and data then goes on in the other cell.
