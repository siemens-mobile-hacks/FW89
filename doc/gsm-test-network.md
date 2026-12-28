# GSM test networks

How to run phones in pmb887x-emu on its built-in cell or on a local Osmocom network, what each of the
two models, how the stock phones behave there (the reference for FW89), and how to compare FW89's
radio with the stock's. FW89's own tests are listed in [gsm.md](gsm.md#how-the-checks-are-run).

Commands run from the repository root with `E="python3 tools/emu/emu.py"`. `tools/gsmnet` is SieGSM's.
Screenshots, logs and captures show Siemens screens and a phone's identity: keep them in `tmp/`.

## Which network

| | Built-in cell | Osmocom network |
|---|---|---|
| Set-up | none | `scripts/setup-gsmnet.sh`, `gsmnet.py`; needs SCTP, and TUN for IP |
| Registration, signal | yes | yes, with authentication, A5/1, TMSI and paging |
| GPRS attach, PDP context, IP | yes, CS-1, through the host (slirp) | yes, CS-1 to CS-4, with the patched osmo-sgsn and osmo-ggsn |
| Calls, SMS | rejected (CM Service Reject) | yes: FR, EFR, HR; AMR drops ([gap](emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)) |
| EDGE | no | fails ([gap](emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)) |
| Several phones | no | one cell per phone, calls and SMS through the shared core |
| GSMTAP | `--gsm-gsmtap` | from osmo-bts and osmo-pcu |

The built-in cell is deterministic and needs nothing, so it is the first choice. Anything about
authentication, ciphering, paging, calls or SMS needs Osmocom. Timing advance, levels and AFC need
hardware.

## Built-in cell

On by default:

```sh
$E start gsm-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    [--gsm-arfcn N] [--gsm-pcs1900] [--gsm-gsmtap 127.0.0.1] [--sim-imsi …] [--sim-storage F]
python3 tools/gsmnet/gsmtap.py capture tmp/gsmtap.pcap --pidfile tmp/gsmtap.pid &   # optional
```

The cell is 001-01, LAC 1, on DCS1800 ARFCN 512. The phone gets 10.0.2.15; the host is 10.0.2.2 and
the DNS server 10.0.2.3. `-- -object filter-dump,id=d,netdev=gsm-net,file=F.pcap` records the
phone's IP traffic and `gsmtap.py ip F.pcap` lists it. `gsmtap.py summary --messages` counts a GSMTAP
capture; `gsmtap.py llc` reassembles the uplink LLC frames. The capture leaves out FCCH, SCH, dummy
bursts, timeslots 1–6, uplink SACCH and blocks that fail their CRC, and downlink blocks appear only
when the phone listens to them.

## Osmocom network

### What it needs

- **SCTP in the kernel.** osmo-msc and osmo-cbc use SCTP sockets (M3UA to osmo-stp, SGs, SBc-AP) and
  restart in a loop without it. Check:
  `python3 -c "import socket; socket.socket(socket.AF_INET, socket.SOCK_STREAM, 132); print('SCTP ok')"`
- **`/dev/net/tun` and `CAP_NET_ADMIN`** for osmo-ggsn. Without them `gsmnet.py` skips the GGSN: the
  attach works, PDP contexts are rejected. Check:
  `python3 -c 'import sys; sys.path.insert(0, "tools/gsmnet"); import gsmnet; print(gsmnet.tun_error() or "TUN ok")'`

`scripts/check.sh` skips the network's tests on a machine that lacks one of these
([testing.md](testing.md#checks)).

`scripts/setup-gsmnet.sh` does the rest on Ubuntu 26.04 and is safe to repeat. It installs Osmocom's
packages and the emulator's libraries, gives osmo-ggsn its capability, routes the GGSN's pool
(172.16.32.0/24) out and builds the patched osmo-sgsn into `build/gsmnet-sgsn/osmo-sgsn`. The routing
is lost when the machine restarts, so rerun it then.

**The osmo-sgsn patch** is the emulator project's `bts/patches/osmo-sgsn-llc-ui-command.patch`:
downlink LLC UI frames go out as commands (C/R = 1). With the packaged osmo-sgsn the stock phones
repeat the authentication and never attach. FW89's LLC should accept either C/R value.

### Running it

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn build/gsmnet-sgsn/osmo-sgsn [options]
python3 tools/gsmnet/gsmnet.py subscriber 001010000001000    # first, when authenticating
$E start gsm-a --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --gsm trxmux \
    --sim-imsi 001010000001000          # number 1000
$E start gsm-b --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --gsm trxmux \
    --sim-imsi 001010000001001          # number 1001
python3 tools/gsmnet/gsmnet.py status   # cells, subscribers, restarts
python3 tools/gsmnet/gsmnet.py vty msc show subscriber cache
python3 tools/gsmnet/gsmnet.py stop
```

- **Configuration.** `gsmnet.py` renders the emulator project's templates (`bts/config/*.cfg`) into
  `build/gsmnet/cfg/` and runs its `trxmux.py` unmodified. Nothing from `bts/` may be copied into
  FW89: that project has no licence file. Its location is `$PMB887X_BTS`, and it must belong to the
  emulator in use, because the relay takes the cells' clock from the emulator.
- **Subscribers.** The HLR creates them on the first attach, with the virtual SIM's Ki and a number
  from the IMSI's last digits. With authentication on, provision them first; otherwise the first
  location update gets "IMSI unknown" and stock phones stop trying until a restart.
- **Supervisor.** One process starts the elements in order and restarts any that exits, at most 20
  times. Logs are in `build/gsmnet/logs/`.

| Option | Effect |
|---|---|
| `--cells N` | Cells for N phones (2). Carriers are DCS1800 ARFCN 512 + 5 per cell |
| `--a5 0\|1\|3` | BSC and MSC encryption, with authentication for 1 and 3. No phone offers A5/3, so 3 falls back to A5/0 |
| `--auth-required` | Authentication without ciphering |
| `--codecs efr,fr` | The BSC's codec list; its order is the preference (`fr`) |
| `--sdcch8` | Keep only CCCH on TN0 so the network assigns SDCCH/8 on TN1. Use `test/emu/gsmnet_phone.py --board e71 --name NAME --sdcch8` to check the assigned channel and exercise registration, calls and SMS. |
| `--fixed-hr` | Reserves timeslot 2 for TCH/H. The phone needs `SIEGSM_HALF_RATE` set to 1 (`mobile-no-half-rate.patch`) |
| `--bsic N` | The cells' BSIC |
| `--cbch-combined`, `--cbch-tn N`, `--cbch-unreserved` | CBCH on TN0's combined channel, or on SDCCH/8 at TN 1–3 (1); no blocks reserved for access grants |
| `--mncc` | OsmoMSC with the external MNCC v8 socket |
| `--two-phase` | Each PCU grants a single block, which forces two-phase packet access |
| `--trace-pcu`, `--trace-meas` | PCU or measurement debug in `build/gsmnet/logs/`. PCU logs hold packet data and grow quickly: use disposable subscribers |
| `--no-gprs-ciphering` | SGSN accepts all, no GEA |
| `--egprs` | EDGE cell; the phones' uplink stays silent (gap above) |
| `--sgsn PATH` | The patched osmo-sgsn |

### Limits

- **One Osmocom network per machine.** The BSC's ports (3002, 3003) and the HLR's (4222) are fixed;
  `gsmnet.py start` refuses when they are taken. The emulator project's Docker network uses the same
  ports. That one also has the MMS centre and WAP gateway (`docker compose up -d` in its `bts/`).
- **Each phone hears one cell**, so neighbour measurements, reselection and handover can't be tested
  ([gap](emu-gaps/2026-12-16-gsm-neighbour-downlink.md)).
- **Clocks drift.** Emulated time drifts against the host's. osmo-bts compensates and logs it, and
  sometimes decides "TRX clock skew too high" and exits; the supervisor restarts it and calls or
  accesses at that moment fail ([gap](emu-gaps/2026-12-16-gsm-trx-clock-skew.md)). A loaded host
  makes it worse. Rerun before blaming the firmware.
- `gsmnet.py vty` changes the logging of that VTY session only, not of the element's log file.
- The MSC and HLR databases keep subscribers and messages; `database delete-delivered 0` keeps the
  delivered SMS rows the tests check.

### Host-only network

`tools/telephony/hostnet/hostnet.py build|start|ms mobile|ms modem|vty|stop` (in SieGSM) runs the
network elements on 127.0.89.1 with a host build of layer23 over `virtphy`, without any phone.

## The stock phones as reference

EL71v45 and S75v40. Use the EL71 as the reference phone: the S75's measurement reports are invalid on
unciphered traffic channels ([gap](emu-gaps/2026-12-06-s75-tch-measurements-invalid.md)).

### Stock registration, operator and bands

Both camp within 25 s of the start: `AT+CREG?` 0,1; `AT+CSQ` 24–26; `AT+COPS?` "CC 001 NC 01"
(the phones have no name for 001-01, and neither the cell nor the SIM gives one); `AT+CGCLASS?` "B".
They register on DCS1800 512, GSM900 50 and PCS1900 600 (`--gsm-pcs1900`), and not on GSM850 190.

### Stock GPRS attach and PDP context

`$E capture gsm-attach … --script tools/emu/scripts/stock-gprs-attach.txt` runs `AT+CGATT=1`,
`AT+CGDCONT=1,"IP","internet"` and `AT+CGACT=1,1`. The stock attaches with the first PDP context:
`AT+CGATT=1` only answers OK. On Osmocom both phones activate a context with the patched SGSN and the
GGSN.

The stock EL71's browser goes through the UMC WAP gateway 192.168.10.1, which only the Docker network
redirects; `tools/emu/scripts/stock-el71-browse.txt` switches it to an access point without a proxy.

Differences from FW89 in the requests, all accepted by the test networks:

| | Stock EL71 | FW89 |
|---|---|---|
| Attach Request, LLC bytes | 45, class 10 GPRS and EGPRS | 42, class 1 GPRS |
| Attach Complete | – | sent, 8 bytes |
| PDP request | 36 LLC bytes, NSAPI 5, 11-byte QoS | 39 bytes, NSAPI 6, 14-byte QoS |
| Classmark revision | 2 | 1 (OsmocomBB's; a later one needs its features) |

DRX, QoS and the extra acknowledgement were not checked for interoperability beyond these networks.

### Stock calls, SMS and USSD

On the built-in cell a call gets CM Service Reject (cause 0x20) and `NO DIALTONE`; SMS and USSD are
rejected the same way. On Osmocom `tools/gsmnet/stock_check.py --out DIR [--skip sms,call,gprs]`
drives both phones over AT: registration, an SMS in PDU mode (the EL71 has no text mode), a call and
the PDP context. The S75 stores a received SMS in the phone, which AT commands don't list, so the
script reads the MSC's counters. FR, EFR and A5/1 calls work. The earpiece carries only codec
silence, because the emulator's [microphone delivers zeros](emu-gaps/2026-12-06-microphone-input-silent.md).

### Stock signalling on the built-in cell

About three minutes of the EL71 with a registration and an attach, as counted by `gsmtap.py`:

| Channel | Frames | Contents |
|---|---|---|
| BCCH down | 198 | SI1, 2, 3, 4, 13 |
| CCCH down | 2163 | empty Paging Request 1; 4 Immediate Assignments |
| RACH | 4 | 1 location update, 3 packet accesses |
| SDCCH/4 down/up | 44 / 5 | SABM with the Location Updating Request, UA, Accept, Release, DISC |
| SACCH/4 down | 22 | SI5, SI6 |
| PACCH down/up (TS 7) | 2533 / 8 | assignments, acknowledgements, polls |
| PDTCH down/up (TS 7) | 14 / 12 | GMM attach, PDP activation |

## What is modelled

File references without a path are to pmb887x-emu's `qemu/hw/gsm/`. On Osmocom the base station is real osmo-bts-trx
and the emulator supplies the bursts (`gsm-osmotrx.c`).

| Feature | Built-in cell | Osmocom network | Source |
|---|---|---|---|
| Air interface | GMSK bursts as IQ samples; the real DSP equalises | same | `gsm-air.c` |
| Bands | GSM850, P-GSM, E-GSM, DCS1800, PCS1900; no R-GSM, GSM450/480 | DCS1800 | `gsm-network.c` |
| Tuning | 200 kHz raster ±100 Hz; other raster channels noise, off the raster exact zeros | same | `gsm-network.c`, `gsm-air.c` |
| Level | fixed −60 dBm, about 50 dB SNR, no fading, no frequency offset ([gap](emu-gaps/2026-12-19-gsm-signal-level.md)) | same; uplink RSSI fixed −60 dBm | `gsm-air.c`, `gsm-osmotrx.c` |
| AFC | [no effect](emu-gaps/2026-12-06-afc-no-effect.md) | same | – |
| Channels | TS0 CCCH + SDCCH/4 (subchannel 0), TS7 PDCH, others dummy | TS0 CCCH + SDCCH/4, TS1 SDCCH/8 + CBCH, TS2–5 dynamic TCH/F and PDCH, TS6–7 PDCH | `gsm-bts.c` |
| System information | SI1, 2, 3, 4, 13; SI5, 6; empty neighbour lists | osmo-bsc's full set | `gsm-bts.c` |
| Location update | accepted, no TMSI, authentication or ciphering, no periodic update | real MSC and HLR | `gsm-bts.c` |
| Paging | never | real | `gsm-bts.c` |
| Timing advance | 0 | 0 (no propagation delay) | `gsm-osmotrx.c` |
| Power control | order fixed at level 5 ([gap](emu-gaps/2026-12-11-no-power-control-orders.md)) | orders sent; the phone's level has no effect | `gsm-bts.c`, `gsm-osmotrx.c` |
| A5 | none | A5/1; the cipher unit also models A5/2 and A5/3 | `qemu/hw/ifx/dsp/peripheral/cipher.c` |
| GEA | none | GEA0/GEA3 offered; phone side GEA1–3 | `qemu/hw/ifx/gprscu/gprscu.c` |
| RLC/MAC | one TBF each way, window 64, dynamic allocation, one- and two-phase access | osmo-pcu | `gsm-bts-gprs.c` |
| SNDCP | unacknowledged, segmentation, no compression | osmo-sgsn | `gsm-bts-gprs.c` |
| GMM, SM | attach and RAU accepted, no P-TMSI, one context, APN not checked | real; pool 172.16.32.0/24 | `gsm-bts-gprs.c` |
| SIM | GSM 11.11 virtual card with TS 34.108 XOR authentication, PIN/PUK and a Toolkit menu; no SPN, ECC, GID, USIM. `--sim-storage FILE` keeps it | same; the HLR uses XOR-3G | `qemu/hw/smartcard/` |
| IMEI | the flash's OTP ([hw/imei.md](hw/imei.md)) | same | – |

## Comparing the radio with the stock

`test/emu/gsm_rf_test.py` boots the stock and FW89 with the same calibration at three VCXO
temperatures (thermistor inputs −40, 23 and 66 °C) and compares one registration:

- the decoded RACH, its Immediate Assignment and the ordered SDCCH/4 messages through DISC, with the
  random reference bits, absolute frame numbers and the classmark revision masked;
- RF initialisation, transmit R1, PA R3, end telegram, strobe offsets within 2 µs and all 36 ramp
  words of every access and dedicated burst;
- the receive gain (R2) by channel: on the dedicated channel each window is within one PGA step of
  the stock's there ([RF fact 53](hw/gsm-l1-rf.md)); around the access it is the search's gain, the
  monitors' 0x2D (fact 22);
- with an Osmocom capture, SI3's and SACCH's power order and the level each uplink report echoes.

```sh
python3 test/emu/gsm_rf_test.py --board el71 --name gold71 --no-build --live
python3 test/emu/gsm_rf_test.py --board s75 --name gold75 --arfcn 30 --no-build
python3 test/emu/gsm_rf_test.py --board el71 --name gold71 --replay
```

`--live` also steps the running sensor; `--replay` rechecks kept captures without booting. Captures
stay local.

For the S68, `--pcs1900` selects the PCS interpretation of the built-in cell's ARFCN
and `--battery MV` sets its battery input. The S68 registration test checks the enabled
transmit events at their programmed ticks, including TXONPA, and the separate TGER write
at the start of every transmitting frame that closes the next frame until rearmed.
Use `--trace-rf` on `stock_check.py` and `gsmnet_pair.py --board s68 --no-build` on the
same carrier. Compare the two first-phone trace logs with
`test/emu/gsm_rf_test.py --service-traces STOCK FW89`. This checks the transmitted
telegrams, strobe times and edges relative to R1. Traffic volume, slot assignments and
power orders can differ between calls. Only the matched registration test compares the
frame schedule and ramp RAM. See [S68 packet timing](hw/board-s68.md#packet-and-traffic-windows-on-the-test-network).

For power orders other than level 5 use one Osmocom cell with private templates:

1. Copy the emulator's `bts/config` into `tmp/rf-bts/`, link `trxmux` beside it and set
   `PMB887X_BTS=$PWD/tmp/rf-bts`.
2. In `osmo-bts-trx.cfg` add `gsmtap-remote-host 127.0.0.1` and `gsmtap-sapi enable-all` under
   `bts 0`. In `osmo-bsc-bts.cfg` set `ms max power N` under `band`, and `gprs mode none` (removing
   the other `gprs` lines) so that a packet access can't be taken for a location update.
3. Start `gsmnet.py start --cells 1 --trace-meas --no-gprs-ciphering` and provision the subscriber.
4. Capture with `tcpdump -i lo -U -s 0 -w tmp/cell.pcap 'udp dst port 4729 and dst host 127.0.0.1'`
   (osmo-bts binds a GSMTAP sink itself, so a second UDP listener misses packets).
5. Run the test with `--osmocom tmp/cell.pcap --pcl L`: DCS1800 16 dBm is level 7, 10 dBm level 10;
   GSM900 23 dBm is level 10. Restart the network after editing a template, and use a fresh capture
   for each try.

**Results.** Transmit programming matched the stock's on the EL71 (DCS1800 512, levels 5, 7 and 10)
and the S75 (GSM900 30, levels 5 and 10). Differences that remain:

- The stock sends empty UI frames and a regular uplink SACCH; FW89 sends a block only when one is
  pending, so a short SDCCH exchange may end without a report.
- The stock moves its receive gain while camped; FW89 holds the search's gain and monitors at a fixed
  one, so its camped RXLEV reads high and clips at 63 ([RF fact 22](hw/gsm-l1-rf.md)).

Equal registers and ramps say nothing about conducted power, burst mask or spectrum. The comparison
is no clearance for using the transmitter.
