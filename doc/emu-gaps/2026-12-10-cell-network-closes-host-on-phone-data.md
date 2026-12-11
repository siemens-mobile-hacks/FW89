# Not an emulator gap: the "host connection ended by the phone's data" was FW89's own close_notify

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bts 01955ac), binary
  `build-fresh/pmb887x-emu`, linked against the system libslirp 4.9.1
- Found by: task G2 (`browser_test --gprs`); closed by the GPRS HTTPS task (2026-12-10)
- Status: closed, not an emulator gap: the browser's fetch timer (fixed in FW89, SDK 0.11)

## What was reported

Over the built-in cell's GPRS, a `https://` fetch whose phone sent a second TCP data segment
during the download never completed: the host application's `recv()` returned end of file when
that segment arrived, the segment was retransmitted for 19 s without an acknowledgement, and
the browser ended with *No answer in time*. The report put the cause in slirp.

## What it really was

The phone's second segment was a TLS **close_notify** alert, sent by the browser itself because
its fetch had already timed out. The host application's end of file is its TLS library's answer
to close_notify; slirp only forwarded it.

`apps/browser/fetch.c` measured the answer's "20 s without data" (`FETCH_TIMEOUT_MS`) from the
start of the fetch, before DNS, the connect and the handshake, and counted only whole decrypted
TLS records as data. Over this cell the handshake and the request took about 13 s, and the
answer's first record (8295 bytes, the whole 8 KiB page) takes about 20 s to arrive at
about 400 B/s: Mbed TLS returns nothing before the record is complete. So the receive loop gave
up about 7 s into the answer, and the fetch's clean-up (`fw89_tls_close`) sent close_notify.
That send then waited for the uplink, which is why *No answer in time* was printed much later.

The evidence (2026-12-10, a qemu `filter-dump` of the `gsm-net` netdev, that is exactly what
slirp received and sent, decrypted with the server's TLS key log; times from the SYN):

| Time | Segment |
| --- | --- |
| 12.00 s | phone → host: the request, one TLS record (192 bytes; TCP payload 197) |
| 12.00 s | slirp → phone: the page's first segment, acknowledging the request at once |
| 16.26 s | phone: the request again (its own retransmission; slirp's acknowledgement was still in the cell's queue) |
| 19.98 s | phone → host: 37 bytes, decrypted **Alert (Level: Warning, Description: Close Notify)** |
| 19.98 s | host application: `recv()` returns 0 (close_notify); it closes |
| 19.98 s | slirp → phone: FIN, acknowledging the alert (ack 534) |

slirp acknowledged every one of the phone's segments within a millisecond in every capture taken
for this (five fetches). The "seconds-late" acknowledgements the phone saw are the cell's
downlink: slirp sends them on its data segments, which queue in the cell's LLC queue (up to 64
frames, about 24 KiB) behind earlier data at about 3.7 s per 1440-byte segment.

The `browser_test --gprs` case (example.com) failed for another reason, also not slirp's: the
server closes a connection whose TLS handshake is not finished 15.2 s after the TCP connect
(measured from the host with a client that stalls after its ClientHello, both of example.com's
addresses: end of file at 15.23 s). Over this cell the handshake takes longer (doc/browser.md,
Open, GPRS), so the server's FIN arrives first and the phone's Finished gets a reset.

## The fix

- `fw89_tls_received()` (SDK 0.11): the bytes the TLS client has taken from its socket.
- `fetch.c`: the answer's time starts when the request is sent; over TLS, bytes of a record
  still arriving count as an answer, in the handshake and in the answer; and
  `FETCH_TIMEOUT_MS` is 60 s without a byte (22 s without a new byte were measured on this cell
  in a download that completed).

With it, the 8 KiB page of the reproducer loads over GPRS (`browser: loaded … status=200
bytes=8192`, 57 s). `apps.test_fetch` has a TLS server that sends one 15000-byte record in
pieces over longer than the host test's timeout.

## Reproducer (for the record)

```sh
# a TLS server on the host with a certificate of the phone's test CA for 10.0.2.2, and a key log
# the emulator with a pcap of the cell's netdev: emu.py start NAME ... -- \
#   -object filter-dump,id=d0,netdev=gsm-net,file=NAME.pcap
# fw89 httpd start --tls (the debug image then trusts the test CA), then
# fw89 browser fetch https://10.0.2.2:18443/
tshark -r NAME.pcap -o tls.keylog_file:keylog.txt -Y tls
```
