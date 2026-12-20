# Stock and FW89 on external Osmocom cells

These tests use pmb887x-emu-latest (902ba35e62), its trxmux transport,
OsmoBTS-TRX 1.12, OsmoBSC 1.15, STP, HLR, MSC, MGW, CBC, PCU 1.5.3
and SGSN 1.13.2. Both phones use virtual test SIMs on 001-01. No radio
hardware was connected. The [built-in cell results](gsm-rf-comparison.md)
are a separate experiment.

## Reproduce the RF test

Use the [network setup](emulator-gsm.md), build the debug images, and set
FW89_FULLFLASH_EL71 and FW89_FULLFLASH_S75. Run one test phone and one
cell at a time. Use private copies of the network templates. In the
example below the packet service is off for the RF sweep, so a GPRS
attempt cannot be mistaken for a location update. Leave the usual GPRS
configuration enabled for the two-phone and attach tests.

```sh
mkdir -p tmp/rf-bts
cp -r /workspace/pmb887x-emu/bts/config tmp/rf-bts/
ln -s /workspace/pmb887x-emu/bts/trxmux tmp/rf-bts/trxmux
export PMB887X_BTS="$PWD/tmp/rf-bts"
cd "$PMB887X_BTS/config"
sed -i '/^bts 0$/a\ gsmtap-remote-host 127.0.0.1\n gsmtap-sapi enable-all' osmo-bts-trx.cfg
sed -i -e '/^  band /a\  ms max power 16' -e 's/gprs mode gprs/gprs mode none/' \
  -e '/^  gprs /{ /mode none/!d; }' osmo-bsc-bts.cfg
cd ../../..
net=third_party/siegsm/tools/gsmnet/gsmnet.py
python3 "$net" start --cells 1 --trace-meas --no-gprs-ciphering
python3 "$net" subscriber 001010000001000
```

Start a local capture in another terminal with permission to read loopback.
OsmoBTS binds a GSMTAP sink itself, so a second UDP listener can miss packets.
Use tcpdump with Ethernet framing and microsecond timestamps on Linux.

```sh
tcpdump -i lo -U -s 0 -w tmp/cell.pcap 'udp dst port 4729 and dst host 127.0.0.1'
```

Once tcpdump is listening, run the comparison. Stop tcpdump with Ctrl-C
afterwards. Each retry needs a fresh capture file or an uninterrupted writer.

```sh
python3 test/emu/gsm_rf_test.py --no-build --board el71 --name osmo-el71-16 \
  --arfcn 512 --osmocom tmp/cell.pcap --pcl 7 --live
python3 "$net" stop
```

For EL71 at 10 dBm use `ms max power 10` and add `--ohm 9300`.
For S75 use `band GSM900`, `arfcn 30` and `ms max power 23`.
Restart the network after editing the templates. The file names below
use the BSC maximum in dBm. The on-air power control level is band-specific.

## Replay without a running network

Extract the archive into an empty scratch checkout of FW89 with its SieGSM
submodule. Each tmp/NAME PCAP contains one registration with raw IPv4
framing. Each build/run/NAME-BOARD-ARFCN-OHM-IMAGE/trace.log retains
the RF writes and TPU ramp writes required for replay. The live capture
argument selects the external decoder and is never opened during replay.

```sh
python3 test/emu/gsm_rf_test.py --replay --osmocom tmp/cell.pcap --board el71 --name osmo-el71-16 --arfcn 512 --pcl 7
python3 test/emu/gsm_rf_test.py --replay --osmocom tmp/cell.pcap --board el71 --name osmo-el71-10 --arfcn 512 --pcl 10 --ohm 9300
python3 test/emu/gsm_rf_test.py --replay --osmocom tmp/cell.pcap --board s75 --name osmo-s75-23 --arfcn 30 --pcl 10
```

## What the comparison checks

* Match a decoded RACH reference to the Immediate Assignment, including
  the request frame number. Check ARFCN and SDCCH/4 subchannel 0 on TS0.
  OsmoBTS uses GSMTAP subtype 6 for generic SDCCH and 0x86 for SACCH.
