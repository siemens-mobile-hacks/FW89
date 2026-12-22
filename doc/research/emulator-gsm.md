# Emulator GSM audit (S8.1)

What pmb887x-emu's GSM model does, checked with the **stock** firmware of both phones on
2026-12-06, and how FW89 runs phones on its two networks.

- **Emulator:** /workspace/pmb887x-emu commit ef7555cf19 (qemu 96ef1208ad, bts 01955ac), binary
  `build-fresh/pmb887x-emu`.
- **Flashes:** copies of `FW89_FULLFLASH_EL71` (EL71v45) and `FW89_FULLFLASH_S75` (S75v40lg1),
  made by the driver.
- **Tools:** `tools/emu/emu.py` (GSM and SIM options), `tools/gsmnet/gsmtap.py` (GSMTAP capture
  and decoding), `tools/gsmnet/gsmnet.py` (the Osmocom network from native packages),
  `tools/gsmnet/stock_check.py` (two stock phones on that network), key scripts
  in `tools/emu/scripts/`. Commands run from the repository root with `E="python3 tools/emu/emu.py"`.
- **Evidence:** screenshots, serial logs and pcaps stay in `tmp/` (they show Siemens screens and
  the phone's identity); each section gives the command that recreates them. Text summaries
  without stock data are committed with the emulator gaps.
- Source references are to `/workspace/pmb887x-emu/qemu/hw/gsm/` unless they say otherwise.

## Summary

| | Built-in cell | Osmocom network |
|---|---|---|
| Setup | none | Osmocom packages, `gsmnet.py`, a patched osmo-sgsn for GPRS; see §1.2 for the limits here |
| Registration, operator, signal | works on both phones: "CC 001 NC 01", CSQ 24–26 | works on both phones; HLR shows both attached (§3) |
| GPRS attach, PDP context | works on both phones (scripted, §2.2) | attach works with the patched SGSN, fails with the packaged one; PDP context accepted with the GGSN in the VM (2026-12-14, §3), rejected without a GGSN |
| IP data through the host | handshake and small packets only; packets over ~240 bytes are lost ([gap](../emu-gaps/README.md#fixed-upstream)) | through the GGSN's `apn0` and the host's NAT (§1.2); not tried with data yet |
| Calls | rejected by design (CM Service Reject, phone shows `NO DIALTONE`) | EL71 ↔ S75 calls work with FR and EFR, also A5/1-ciphered; AMR drops ([gap](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)); no speech because the microphone is silent ([gap](../emu-gaps/2026-12-06-microphone-input-silent.md)) |
| SMS | not supported by design | EL71 → S75 delivered (PDU mode) |
| USSD, MMS | not supported by design | not tried (USSD); MMS needs the GGSN |
| EDGE | no | fails ([gap](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)) |
| GSMTAP | `--gsm-gsmtap`, summarised in §2.5 | not available (the BTS side is osmo-bts-trx; its own GSMTAP is an option for later) |
| Several phones | no (one phone per cell, no core network) | each phone gets its own cell; calls and SMS go through the shared core |

## 1. Running the networks

### 1.1 Built-in cell

Nothing to set up. It is on by default; the driver's options:

```sh
$E start gsm-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    [--gsm-arfcn N] [--gsm-pcs1900] [--gsm-gsmtap 127.0.0.1] [--sim-imsi …] [--sim-storage F]
python3 tools/gsmnet/gsmtap.py capture tmp/gsmtap.pcap --pidfile tmp/gsmtap.pid &   # optional
```

GPRS reaches the host through QEMU's user-mode network (slirp): the phone gets 10.0.2.15, the
host is 10.0.2.2, DNS 10.0.2.3. The netdev is called `gsm-net`; `-- -object
filter-dump,id=d,netdev=gsm-net,file=F.pcap` records the phone's IP traffic, and
`gsmtap.py ip F.pcap` lists it.

### 1.2 Osmocom network

The emulator's `bts/` project runs the network in Docker (`docker compose up -d`). FW89 runs it
natively instead, from Osmocom's packages.

**Where it runs.** Since 2026-12-14 the development environment is a pipod-vm guest (a
libkrun/Microsandbox VM) with passwordless sudo, a full capability bounding set and a working
`/dev/net/tun`, so the whole network runs, GGSN included. The guest kernel needs SCTP built in
(`CONFIG_IP_SCTP=y`; it has no loadable modules): osmo-msc and osmo-cbc use SCTP sockets (M3UA
to osmo-stp, SGs, SBc-AP) and restart in a loop without them. Microsandbox's stock
`libkrunfw.so` doesn't have it; pipod-vm runs one built with it. To check:

```sh
python3 -c "import socket; socket.socket(socket.AF_INET, socket.SOCK_STREAM, 132); print('SCTP ok')"
```

The Docker container used before 2026-12-14 could run neither: its bounding set lacked
`CAP_NET_ADMIN`, user namespaces were refused, and `TUNSETIFF` on a `mknod`-made `/dev/net/tun`
failed with EPERM.

**`scripts/setup-gsmnet.sh` does all of the setup below on a fresh VM** (idempotent; rerun it
after every guest boot, which loses the routing): it checks SCTP and TUN, installs the packages
and the emulator's libraries, sets up the GGSN and builds the patched osmo-sgsn (§3) into
`build/gsmnet-sgsn/osmo-sgsn`. Then `gsmnet.py start --sgsn build/gsmnet-sgsn/osmo-sgsn`.

**Packages.** Osmocom publishes Ubuntu 26.04 builds (a fresh guest needs `gpg` first):

```sh
sudo apt-get install -y gpg iproute2 iptables
R=https://downloads.osmocom.org/packages/osmocom:/latest/xUbuntu_26.04
curl -sS $R/Release.key | gpg --dearmor | sudo tee /usr/share/keyrings/osmocom-latest.gpg >/dev/null
echo "deb [signed-by=/usr/share/keyrings/osmocom-latest.gpg] $R/ ./" \
    | sudo tee /etc/apt/sources.list.d/osmocom-latest.list
sudo apt-get update
sudo apt-get install -y --no-install-recommends osmo-bsc osmo-bts-trx osmo-cbc osmo-ggsn \
    osmo-hlr osmo-mgw osmo-msc osmo-pcu osmo-stp osmo-sgsn
```

Installed on 2026-12-06: OsmoBSC 1.15.0, OsmoBTS 1.12.0, OsmoMSC 1.16.0, OsmoHLR 1.9.5, OsmoMGW
1.16.1, OsmoSGSN 1.13.2, OsmoPCU 1.5.3, OsmoSTP 2.3.0, OsmoGGSN 1.15.0, OsmoCBC 0.5.3. The packages
don't start services in a container without systemd. Reinstalled in the VM on 2026-12-14 from the
same repository. The emulator binary also needs `libcapstone5 libslirp0 libcacard0 libgtk-3-0t64
libaio1t64 libpulse0` there (`ldd` shows what is missing).

`tools/gsmnet/gsmnet.py` runs them:

```sh
python3 tools/gsmnet/gsmnet.py start [--cells 2] [--a5 0|1|3] [--codecs efr,fr] [--egprs] \
    [--cbch-combined] [--two-phase] [--trace-pcu] [--no-gprs-ciphering] [--auth-required] [--sgsn PATCHED_SGSN]
python3 tools/gsmnet/gsmnet.py subscriber 001010000001000    # needed first when authenticating
$E start gsm-a --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --gsm trxmux \
    --sim-imsi 001010000001000          # number 1000
$E start gsm-b --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --gsm trxmux \
    --sim-imsi 001010000001001          # number 1001
python3 tools/gsmnet/gsmnet.py status   # cells, subscribers, restarts
python3 tools/gsmnet/gsmnet.py vty msc show subscriber cache
python3 tools/gsmnet/gsmnet.py stop
```

- **Configuration:** `gsmnet.py` renders the bts project's templates (`bts/config/*.cfg`, the
  `@NAME@` placeholders and per-cell port layout of `bts/services/stack.py`) into
  `build/gsmnet/cfg/` at start, and runs `bts/trxmux/trxmux.py` unmodified. **Nothing from `bts/`
  is copied into FW89:** that project (github.com/siemens-mobile-hacks/bts-emulator) has no
  licence file, so its files can't be redistributed. Its location is `$PMB887X_BTS`
  (`scripts/check.sh` sets `/workspace/pmb887x-emu-latest/bts`; `gsmnet.py` by itself takes
  `/workspace/pmb887x-emu/bts`). It has to be the one of the emulator in use: since b87b1a0 the
  relay takes the cells' clock from the emulator, and phones in an older one hear no cell. The options change only the rendered copies (§5). Paths that
  pointed to `/tmp` (PCU sockets, GGSN state) are moved to `build/gsmnet/`.
- With `--cbch-combined` the BSC places CBCH on the combined control
  channel at TN0 and leaves SDCCH/8 on TN1. The default places CBCH on TN1.
- With `--two-phase`, each PCU grants a single block for a Packet Resource
  Request even when the phone requests one-phase access. Use `--trace-pcu`
  to capture the request, allocation masks and received frames in
  `build/gsmnet/logs/pcuN.log`. Debug logs include packet data and grow
  quickly. Use disposable local subscribers and stop after the test.
- **Subscribers:** the HLR creates them on first attach; a provisioning loop gives each one the
  virtual SIM's Ki (XOR-3G, `000102…0F`) and the MSISDN from its last nine digits, as the bts
  project's `provision.py` does. `gsmnet.py subscriber IMSI` does it ahead of time, and that
  is required when authentication is on (`--a5 1|3`, `--auth-required`): otherwise the first
  location update finds no Ki, the HLR answers "IMSI unknown" and the stock phones stop trying
  until they are restarted. `stock_check.py` provisions both of its IMSIs first.
- **Supervisor:** one process starts the elements in order (STP, HLR, MGW, MSC, CBC, BSC, SGSN,
  GGSN, trxmux, then one osmo-bts-trx and osmo-pcu per cell) and restarts any that exits, at
  most 20 times; logs go to `build/gsmnet/logs/`.

**GGSN.** osmo-ggsn needs `/dev/net/tun` and `CAP_NET_ADMIN` to make `apn0` (the template's pool
172.16.32.0/24), and the pool routed out. In the VM, once per guest boot for the last two lines:

```sh
sudo setcap cap_net_admin+ep "$(command -v osmo-ggsn)"     # survives a restart
sudo sysctl -w net.ipv4.ip_forward=1
sudo iptables -t nat -A POSTROUTING -s 172.16.32.0/24 -j MASQUERADE
```

`gsmnet.py` skips osmo-ggsn when `gsmnet.tun_error()` reports that it can't make a TUN interface:
a `TUNSETIFF` probe on `/dev/net/tun`, which passes when the probe succeeds or when it fails with
EPERM but osmo-ggsn's file capabilities grant `CAP_NET_ADMIN` (the probe runs unprivileged). Without
a GGSN, GPRS attach works but PDP contexts are rejected and there is no internet or MMS. `gsmnet.py
status` and `ip -br addr show apn0` (172.16.32.1/24) show it running.

**Limits:**
- **One Osmocom network per machine.** The BSC's OML/RSL ports (3002/3003) and the HLR's GSUP port
  (4222) are fixed and bound to all addresses. `gsmnet.py start` checks the fixed ports first and
  refuses to start when another network holds them. On 2026-12-06 the S8.3 spike's network held
  them for most of this task (§3).
- **SGSN patch:** the bts project builds osmo-sgsn with
  `bts/patches/osmo-sgsn-llc-ui-command.patch` (downlink UI frames sent as commands, C/R=1). The
  packaged osmo-sgsn doesn't have it, and without it the stock phones can't attach to GPRS (§3).
  `gsmnet.py start --sgsn PATH` runs a patched build instead; §3 shows how to build one.
- **Not run:** the bts project's MMSC, WAP gateway (Kannel), Squid, dnsmasq and NAT rules
  (operator proxies and MMS centres redirected to local services), and the settings push by SMS.
  They need the GGSN's network.

**What the owner runs on the host** for the complete network (GGSN, internet, MMS, WAP), from the
emulator project, with Docker:

```sh
cd /workspace/pmb887x-emu/bts && docker compose up -d      # needs NET_ADMIN and /dev/net/tun
python3 tools/emu/emu.py start gsm-a … --gsm trxmux --sim-imsi 001010000001000
docker compose down
```

The Docker network uses the same ports as `gsmnet.py`; run one or the other. Without Docker, the
native route works on a host where osmo-ggsn may create `apn0` (root or `CAP_NET_ADMIN`, and
`/dev/net/tun`); the WAP/MMS services are then still missing.

**GPRS IP through a GGSN (FW89's `gprs-ip`): possible in the VM, not run yet.** check.sh's `gprs-ip`
row fetches `https://example.com/` over the built-in cell, too slow for that server's 15.2 s
TLS handshake limit (../browser.md, Open; the slirp gap once blamed for it was the browser's own
close_notify: [not an emulator gap](../emu-gaps/README.md#not-emulator-gaps)). The
other way to run it is the Osmocom network with osmo-ggsn, whose `apn0` TUN gives the host's own
TCP. It was blocked in the Docker container (2026-12-10: `TUNSETIFF` EPERM even as root,
`CapBnd` 0xa80425fb without `CAP_NET_ADMIN`). In the VM a run needs:

1. This prints `TUN ok`:
   ```sh
   python3 -c 'import sys; sys.path.insert(0, "tools/gsmnet"); import gsmnet; print(gsmnet.tun_error() or "TUN ok")'
   ```
2. The GGSN set up as above, and the network started with the patched SGSN:
   ```sh
   python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN   # osmo-ggsn is started (gsmnet.py status)
   ```
3. The phone on that network, and the fetch (`browser_test.py --gprs` drives the built-in cell
   only, so by hand):
   ```sh
   python3 tools/fw89.py flash --board el71 --debug --out tmp/flash-ggsn.bin --no-samples
   python3 tools/emu/emu.py start ggsn --device siemens-el71 --flash tmp/flash-ggsn.bin --serial \
       --gsm trxmux --sim-imsi 001010000001000
   python3 tools/emu/emu.py serial ggsn --send 'fw89 browser fetch https://example.com/\r' --expect 'browser: OK'
   python3 tools/emu/emu.py serial ggsn --send '\r' --expect 'browser: (loaded|failed)' --timeout 120
   python3 tools/emu/emu.py stop ggsn; python3 tools/gsmnet/gsmnet.py stop
   ```
Not run yet. The first thing such a run may meet: in the call test's runs on this network, the
cell's PCU answered none of FW89's uplink blocks (the gap's "Testing around it").

## 2. Stock phones on the built-in cell

### 2.1 Registration, operator, signal

```sh
$E start gsm-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial --gsm-gsmtap 127.0.0.1
$E wait gsm-el71 --seconds 30 && $E shot gsm-el71 tmp/gsm/el71-idle.png
$E serial gsm-el71 --send 'AT+CREG?\r' --expect OK      # and AT+CSQ, AT+COPS?, AT+CIMI, AT+CGSN
```

Both phones camp within the 25 s boot wait. Results (`serial.log`, idle screenshots):

| | EL71 | S75 |
|---|---|---|
| Idle screen | signal bars, GPRS icon, "CC 001 NC 01" | same |
| `AT+CREG?` | `0,1` (home) | `0,1` |
| `AT+CSQ` | 26 (−61 dBm), 25 in a second run | 24 |
| `AT+COPS?` | `0,0,"CC 001 NC 01 "`; numeric `00101` | numeric `00101` |
| `AT+CIMI` | 001010000001000 (virtual SIM default) | same |
| `AT+CGSN` | the phone's own IMEI, recovered from the fullflash (not the emulator default 490154203237518) | – |
| `AT+CGCLASS?` | `"B"` | – |

The operator shows as "CC 001 NC 01" because the phones' operator tables have no name for the
test network 001-01, and the cell sends no network name (no MM Information) and the SIM has no
EF_SPN.

**Bands** (`--gsm-arfcn`, registration checked with `AT+CREG?` 40 s after start):

| Cell | EL71 | S75 |
|---|---|---|
| DCS1800, ARFCN 512 (default) | registered, CSQ 26 | registered, CSQ 24 |
| GSM900, ARFCN 50 | registered, CSQ 25 | registered, CSQ 25 |
| PCS1900, ARFCN 600 (`--gsm-pcs1900`) | registered, CSQ 26 | registered, CSQ 25 |
| GSM850, ARFCN 190 | searching (`0,2`, CSQ 99) | searching (`0,2`, CSQ 99) |

Both phones are 900/1800/1900 tri-band phones as far as known (unverified), which would explain
GSM850; neither the schematics notes nor the bsp state the bands.

```sh
$E capture gsm-band --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    --gsm-arfcn 600 --gsm-pcs1900 --script SCRIPT --out tmp/gsm/bands/el71-1900
# SCRIPT: sleep 40 / send AT+CREG?\r / expect \+CREG: [^\n]*\r\n 30
```

### 2.2 GPRS attach and PDP context

```sh
$E capture gsm-attach --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    --script tools/emu/scripts/stock-gprs-attach.txt --out tmp/gsm/attach
```

The script waits 25 s, checks registration, then `AT+CGATT=1`, `AT+CGDCONT=1,"IP","internet"`,
`AT+CGACT=1,1` and expects `+CGATT: 1`, `+CGREG: 0,1` and an address. It passes on both phones
(exit 0; S75 with `--device siemens-s75 --flash "$FW89_FULLFLASH_S75"`); the address is
10.0.2.15. The stock firmware attaches lazily: `AT+CGATT=1` answers OK at once and the attach
happens with the first PDP context (`+CGATT: 0` and `+CGREG: 0,2` in between).

### 2.3 A page through the host

```sh
python3 -m http.server 18089 --bind 0.0.0.0 --directory tmp/www &
$E capture gsm-browse --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    --gsm-gsmtap 127.0.0.1 --script tools/emu/scripts/stock-el71-browse.txt --out tmp/gsm/browse \
    -- -object filter-dump,id=d,netdev=gsm-net,file=$PWD/tmp/gsm/browse/ip.pcap
```

**No page arrives.** The stock browser profile goes through the UMC WAP gateway 192.168.10.1,
which only the Docker network redirects, so the script first switches the browser's UMC context
to its GPRS access point without a proxy. The browser then opens a TCP connection to
10.0.2.2:18089 (handshake complete), but its 1500-byte request is lost inside the cell, and the
browser shows "Connecting…" until it gives up. Cause and reproducer:
[../emu-gaps/2026-12-06-builtin-cell-large-llc-frames.md](../emu-gaps/README.md#fixed-upstream)
(XID echo accepts N201-U 1520; uplink LLC frames over 251 bytes are dropped).

Scripting notes for the stock EL71: menus remember their last entry (use digit shortcuts: `3` is
Internet in the main menu, `2` is "Enter URL"); in the URL editor digits are long presses and
`.`/`:` are on key 0; the right softkey deletes, but reads "Cancel" (and leaves) when the field
looks empty; a long END opens "Switch off". Switching the phone off in the emulator shows an
upside-down "Internal Bluetooth error" on the way down (not GSM; not followed up).

### 2.4 Calls, SMS, USSD

`ATD1000;` → `OK`, then `NO DIALTONE`. On the air: CM Service Request, **CM Service Reject**
(cause 0x20, service option not supported; `gsm-bts.c:697-705`), Channel Release. SMS and
USSD start the same way and are rejected the same way (source; the EL71 has no SMS text mode,
`AT+CMGF=1` gives `+CMS ERROR`, so SMS was not sent over AT). The built-in cell is for camping and
GPRS only, as `docs/usage.md` says.

### 2.5 GSMTAP

`--gsm-gsmtap 127.0.0.1` sends a copy of the cell's air traffic to UDP 4729.
`gsmtap.py capture` stores it as a pcap Wireshark decodes; `gsmtap.py summary --messages` counts
it. EL71, boot, registration, then the AT session of §2.2 (about 3 minutes):

| Channel | Direction | TS | Frames | Contents |
|---|---|---|---|---|
| BCCH | DL | 0 | 198 | SI1 34, SI2 53, SI3 39, SI4 39, SI13 33 |
| CCCH | DL | 0 | 2163 | Paging Request 1 (empty) 2159, Immediate Assignment 4 |
| RACH | UL | 0 | 4 | 1 location update, 3 packet access |
| SDCCH/4 | DL / UL | 0 | 44 / 5 | SABM [Location Updating Request], UA, LU Accept, Channel Release, DISC, fill frames |
| SACCH/4 | DL | 0 | 22 | SI5, SI6 |
| PACCH | DL / UL | 7 | 2533 / 8 | packet assignments, uplink acks, polls; DL mostly dummy blocks while the phone listens |
| PDTCH | DL / UL | 7 | 14 / 12 | GMM attach, SM PDP activation (in LLC; `gsmtap.py llc` reassembles the uplink) |

The S75 shows the same picture. What the GSMTAP copy leaves out (source, `gsm-bts.c`,
`gsm-bts-gprs.c`): FCCH/SCH, dummy bursts, timeslots 1–6, uplink SACCH, blocks that fail CRC.
Downlink blocks are only produced, and copied, when the phone listens to them, so the counts
follow the phone's receive schedule, not a real BCCH/CCCH rate. Signal and SNR fields are 0.

## 3. Stock phones on the Osmocom network

The network ran natively with `gsmnet.py` once S8.3's network had stopped (§1.2). Phone A is the
EL71 (IMSI 001010000001000, number 1000), phone B the S75 (IMSI 001010000001001, number 1001), each
on its own cell (ARFCN 512 and 517). `tools/gsmnet/stock_check.py` drives both over AT commands and
records audio (`--wav`) and screenshots:

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN       # see "SGSN patch" below
python3 tools/gsmnet/stock_check.py --out tmp/gsm/osmo [--skip sms,call,gprs]
python3 tools/gsmnet/gsmnet.py stop
```

| Check | Result | Evidence (in `tmp/gsm/`) |
|---|---|---|
| Registration | both phones: `+CREG: 0,1`, `+COPS: 0,0,"CC 001 NC 01 "` within 25 s. The MSC counts 2 location updates completed, 0 failed; the HLR lists both IMSIs attached for CS and PS (`CSPS`) with MSISDN 1000 and 1001; the MSC gives each a TMSI | `osmo-full/check.log`, `msc-stats.txt`, `hlr-subscribers.txt` |
| SMS A → B | works. The EL71 has no text mode, so the script sends a PDU (`AT+CMGS`, GSM 7-bit "FW89 S8.1"): `+CMGS: 0`. The MSC counts "SMS MO 1 submitted", "SMS MT 1 delivered"; the S75 shows "1 new message". The S75 keeps incoming SMS in phone memory, which `AT+CPMS?`/`AT+CMGL` don't list (they only see the SIM's `"SM"` store), so the check reads the MSC's counter; the S75 also rejects `AT+CNMI=1,1,0,0,0` | `osmo-full/b-sms.png`, `msc-stats.txt`, `*-serial.log` |
| Voice call A → B | works: `ATD1001;` → `OK`, B gets `RING`, `ATA` → `OK`, A's `AT+CLCC` shows the call active, both screens show the connected call. The MSC counts "MO Calls 1 setup, 1 connect ack", "MT Calls 1 setup, 1 connect". The BSC has both phones on TCH/F (TS2) with `SPEECH_V1` (FR); the EL71 reports RXLEV −59 dBm, RXQUAL 0, TA 0, MS power 6 dBm | `osmo-full/{a,b}-call.png`, `bsc-lchans.txt` |
| Call audio | both WAVs are recorded but carry no speech: the uplinks are digital silence because the microphone model always delivers zeros ([gap](../emu-gaps/2026-12-06-microphone-input-silent.md)). The EL71's earpiece gets the decoded far-end silence (about −82 dBFS of codec noise, not zeros), so its downlink speech path runs; the S75's earpiece gets exact zeros after it answers (it also has the [measurement gap](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md) on unciphered calls) | `osmo-full/{a,b}-audio.wav`, `tools/emu/audio.py info` |
| GPRS attach, packaged osmo-sgsn | **fails.** Run 1: authentication repeats, then "GMM ATTACH REJECT: MS identity cannot be derived by the network"; run 2: authentication repeats for 150 s and `AT+CGACT` never answers | `osmo-default/net-logs/sgsn.log`, `osmo-sms-gprs/` |
| GPRS attach, patched osmo-sgsn | works: `+CGATT: 1`, `+CGREG: 0,1`. The PDP context is rejected (`+CME ERROR: unspecified GPRS error`; SGSN "Create PDP ctx req timed out", "ACTIVATE PDP CONTEXT REJ: Network Failure") because there is no GGSN | `osmo-full/`, `osmo-gprs-patched/` |
| IP data, MMS | not possible in the container: no GGSN (§1.2) | – |
| PDP context with the GGSN (VM, 2026-12-14) | works: `stock_check.py` printed PASS for every check, the PDP context included (EL71v45 as A, S75v40lg1 as B, patched osmo-sgsn); the SGSN logged "Create PDP Context" for A. No data was sent over it | `tmp/stockcheck-vm/` |

`stock_check.py` printed PASS for every check of the full run (`osmo-full/check.log`) except the
PDP context, which can't work without a GGSN; the script now reports that check as SKIP when
there is no `/dev/net/tun` (changed after the run).

**SGSN patch.** The bts project builds osmo-sgsn with `patches/osmo-sgsn-llc-ui-command.patch`,
which sends downlink LLC UI frames with C/R=1 (as commands). The stock phones evidently need it:
without it they keep answering the same authentication request and never finish the attach. The
patched binary was built from the Ubuntu source package without installing it, in `tmp/`; the
patch is applied from the emulator's checkout and not copied into FW89 (the bts project has no
licence file):

```sh
echo "deb-src [signed-by=/usr/share/keyrings/osmocom-latest.gpg] $R/ ./" \
    | sudo tee /etc/apt/sources.list.d/osmocom-latest-src.list    # $R as in §1.2
sudo apt-get update && sudo apt-get install -y dpkg-dev
sudo apt-get build-dep -y osmo-sgsn && apt-get source osmo-sgsn     # 1.13.2
cd osmo-sgsn-1.13.2 && patch -p1 < /workspace/pmb887x-emu/bts/patches/osmo-sgsn-llc-ui-command.patch
DEB_BUILD_OPTIONS="nocheck nodoc" dpkg-buildpackage -b -uc -us
dpkg-deb -x ../osmo-sgsn_1.13.2_amd64.deb extract     # PATCHED_SGSN=extract/usr/bin/osmo-sgsn
```

This is a fact about the stock firmware's LLC on a real Osmocom core, not an emulator gap: FW89's
LLC (G2) should accept downlink UI frames with either C/R value.

## 4. What is modelled

From the sources (file:line in `qemu/hw/gsm/` unless stated) and the runs above. "Osmocom"
means the BTS side is real osmo-bts-trx: the emulator only supplies bursts through
`gsm-osmotrx.c` (`--gsm-osmotrx`, or `--gsm-trxmux` via `bts/trxmux/trxmux.py`).

| Feature | Built-in cell | Osmocom network | Evidence |
|---|---|---|---|
| Air interface | GMSK bursts as IQ samples at 4 samples/symbol into the baseband; the real DSP equalises | same | `gsm-air.c:32-149` |
| Bands | GSM850 128–251, P-GSM 0–124, E-GSM 975–1023, DCS1800 512–885, PCS1900 512–810 (`--gsm-pcs1900`); no R-GSM, GSM450/480 | DCS1800, ARFCN 512 + 5·cell | `gsm-network.c:22-28`; `bts/services/stack.py` |
| Tuning | 200 kHz raster ±100 Hz; on-raster other ARFCNs get noise, off-raster exact zeros | same | `gsm-network.c:7-41`, `gsm-air.c:181-231` |
| Cell identity | 001-01, LAC 1, CI 0, RAC 0, BSIC 0 (TSC 0) | 001-01, LAC 1, CI = cell number, BSIC 0 | `gsm-bts.c:120-124,336-337`, `gsm-bts.h:12-13` |
| Channel combination | TS0 CCCH+SDCCH/4 (only subchannel 0 used), TS7 PDCH, TS1–6 dummy | TS0 CCCH+SDCCH/4, TS1 SDCCH/8+CBCH, TS2–5 dynamic TCH/F/PDCH, TS6–7 PDCH | `gsm-bts.c:39-46,881-909,1097-1127`; `bts/config/osmo-bsc-bts.cfg` |
| System information | SI1, 2, 3, 4, 13 on BCCH; SI5, 6 on SACCH; SI2bis/ter/quater, 7, 8, 9 not sent | osmo-bsc's full set | `gsm-bts.c:636-649,848-879` |
| RACH control | max retrans 7, Tx-integer code 9, all access classes, no re-establishment | osmo-bsc | `gsm-bts.c:338-343` |
| Location update | LU Accept with LAI only: no TMSI, no authentication, no ciphering; T3212 0 (no periodic LU) | real MSC/HLR: TMSI; authentication with the virtual SIM's XOR test algorithm works (`--a5 1`, §5) | `gsm-bts.c:685-710,100-108` |
| Paging | never (CCCH filler is an empty Paging Request 1) | real; MT calls and SMS page the S75 successfully | `gsm-bts.c:577-634` |
| Calls, SMS, USSD | CM Service Reject 0x20; SAPI 3 dropped | real (MSC, internal MNCC, SMSC) | `gsm-bts.c:697-705,766`; §2.4 |
| TCH/F, FACCH, speech | none | osmo-bts-trx; calls connect on TCH/F (dynamic TS2), RTP through the MGW. Speech content can't be checked: the microphone delivers zeros ([gap](../emu-gaps/2026-12-06-microphone-input-silent.md)) | §3 |
| Speech codecs | – | FR and EFR work; AMR is assigned but the call drops (radio link timeout, [gap](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)); HR not tried | §5 |
| Timing advance | always 0; uplink burst found anywhere in a 156-symbol window | the emulator reports a real ToA from the burst position; no propagation delay, so TA stays 0 | `gsm-bts.c:557`, `gsm-coding.c:254-283`, `gsm-osmotrx.c:306` |
| Power control | MS power level fixed at 5 on SACCH, the phone's TX level is ignored | uplink RSSI fixed −60 dBm, C/I 30 dB; downlink attenuation ignored | `gsm-bts.c:198,852`, `gsm-osmotrx.c:26-27,184-201,311-314` |
| Downlink level | fixed −60 dBm in every RF chip model, about 50 dB SNR, no fading, no frequency offset; uplink has no noise | same | `hd15515x/hd15515x.c:36`, `gsm-air.c:16-23` |
| Measurement reports | uplink SACCH not decoded | forwarded to osmo-bts: EL71 RXLEV −59 dBm, RXQUAL 0, TA 0; the S75's are flagged invalid on unciphered calls ([gap](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md)) | `gsm-bts.c:1097-1106`; §3 |
| Neighbours, reselection, handover | none: empty BA lists, one cell | none: each phone hears only its own cell's ARFCN | `gsm-bts.c:450,871-876`; `gsm-osmotrx.c:266` |
| DTX | MS told not to use DTX; no downlink DTX | osmo-bts | `gsm-bts.c:109,125` |
| A5 ciphering on the air | none | A5/1 works (Ciphering Mode Complete decodes, calls and SMS run ciphered). The DSP cipher peripheral also models A5/2 and A5/3, but the phones offer A5/1 (EL71) or A5/1+A5/2 (S75) only | `hw/arm/pmb887x/dsp/peripheral/cipher.c:68-277`; §5 |
| GPRS ciphering | none (LLC plaintext, no authentication) | GEA0/GEA3 offered by the SGSN by default; phone side GEA1/2 (`gea.c`) and GEA3 (KGCORE) | `gsm-bts-gprs.c:462-472,479-512`, `hw/arm/pmb887x/gprscu.c:79-100`, `bts/.env.default` |
| GPRS coding schemes | CS-1 only | osmo-pcu chooses CS-1–4 | `gsm-bts-gprs.c:95,1574,1601` |
| Multislot | ignored: one timeslot (TS7) | osmo-pcu allocates per multislot class over TS2–7 | `gsm-bts-gprs.c:1061-1065,1103-1107` |
| RLC/MAC | one uplink and one downlink TBF, acknowledged mode, window 64, dynamic allocation, RRBP N+13, one- and two-phase access | osmo-pcu | `gsm-bts-gprs.c:15-49,1214-1281,1474-1556` |
| LLC | UI only, N201-U 500, XID echoed; uplink frames over 251 bytes dropped | osmo-sgsn; the stock phones attach only with the bts project's C/R patch (§3) | [gap](../emu-gaps/README.md#fixed-upstream) |
| SNDCP | unacknowledged, segmentation both ways; no V.42bis/RFC 1144 compression | osmo-sgsn | `gsm-bts-gprs.c:635-699` |
| GMM, SM | Attach and RAU accepted (no P-TMSI, periodic RAU off); one PDP context, IPv4 10.0.2.15, DNS 10.0.2.3, APN not checked | real; GGSN 172.16.32.0/24 (needs tun) | `gsm-bts-gprs.c:479-633` |
| EDGE (EGPRS) | no (SI13 has no EGPRS extension; no MCS) | doesn't work: on an EDGE cell the phone acks its EGPRS uplink TBF and never sends ([gap](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)); the TRX link takes only 148-bit (GMSK) downlink bursts | `gsm-bts-gprs.c:512-538`, `gsm-osmotrx.c:184-202`; §5 |
| GSMTAP | yes (§2.5) | no (emulator side) | `gsm-bts.c:49-53,587-613` |
| Several phones | no | one cell per phone, shared core | `bts/trxmux/trxmux.py` |
| SIM | GSM 11.11 virtual card: SELECT, GET RESPONSE, STATUS, READ/UPDATE BINARY and RECORD, SEEK, INCREASE, INVALIDATE, REHABILITATE, RUN GSM ALGORITHM, CHV commands, TERMINAL PROFILE, FETCH, TERMINAL RESPONSE, ENVELOPE; not SLEEP | same | `hw/smartcard/gsm-sim.c:511-577` |
| SIM files | ICCID; DF_GSM: LP, IMSI, Kc, PLMNsel, HPLMN, ACMmax, SST, ACM, PUCT, CBMI, KcGPRS, LOCIGPRS, BCCH, ACC, FPLMN, LOCI, AD, Phase; DF_TELECOM: ADN (250), FDN, SMS (20), CCP, MSISDN, SMSP (SMSC +1234), SMSS, LND, EXT1/2. No SPN, ECC, GID, USIM | same | `hw/smartcard/gsm-sim.c:182-317` |
| SIM authentication | TS 34.108 XOR test algorithm, Ki `--sim-ki` (default 000102…0F); ATR `3B 10 95`; SIM Toolkit menu "Virtual SIM" with one info item | same; HLR provisioned with XOR-3G | `hw/smartcard/gsm-test-algorithm.c`, `gsm-sim-toolkit.c:92-204`, `gsm-sim.c:141` |
| SIM persistence | `--sim-storage FILE` (JSON: files, PIN state; not IMSI or Ki) | same | `docs/sim-card.md` |
| IMEI | NOR flash OTP1; for a Siemens fullflash the emulator recovers the phone's own IMEI (bootcore or EEPROM blocks 76/5009); `--siemens-imei` sets one | same | `src/siemens/fullflash.cpp:199-300`, `src/siemens/otp.cpp:10-22` |

## 5. Osmocom settings that can be varied

`gsmnet.py start` options; each changes only the rendered copies in `build/gsmnet/cfg/`. Every
row was run with both stock phones and `stock_check.py` (patched SGSN); the runs' logs are in
`tmp/gsm/var-NAME/` (`check.log`, `cfg/`, `net-logs/`, `bsc-lchans.txt`, debug logs taken
from the VTYs where noted).

| Option | Changes | Stock phones | Run |
|---|---|---|---|
| (none) | template defaults: A5/0, FR, GPRS | register, call on TCH/F `SPEECH_V1` | `base` |
| `--a5 1` | BSC and MSC `encryption a5 0 1`; MSC `authentication required` | **work**: authentication (XOR test algorithm), Ciphering Mode Command with A5/1 and Ciphering Mode Complete from both phones; SMS and call work ciphered. Needs the subscribers provisioned before the phones start (§1.2) | `a5-1`, `a5-1-debug` (MSC, BSC debug) |
| `--a5 3` | the same with `0 3` | register and call, **unciphered**: neither phone offers A5/3 ([hw](../hw/radio-capabilities.md)), so the network falls back to A5/0 | `a5-3` |
| `--codecs efr,fr` | BSC `codec-list fr2 fr1` | **work**: call on TCH/F `SPEECH_EFR` | `efr` |
| `--codecs amr,fr` | BSC `codec-list fr3 fr1` | **fail**: TCH/F `SPEECH_AMR` is assigned, then both phones drop on radio link timeout ([gap](../emu-gaps/2026-12-06-amr-call-radio-link-timeout.md)) | `amr` (MSC, BSC debug) |
| `--codecs fr,efr,amr` | BSC `codec-list fr1 fr2 fr3` | call on FR: the BSC takes the first codec of its list that the MSC permits, so the option's order is the preference order | `codecs` (MSC, BSC debug) |
| `--egprs` | BSC `gprs mode egprs` | register; **GPRS attach fails**: the phones announce EDGE, the PCU assigns EGPRS uplink TBFs, the phone acknowledges and never sends ([gap](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)) | `egprs` (PCU debug), `egprs-2` |
| `--no-gprs-ciphering` | SGSN `auth-policy accept-all`, no GEA | attach works (`+CGATT: 1`); PDP rejected as always without a GGSN. With the default (GEA0/GEA3 offered) attach also works | `nociph` |
| `--cells N` | cells for N phones (default 2) | – | – |
| a second cell for one phone | **not possible:** trxmux gives each phone its own cell and the emulator hears only that cell's ARFCN, so neighbour measurements, reselection and handover can't be tested | – | – |

Seen in every run: osmo-bts logs "We were N FN slower/faster than TRX, compensated" and osmo-pcu
"Detected FN jump" (hundreds per run), because the emulator's frame clock is emulated time and
drifts against the host clock. It didn't break registration, calls or GPRS.

## 6. Recommendations for G1 and G2

- **G1 on the built-in cell first.** It is deterministic, needs nothing, and has GSMTAP: FCCH/SCH
  sync, BCCH, the RACH, SDCCH/4 and the location update can all be compared frame by frame with
  the stock firmware's capture (§2.5). The SIM model covers everything a G1 SIM driver needs
  (GSM 11.11 file system, CHV, RUN GSM ALGORITHM).
- **FW89 on A5/1 (2026-12-15, second pass):** with T1 in the DSP's frame words
  ([hw/gsm-l1-dsp.md](../hw/gsm-l1-dsp.md) fact 45) both FW89 phones register on `--a5 1` and a
  ciphered call between them reaches active; the stock had done so all along (§3). The emulator's
  cipher unit takes A5's frame count from the words the DSP firmware loads from the shared words
  2–4 (`qemu/hw/arm/pmb887x/dsp/peripheral/cipher.c`, read only): a constant T1 keyed every block
  for another frame, and no emulator gap showed it. See the [results](../gsm.md#network-results)
  and [open gaps](gsm-gap-list.md).
- **What the built-in cell can't show:** authentication, ciphering, TMSI, paging and anything
  timing- or level-dependent (TA, power control, measurement reports, RXLEV changes). These need
  the Osmocom network (authentication, A5/1, TMSI, paging) or hardware (TA, levels).
- **G1 on Osmocom:** the stock phones show that authentication (XOR test algorithm against the
  virtual SIM), A5/1 ciphering, TMSI allocation and paging all work there, so G1 can be tested
  against them; announce A5/1 only, like the EL71. Until 2026-12-15 no FW89 check ran on an A5/1
  network, and the first one (§7) found that FW89's ciphering had never worked: two faults, both
  now fixed, ciphering itself still partial ([gsm-gap-list.md](gsm-gap-list.md), gap 1). The acceptance "HLR shows the IMSI attached"
  can use `gsmnet.py vty hlr show subscriber imsi …` and `vty msc show subscriber cache`. With
  authentication on, provision the IMSI first (`gsmnet.py subscriber IMSI`).
- **Use the EL71 as the reference phone.** The S75 sends invalid measurement reports on
  unciphered traffic channels ([gap](../emu-gaps/2026-12-06-s75-tch-measurements-invalid.md));
  run S75 calls with `--a5 1`.
- **G2 on the built-in cell, with care:** GMM attach, PDP context, CS-1 RLC/MAC and SNDCP work,
  but the LLC gap limits uplink IP packets to about 240 bytes. FW89's LLC must negotiate N201-U
  properly and must not shrink its MSS for this emulator (D13); large transfers need the Osmocom
  network with a GGSN, which the VM runs (§1.2). CS-2–4 and
  multislot exist only on the Osmocom network.
- **G2 on Osmocom:** run the bts project's patched osmo-sgsn (`gsmnet.py start --sgsn`, §3);
  FW89's LLC should accept downlink UI frames with either C/R value, so that it also works with
  an unpatched SGSN (the stock firmware doesn't). FW89 should announce GPRS only, without an
  EGPRS multislot class, until the [EGPRS gap](../emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md)
  is fixed.
- **G4 later:** test calls with FR or EFR (`--codecs efr,fr`); AMR drops in the emulator, and no
  call can carry speech until the microphone model delivers sound. `stock_check.py` is the
  template for FW89's own two-phone checks: it drives any firmware that speaks the same AT
  commands.
- **Tooling:** keep GSMTAP captures of the stock phones as the reference for G1/G2
  (`gsmtap.py capture`/`summary`/`llc`); FW89's layer 1 can be checked against them without
  any Siemens data entering the repository (the captures stay in `tmp/`).
- **Schedule the Osmocom runs:** only one Osmocom network can run per machine, so G-phase tasks
  that need it (and S8.3) should not run at the same time, or should share one network.

## 7. FW89 on the Osmocom network: ciphering (2026-12-15)

The gaps between FW89 and the GSM standard, with the stock firmware as the reference, are in
[gsm-gap-list.md](gsm-gap-list.md). This section is what the runs for it add to the pages above.

**A check on a ciphering network.** The tests of §5's table ran with the stock phones; FW89's own
rows in `scripts/check.sh` (`gsmnet-call`, `-pair`, `-release`, `-sms`) all ran with A5/0. The row
`gsmnet-cipher` starts the two-cell network with `--a5 1` (the MSC then requires authentication;
the subscribers get their Ki before the phones start) and requires both FW89 phones to
authenticate, have the location update accepted on the ciphered SDCCH and get a TMSI:

```sh
python3 third_party/siegsm/test/emu/gsmnet_cipher.py --no-build            # PASS
python3 third_party/siegsm/test/emu/gsmnet_sms.py --a5 1 --no-build        # FAIL: gap 1
```

`gsmnet_pair.py`'s harness takes `--a5 0|1|3` for any test built on it.

**What the stock EL71 sends to cipher** (its trace on that network, `--trace-io DSP --trace-log
DSP`): one CIPH_KEY on pipe 2 with CIPH = 1 for A5/1 and Kc, and nothing else ever: every CCH_RX
and CCH_TX keeps CIPH 0xFFFF, before, during and after the ciphered channel, and BCCH and paging
are read again after one BB_OFF. Written up as hw/gsm-l1-dsp.md fact 44. A stock trace of the
phone on an A5/1 network is therefore the reference for the next step, the same way §2.5's
GSMTAP capture is for the plain signalling; it is not kept in the repository.

**Limits met in these runs:**

- **The BTS's clock against the emulator's.** "We were N FN faster/slower than TRX" is logged
  continuously; at an emulator's start the BTS now and then decides "TRX clock skew too high" and
  exits, and the supervisor restarts it. A phone that sends its RACH in that minute gets no
  Immediate Assignment and its location update times out. Runs that start the emulators within
  seconds of the network (the test scripts) meet it less than a run that adds a phone to a
  running network. On a loaded host (other builds in parallel) a test can fail this way without
  the firmware being at fault: rerun before reading a failure as one.
- **Network-side debugging is not at hand.** `gsmnet.py vty ELEMENT COMMAND` changes the logging
  of the VTY session only, not of the element's log file, so LAPDm and RSL debug lines were not
  obtained; the BTS could be given `gsmtap-sapi sacch/facch/...` in the rendered copy of its
  configuration and a decoder used on the capture, but there is no tshark on the guest.
- **Building in a fresh worktree** needs what the main checkout already has: the venv on `PATH`
  (fontTools for the UI fonts), `pnpm --dir tools/fw89img install` and `pnpm --dir tools/fonts
  install`, and a host that runs 32-bit programs for the phoneME step (the VM guest needs
  binfmt_misc mounted).

