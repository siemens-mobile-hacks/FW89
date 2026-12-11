# The cell's user-mode network ends the host connection when the phone sends data during a download

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bts 01955ac), binary
  `build-fresh/pmb887x-emu`, linked against the system libslirp 4.9.1 (`libslirp0`
  4.9.1-1ubuntu1.1)
- Found by: task G2 (`browser_test --gprs`)
- Status: open; the condition inside slirp is not isolated

## What happens

Over the built-in cell's GPRS, a fetch whose phone sends a second TCP data segment while the
answer is being downloaded never completes. The browser's `https://` request is the case: its
190 bytes go out as two TLS records, so as two segments.

Measured on 2026-12-10 with a TLS server on the host that logs every receive with the time
(`https://172.17.0.8:18443/`, an 8 KiB answer), against the air capture (GSMTap). Frame numbers
are mapped to the clock through the SYN, which the cell had at frame 1659 when the server
accepted the connection at 09:29:50.503:

| Clock | Event |
| --- | --- |
| 09:30:04.84 | the request's first segment (197 bytes) reaches the cell, frame 4766 |
| 09:30:04.843 | the server's application receives it |
| 09:30:10.72 | the request's second segment (37 bytes) reaches the cell, frame 6040 |
| 09:30:10.723 | the server's `recv()` returns end of file: slirp has closed its connection to the application |
| 09:30:10.7 … 09:30:29.3 | the second segment reaches the cell five more times (frames 7301, 7405, 7977, 8783, 9771), each intact and in sequence; none is acknowledged |
| about 09:30:28 | the page and the server's FIN reach the phone, the FIN carrying at last an acknowledgement of the second segment |

So the phone's connection to slirp stays up, slirp keeps sending it the page it has buffered, but
the connection to the host application is closed at the arrival of the phone's second data
segment, which can therefore never be forwarded. The phone's TCP retransmits that segment for
19 s and the fetch ends with *No answer in time*.

Two smaller effects of the same kind in the same run: the request's first segment is
acknowledged to the phone only 6 s after slirp accepted it (the acknowledgement rides on the
first page segment, and the phone had already retransmitted the request at 4.6 s), and the
segment the phone sends right after the handshake is acknowledged 1.3 s late. A fetch without a
second phone segment during the download (a 20-byte answer, a request that fits one record) loads.

## What should happen

slirp forwards every in-sequence segment to the host application and acknowledges it at once
(its own code does: in-sequence data with an empty reassembly queue is appended and answered
immediately, `tcp_input.c` `step6`), and it keeps the connection to the application open while
either side still has data to send.

## Minimal reproducer

```sh
# a TLS server on the host with a certificate of the phone's test CA for the host's address
FW89_BODY=8192 python3 tmp/hosttls.py &                     # untracked: gsm/tmp, the PID file tmp/hosttls.pid
# the smoke script starts the emulator with GSMTap on, waits for the context and trusts the test CA
PRECMD='fw89 httpd start --tls' PREEXPECT='httpd: listening' \
  python3 tmp/https-smoke.py NAME https://<host address>:18443/
grep 'recv\|closed' tmp/hosttls.log                        # the application's end of file, 6 s after the request
python3 tmp/cellsim.py tmp/gsmtap-NAME.log 1500            # the phone's IP packets as the cell reassembled them
```

`browser_test --gprs --name gprs-ip` (example.com) fails the same way: its 4–6 KB flight is
followed by the phone's finished message and its request, two uplink segments.

## The phone's part is sound

The capture replayed through the cell's own reassembly (RLC window and length indicators,
LLC FCS, SNDCP segments, as `gsm-bts-gprs.c` does it: `tmp/cellsim.py`) shows every uplink LLC
frame with a valid FCS and every IP packet with valid IP and TCP checksums, each second segment
exactly in sequence, reaching the cell 0.1 to 1.7 s after the phone's TCP sent it. The first
segment is at the application within 10 ms of arriving at the cell.

The same packets fed to the host's libslirp at their air times in a small harness
(`tmp/slirptest.c`, with a server answering as the capture's did) were forwarded at once in
four runs out of five; in the fifth the second segment sat unacknowledged for 19 s. So the
behaviour is in slirp's handling of timing, and in the emulator it happens every time.

Not found: which state of slirp's socket closes the host connection. slirp's timers are armed
from its poll, which the emulator's main loop drives for every socket (`qemu/net/slirp.c`
`net_slirp_poll_notify`); the cell hands slirp its frames from the main loop's air timer, so it
is not a thread race.

## Effect on FW89

- **G2:** `browser_test --gprs` stays red for pages whose fetch has the phone sending a second
  data segment during the download (two TLS records of a request, a request after a session
  ticket). FW89 does not work around it (D62): the phone's segments are right, and merging them
  would only hide this.

## Testing around it

The Osmocom host network (`tools/telephony/hostnet`) carries GPRS without slirp: osmo-pcu,
osmo-sgsn, and a GGSN whose TUN device gives the host's own TCP. Not usable yet (2026-12-10):
- hostnet starts no GGSN (osmo-sgsn.cfg points at 127.0.89.6). osmo-ggsn needs a TUN interface,
  and the development container has no CAP_NET_ADMIN: `TUNSETIFF` fails even as root, and user
  and network namespaces are refused. The container has to be started with
  `--cap-add NET_ADMIN --device /dev/net/tun`; what a run needs, step by step, is in
  [../research/emulator-gsm.md](../research/emulator-gsm.md) §1.2, "GPRS IP through a GGSN".
- In the call test's runs on hostnet, the cell's PCU answered none of the phone's uplink blocks
  (`pdch end ... read=0 lost=54`); that is still to be looked at.