* Compare SABM, its UA echo, Location Updating Accept, TMSI Reallocation
  Complete, Channel Release and DISC. Mask the fresh TMSI and the known
  classmark revision difference (stock 2, Layer 23 revision 1). Retain the
  power class, LAI, identity and other payload fields. Ignore empty UI
  and supervisory RR in this comparison. An I frame can acknowledge data
  in place of a standalone RR. Retain all packets for inspection.
* Require a constant, matching SI3 and SACCH order. Check the PCL echoed by
  each uplink measurement report. Record RXLEV and its validity separately.
* Compare RF initialization once, then TX R1, PA R3, end telegram, strobe
  offsets within 2 µs and all 36 ramp words on every access attempt and
  dedicated burst. The last access attempt anchors the GSM frame numbers
  after possible TRX restarts. Uplink SACCH can appear in the trace even
  when absent from GSMTAP. Only complete groups at FN modulo 102 equal
  to 57, through the SACCH slot 20 frames after DISC, qualify.
  The CRC32 values in tx.csv summarize the little-endian ramp words for
  inspection. The checker compares the words directly.

## Findings on EL71 v45 and S75 v40

The same underlying handset calibration was used for each stock and debug
pair. The cold, room and hot thermistor inputs were −40, 23 and 66 °C.
Both running debug images followed QOM transitions 1 → 2 → 0 → 1. EL71
reported 21.7, 63.2, −30.0 and 21.7 °C. S75 reported 22.1, 63.5, −30.0
and 22.1 °C. This checks the running sensor worker separately from the
cold-start comparisons.

| Phone and channel | BSC maximum | PCL | Result |
| --- | ---: | ---: | --- |
| EL71 DCS 512 | 16 dBm | 7 | All three temperatures passed |
| EL71 DCS 512 | 10 dBm | 10 | Room temperature passed |
| S75 GSM 900 channel 30 | 23 dBm | 10 | Cold and room passed, hot failed frame accounting |

The EL71 used distinct ramps at all three temperatures. Lowering the BSC
maximum from 16 to 10 dBm at room temperature changed the ramp on both
images. This checks the effect of different broadcast orders at startup.
In the PCL 10 test FW89 needed two access attempts. Both matched the
stock access burst. The hot S75 stock repeated an identical SABM at FN
25180 and 25231 before receiving UA at 25267. Both four-burst blocks
are checked. On the first hot S75 debug attempt, T3211 fired and the
second location update ended with T3240 expiry. In another attempt a
BTS shutdown at FN 10575 interrupted release after FN 10528. All 33
debug bursts of that attempt matched the stock RF commands, timing
and ramps. The next run reached DISC. Its two access attempts and all 32 dedicated
bursts matched stock TX programming. The first SDCCH group at FN
10390–10393 has no matching decoded block. The first decoded SABM is
204 frames later at 10594. This could be a lost initial request. Its
payload cannot be inferred from RF writes. The replay keeps this run
and exits 1 on that mismatch. A final repeat lost the BTS at FN 3080
after the accept at 3031 and ended in T3240 expiry. The incomplete
attempts are separate from the replay set.

### Receiver and control-channel differences

* The stock sends empty UI blocks and regular uplink SACCH. FW89's
  l1_camp.c transmits a pending or active block only. A short SDCCH
  exchange can end without a decoded uplink report. Layer 23's
  gsm48_rr.c prepares an initial report before establishment, then
  refreshes on a one-second timer. The captures do not establish that
  the first report survives establishment. A longer cold EL71 exchange
  has three decoded reports spaced 204 frames apart. The test exposes
  counts and values. Passing the TX check does not confirm equivalent
  reporting cadence.
* The first stock EL71 reports carry RXLEV 51–53 with MEAS_VALID set
  (invalid). The longer FW89 reports carry 63 with MEAS_VALID clear
  (valid). These are different measurement periods. FW89 keeps the
  demodulation gain from acquisition and sends R2 0x2D for camped
  monitors. serving_level() in l1_camp.c feeds an uncalibrated monitor
  value to l1_rxlev_of() in l1_sched.c, which clips at 63. The
  [camped feedback experiment](../hw/gsm-l1-rf.md) documents the
  failure of attempted gain changes in this model. There is no evidence
  for a constant offset correction across signals or temperatures.
