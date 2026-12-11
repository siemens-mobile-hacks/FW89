# The built-in cell assigns a downlink TBF on the PACCH to a phone that has left the packet channel

- Phone(s): el71 (any phone on the built-in cell)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  `build-fresh/pmb887x-emu`
- Found by: the GPRS HTTPS task (2026-12-10), `browser_test --gprs`
- Status: open, minor since 2026-12-11. Most of what it cost was FW89's: RLC/MAC never got SI13
  and ran T3192 at 0 ms, so the phone left the PDCH at its final PACKET DOWNLINK ACK/NACK (fn
  4530 below) while the cell kept it there for the 1.5 s it broadcasts. With SI13 forwarded the
  phone stays for T3192 and makes no CCCH access in it, and the proposed fix below (built
  locally, /workspace/pmb887x-emu-local/patches/0002) no longer changes the example.com timeline
  (doc/browser.md, Open). The cell's behaviour is still wrong for an MS that ends T3192 early for
  a CCCH access.

## What happens

After a downlink TBF ends, the cell treats the phone as still on the packet channel for T3192
(325 frames, 1.5 s, the value its SI13 broadcasts) and sends the next downlink assignment as a
PACKET DOWNLINK ASSIGNMENT on the PACCH. It keeps doing so after the phone has made a packet
access on the CCCH in that window, that is after the phone has shown that it left the packet
channel, and after the uplink TBF that access set up has been released. The phone, back on the
CCCH, never hears the assignment; the cell then sends the TBF's blocks and polls into the empty
channel, and the data only gets through when the network side sends it again.

`qemu/hw/gsm/gsm-bts-gprs.c`:
- `rlc_downlink_finish()` (line 1367) sets `dl->released_recently` and `dl->release_frame`;
- `rlc_downlink_is_t3192_running()` (1247–1251) is true for 325 frames after that, whatever
  happened since; nothing clears `released_recently`: not `gsm_bts_gprs_handle_rach()` (1214,
  the phone's CCCH packet access, which starts the uplink TBF with `rlc_uplink_start()`), not
  `rlc_uplink_release()` (888);
- `rlc_downlink_assign()` (1266) takes the PACCH when `gprs->ul.active || t3192_running`, and
  the fallback to the CCCH in `gsm_bts_gprs_update_timers()` (1501–1505) checks the same stale
  window, so it doesn't catch it.

Seen in every `https://example.com/` fetch (2026-12-10, GSMTap of the cell and a pcap of its
netdev; frame numbers from GSMTap):

| fn | Event |
| --- | --- |
| 4519–4532 | the DNS answer's downlink TBF; the phone's final PACKET DOWNLINK ACK/NACK at 4532: T3192 runs to 4857 |
| 4530 | the phone leaves the packet channel (`telephony: gprs pdch off fn 4530`) |
| 4553, 4555 | the phone's RACH for its SYN, the cell's IMMEDIATE ASSIGNMENT (CCCH) |
| 4662–4740 | the SYN's uplink TBF; the phone's PACKET CONTROL ACK at 4740 releases it; the phone leaves the channel again (fn 4745) |
| about 4772 | the server's SYN-ACK reaches the cell (0.33 s after the SYN) |
| 4792 | PACKET DOWNLINK ASSIGNMENT on the PACCH (T3192 "running") |
| 4844–5100 … | the SYN-ACK's three blocks, then block 0 again with polls, unanswered |
| +6.5 s | slirp sends the SYN-ACK again; that one gets through via the CCCH |

With a server close to the host (the SYN-ACK back within the uplink TBF, 0.07 s) the same
assignment goes out while the phone is still on the channel, and the connect takes 1.3 s
instead of 8–8.5 s.

## What should happen

A packet access on the CCCH ends the network's view of the previous downlink TBF's T3192: the
phone has left the PDCH to make it (3GPP TS 44.060: an MS in packet idle mode listens to the
CCCH, and a downlink TBF for it is established there). A downlink
assignment after the uplink TBF it set up was released goes on the CCCH (IMMEDIATE ASSIGNMENT),
as `rlc_downlink_assign()` does when neither condition holds.

Proposed fix: clear `gprs->dl.released_recently` in `gsm_bts_gprs_handle_rach()` for a packet
access (one-phase and single-block), so that `rlc_downlink_is_t3192_running()` is false from
then on; then the PACCH is used only while `ul.active`, and the fallback at 1501–1505 moves an
assignment still pending at the uplink's release to the CCCH.

## Minimal reproducer

```sh
python3 tools/fw89.py flash --board el71 --debug --out tmp/flash-gprs.bin --no-samples
python3 tools/emu/emu.py start gprs-pacch --device siemens-el71 --flash tmp/flash-gprs.bin \
    --serial --gsm-gsmtap 127.0.0.1      # a GSMTap collector on 127.0.0.1:4729
python3 tools/emu/emu.py wait gprs-pacch --serial 'Rx SM Activate PDP Context Accept' --timeout 150
python3 tools/emu/emu.py serial gprs-pacch --send 'fw89 browser fetch https://example.com/\r' \
    --expect 'browser: (loaded|failed)' --timeout 120
```

In the GSMTap capture: the DNS answer's downlink TBF, the RACH and uplink TBF of the SYN, then a
PACKET DOWNLINK ASSIGNMENT on timeslot 7 after the uplink's PACKET CONTROL ACK and data blocks
with BSN 0 repeated, with no PACKET DOWNLINK ACK/NACK from the phone; the phone's serial log
shows `gprs pdch off` before the assignment. Any server whose SYN-ACK takes longer than the
SYN's uplink TBF, within 1.5 s of a downlink TBF, does it.

## Effect on FW89

Every TCP connect to a distant server right after a DNS lookup costs about 6.5 s more. Since
2026-12-11 it is what keeps `https://example.com/` from finishing its TLS handshake within its
server's 15.2 s (doc/browser.md, Open, GPRS): FW89's side now gets the client's Finished to the
server 18.8–22.0 s after slirp's connect, 7–8 s of it the wait for the SYN-ACK; with the
SYN-ACK heard the first time the same steps take about 13.7 s (about 17 s when libosmo-gprs
holds the Finished for T3180, doc/browser.md). Still seen in every fetch on 2026-12-11 (the
ClientHello reaches the server 8.6–9.8 s after the connect). FW89 does not work
around it (D62).
