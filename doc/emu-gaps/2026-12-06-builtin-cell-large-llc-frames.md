# Built-in cell: uplink LLC frames over 251 bytes are dropped, and XID accepts N201-U 1520

- Phone(s): el71 (s75 not tried; the cell code is phone-independent)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  `build-fresh/pmb887x-emu`
- Found by: task S8.1
- Status: open for the emulator. FW89's stack limits its N201-U to 240 so that pages load on the
  web emulator (the owner's decision, D62); the gap stays for the stock firmware.

## What happens

On the built-in cell (`--gsm` default), the stock EL71 browser opens a TCP connection to a host
server through GPRS, but its HTTP request never reaches the host. The phone shows "Connecting…"
until it gives up.

1. The phone sends an LLC XID on SAPI 3 proposing **N201-U = 1520**. The cell echoes every XID
   back unchanged (`qemu/hw/gsm/gsm-bts-gprs.c:743-751`, `llc_handle_xid`), so the phone takes
   1520 as agreed. The cell's own limit is `LLC_N201_U` 500 (`gsm-bts-gprs.c:154`).
2. Small IP packets (SYN 48 bytes, ACK 40 bytes) arrive at the host. The handshake completes.
3. The request is one 1500-byte IP packet. The phone sends it as one 1510-byte LLC UI frame
   (4-byte SNDCP header, no SNDCP segmentation), retransmitted four times. All its RLC blocks are
   received and acknowledged on the air (GSMTAP shows them, with BSNs in sequence).
4. The cell reassembles uplink LLC frames in `GSMBtsUplinkTbf.llc`, a `GSMBtsMessage` of
   `GSM_L3_MAX_BYTES` = **251 bytes** (`gsm-bts-gprs.c:297`, `gsm-bts.h:18,74-75`). When a frame
   grows past that, `rlc_uplink_deliver_block` resets the buffer and returns
   (`gsm-bts-gprs.c:874-877`). The rest of the frame is then parsed as new frames and fails the
   FCS check. Nothing is passed to SNDCP, and nothing reaches slirp.

Evidence (text summaries, from the reproducer below):
- [el71-browse-llc-uplink.txt](2026-12-06-builtin-cell-large-llc-frames.assets/el71-browse-llc-uplink.txt):
  the phone's uplink LLC frames, including the XID and the 1510-byte UI frames.
- [el71-browse-ip.txt](2026-12-06-builtin-cell-large-llc-frames.assets/el71-browse-ip.txt):
  everything that crossed the cell's netdev. The handshake is there; the request is not.

Downlink is not affected the same way: the cell segments downlink IP packets with SNDCP into
500-byte LLC frames (`sndcp_send`, `gsm-bts-gprs.c:674-699`).

## What should happen

- **N201-U:** in an XID exchange the network answers with the value it supports, not just the
  phone's proposal (3GPP TS 44.064, XID parameter negotiation). The phone would then segment the
  1500-byte packet with SNDCP (TS 44.065, segmentation of N-PDUs).
- **Buffer size:** the reassembly buffer should hold at least the agreed N201-U plus the LLC
  header and FCS. `GSMBtsLlcFrame` (`LLC_MAX_BYTES`, `gsm-bts-gprs.c:156,273-276`) already has
  that size and is used for the downlink.
- **Stock behaviour on real networks:** the same EL71 firmware browses on real GPRS networks
  (the owner's phone, and `bts/README.md` for the emulator's Osmocom network). There the SGSN
  negotiates N201-U.

## Minimal reproducer

From the repository root, with nothing else using UDP port 4729 or TCP port 18089:

```sh
mkdir -p tmp/llc && python3 -m http.server 18089 --bind 0.0.0.0 --directory tmp/llc &
python3 tools/gsmnet/gsmtap.py capture tmp/llc/gsmtap.pcap --pidfile tmp/llc/gsmtap.pid &
python3 tools/emu/emu.py capture gsm-llc --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --serial --gsm-gsmtap 127.0.0.1 --script tools/emu/scripts/stock-el71-browse.txt \
    --out tmp/llc -- -object filter-dump,id=d,netdev=gsm-net,file=$PWD/tmp/llc/ip.pcap
kill $(cat tmp/llc/gsmtap.pid); kill %1
python3 tools/gsmnet/gsmtap.py llc tmp/llc/gsmtap.pcap   # XID N201-U=1520, UI frames of 1510 bytes
python3 tools/gsmnet/gsmtap.py ip tmp/llc/ip.pcap        # handshake only, no HTTP request
```

The script points the browser's "UMC" context at its GPRS access point without the WAP proxy,
then opens `http://10.0.2.2:18089/`. The run takes about 4 minutes. `tmp/llc/page.png` shows
"Connecting…", and the server prints no request.

## Effect on FW89

- **Stock comparison:** no page can be fetched through the built-in cell with the stock browser.
  The GPRS attach, PDP context and small packets work (`tools/emu/scripts/stock-gprs-attach.txt`).
- **G2:** FW89's own LLC must not rely on the cell to reject a large N201-U. Until this is fixed,
  data tests on the built-in cell can only use IP packets that fit in a 251-byte LLC frame
  (about 240 bytes of IP). That limits TCP to a small MSS. FW89 must not lower its MSS for this
  emulator (D13); larger transfers are tested on the Osmocom network instead.
- [../research/emulator-gsm.md](../research/emulator-gsm.md) §2.3 has the full built-in cell
  results.