* OsmoBTS cannot vary the incident RF signal in this emulator. See the
  [signal model](../emu-gaps/2026-12-19-gsm-signal-level.md). The host
  sweeps remain synthetic. Register and ramp equality does not measure
  conducted power, antenna output, burst mask or spectral compliance.

### Two-cell traffic

The two-cell tests use DCS 512 and 517. The first stock capture started
after registration. During call setup there were seven paging requests
on the target cell without a response, followed by cause 27. A fresh
stock run captured both registrations, SMS delivery, ringing, answer,
SPEECH_V1 on both traffic channels and an active call after five seconds.
The stock traffic-channel SACCH orders ranged from PCL 7 to 11 on 512
and 7 to 10 on 517. Both uplinks reported PCL 7 through 10 before release.
The last observed order can be newer than the last reply. The archive's
sacch.csv files give directions and frame numbers for each cell.

The first FW89 pair registered but lost the originating cell during
service establishment. See [clock skew](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md).
During the separate SMS test the extension characters reached the S75
inbox. Both MT attempts ended with BTS clock failures shortly after the
last downlink segment (8747 then shutdown at 8771, 13843 then shutdown
at 13877). The second reached a LAPDm RR at 13858. The MSC recorded
no delivery acknowledgment. The test stopped before the reverse
Cyrillic message and reboot verification.

A second FW89 call reached active state on both phones with full-rate
speech on TS2. EL71 received PCL 8 at FN 4718 and reported 7 at 4718,
then 8 at 4822, 4926 and 5030. Two earlier 23-byte uplink SACCH payloads
at 4406 and 4510 were entirely zero. The CSV leaves their PCL blank.
There is no measurement header to interpret. The initial DSP buffer
contents remain an open issue. The emulator lost BTS 1 at FN 4993
(261 ms skew) and BTS 0 at FN 5199 (557 ms). S75 reported 15 SACCH
transmits, zero successful receives and a dropped call before hangup.
The reverse call was never reached. The separate single-phone
gsmnet_call.py run ended with no UA on FACCH, 302 bad blocks and
no MSC assignment completion. Its last recorded clock failure preceded
the assignment, so this failure cannot be conclusively attributed to it.

### Packet service

The initial stock attempt on the packaged SGSN timed out. With the
project's LLC UI command patch, the stock EL71 completed attach and
the SGSN received the PDP request. Both FW89 phones logged GPRS attach
success and both requested PDP contexts during the SMS run. In a
separate FW89 EL71 run the BTS stopped at FN 3180 during packet access
(RACH 3146, 3217, 3279) and no context request reached the SGSN.
This container has no /dev/net/tun or NET_ADMIN. gsmnet.py therefore
skipped OsmoGGSN. Context acceptance, IP transfer and HTTP remain untested.

OsmoPCU exported 23-, 34- and 54-byte blocks in the stock run. Parsing
every block as CS-1 truncated the Attach Request to 35 bytes. The updated
decoder accounts for CS-1 through CS-4 and separates cells and TFIs.
Stock and FW89 Attach Requests are 45 and 42 LLC bytes respectively,
both with six FF bytes for the unused RAI. Both now show Attach Complete
on this network. Both request the internet APN. The PDP requests have
36 and 39 LLC bytes, NSAPI 5 and 6, and QoS lengths 11 and 14 respectively.
These are different requested profiles. Network acceptance cannot be
inferred. The [capability notes](gsm-rf-comparison.md) describe the
single-slot FW89 scheduler. To inspect an external recording, use

```sh
python3 third_party/siegsm/tools/gsmnet/gsmtap.py summary stock-full/link.pcap --messages
python3 third_party/siegsm/tools/gsmnet/gsmtap.py llc stock-attach/link.pcap
```
