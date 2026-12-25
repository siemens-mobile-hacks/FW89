# Browser

FW89's web browser (`apps/browser`) shows a page as plain text, with its links numbered and listed,
over HTTP and HTTPS. HTTPS verifies certificates through the SDK's TLS client (`fw89_tls_*`, Mbed
TLS). This page covers the app, its HTTP and TLS clients, the network configuration under them, the
console commands and the tests.

## What it does

| Screen | What |
|---|---|
| **Address** (`browser/address`, the app's first screen) | the current address; *Go* (left softkey or Centre) opens the multi-tap editor with it; a line under it says what was loaded last ("836 B · 4 links") or why nothing was. Starts at `https://example.com/`. |
| **Editor** (`browser/editor`, the UI's own) | the address, up to 255 characters; Done validates it: `http://host[:port]/path` or `https://host[:port]/path`, the scheme may be left out (then `http`), fragments are dropped, the host is lower-cased, userinfo is ignored; the port defaults to 80, or 443 for `https`. Typing it: `:` is the 14th and `/` the 13th character of key 0 (the stock's punctuation key, `.,?!'"0+-()@/:_`), or the first two symbols of the `*` sheet; `?`, `=`, `+`, `&`, `%`, `#`, `@`, `~`, `_`, `-` and `.` are on the sheet's first two rows as well. |
| **Page** (`browser/page`) | the page as text in a scrolling view (Up/Down: three lines); the header shows the address (an ellipsis when long) and a pill with the first that applies of "2/5" when the text runs over several pages (Left/Right turn them, each opens at its top), the HTTP status when it isn't 200 ("HTTP 404"), "https" for a page that came over TLS, and the size. *Links* (left softkey or Centre) opens a list of the numbered links (`browser/links`, up to 32: a sheet holds only 12), without the scheme and without the host when it is the page's own; choosing one loads it, `http:` and `https:` alike. Right softkey or END held goes back to the address. |

A download runs on a thread behind the progress dialog (*Loading*, with *Resolving…*,
*Connecting…*, *Securing…* for `https`, *Sending…*, *Receiving…* and the bytes so far; Cancel
stops it at every step; connecting takes 60 s at most, so does the handshake, and 60 s without
data ends the download). A page that fails shows a
dialog naming the cause (no such host, connection refused, no answer in time, no data
connection, not enough memory, "HTTP 404 Not Found" for an answer without a page, and for
`https` the TLS client's reason: *Certificate not trusted: unknown issuer*, *Certificate
expired or not yet valid*, *Certificate is for another site*, *Clock not set: can't check the
certificate*, *Secure connection failed*) and then the same on the empty page screen. A 3xx
with a Location is followed, up to five times, to an `http` or `https` address. Backing out of
the page screen stops its download.

What it does not do: gzip (it asks for `identity`), encodings besides UTF-8, Windows-1251, KOI8-R
and -U, Latin-1 and Windows-1252 ("Unknown text encoding: big5"; see below), images (their `alt`
text is shown in brackets), forms, frames, cookies, JavaScript (dropped with `<script>`), links that
aren't `http` or `https` (`mailto:`, `tel:`: their text has no number), pages over 64 KiB (cut, with
a note at the end), IPv6 literals, client certificates, TLS 1.0 and 1.1 servers (refused: *Secure
connection failed*), a way to accept a certificate that failed verification (there is none on
purpose: a page that doesn't verify is not shown). One page at a time; no history beyond Back.

## HTML to text (`html.c`)

One pass over the document (`html_to_text`): tags are dropped; `<script>`, `<style>` and
`<svg>` are skipped to their end tag, comments, doctypes and processing instructions too; the
common named entities (about 80, Latin-1 letters, punctuation, arrows) and numeric ones are
decoded to UTF-8; runs of whitespace collapse to one space and never start the text or a line;
block elements keep their line breaks (`<p>`, `<h1>`, `<ul>`, `<table>`… a blank line before and
after, `<div>`, `<br>`, `<li>`, `<tr>`… one line break), `<li>` gets a "• ", table cells a
space, `<img alt="…">` its text in brackets, `<title>` is the first line. Every `<a href>`
becomes " [n]" after its text and the resolved absolute URL in a list at the end ("Links",
"[1] http://…"), at most 32. A "<" that doesn't start a tag is text. Anything that is not
`text/html` (or has no content type) is shown as it came.

The page text is cut into pages of 8 KiB at paragraph boundaries for the screen: a label holds
its text twice in LVGL's heap (the About app's licence texts do the same).

## The HTTP client (`fetch.c`)

A GET over a thread of its own (`fetch_start`, `fetch_get`, `fetch_cancel`, `fetch_finish`, and
`fetch_drop`, which cancels without waiting: the thread frees the fetch when it ends, so leaving
a page, loading another or closing the app never waits on the UI thread for a connect or a name
being resolved; the package's code stays until the thread ends: see
[sdk/guide.md](../sdk/guide.md)),
32 KiB of stack (the TLS handshake runs on it), written for POSIX sockets and the SDK's TLS
client because `apps/` sees only `sdk/include/fw89` and libc (NuttX-Apps' `webclient` is not an
allowed include there):

- The host is a number or a name (`getaddrinfo`, IPv4; `fw89 net`'s DNS client resolves it);
  nothing found is `-ENOENT`.
- `connect()` non-blocking with `poll()` in 250 ms steps, Cancel heard between them, and a 60 s
  limit (NuttX's blocking connect waits for the stack's own 120 s timeout), the result read with
  `SO_ERROR`.
- For `https`, the session is made before the connect (`fw89_tls_new`: the first one parses the
  root certificates, and a server counts its handshake time from the connect) and the handshake
  follows the connect (`fw89_tls_open` until it no longer says `-EAGAIN`, Cancel and the limit
  heard between the steps); everything after it, the request and the answer, goes through
  `fw89_tls_read` and `fw89_tls_write`. A failure
  of the handshake or of the certificate ends the fetch with the TLS client's reason
  (`tls_error`, `tls_text` in the result; the page screen shows the catalog's text for it).
- The request is `GET path HTTP/1.1`, `Host`, `User-Agent: FW89-browser/0.1`, an `Accept` for
  text, `Accept-Encoding: identity`, `Connection: close`.
- The answer: the status line and headers up to 4 KiB (Content-Length, Transfer-Encoding:
  chunked, Location, Content-Type); the body to Content-Length, chunked, or to the end of the
  connection, whichever comes first (a server may keep it open); at most 64 KiB (`FETCH_MAX`, `truncated` says so). A connection that ends before
  the length or the last chunk sets `incomplete`: the page has a note at its end. Something that isn't HTTP is
  shown as it came (`status` 0).
- Timeouts: `SO_RCVTIMEO` in 250 ms waits, so that Cancel is heard within one, and 60 s without
  a byte from the server (`FETCH_TIMEOUT_MS`) is `-ETIMEDOUT` (*No answer in time*); a reset
  after data is the end of that page. Cancel is `-ECANCELED`: the page screen says *Stopped*, not
  that the page failed. The handshake's time and the
  answer's are each counted from their own start (the answer's from the request sent), and over
  TLS every byte the client takes from the socket counts (`fw89_tls_received`), not only whole
  records: a record is up to 16 KiB, a minute of GPRS. The 60 s are for GPRS: in the emulator's
  cell a 1440-byte segment takes about 3.7 s of air, and the server's TCP, whose retransmission
  timer is shorter than that round trip, sends segments again that queue in the cell ahead of
  the new ones; 22 s without a new byte were measured in an 8 KiB download that then completed.

`fetch_finish` joins the thread and returns the answer (`status`, `reason`, `location`,
`content_type`, `content_length`, `chunked`, `truncated`, `err`, `tls_error`, `tls_text`,
`body`). The thread's result body is the caller's to free.

## HTTPS: the SDK's TLS client (`sdk/src/tls.c`, `fw89/tls.h`)

The browser verifies certificates for real: nothing is shown over `https` whose chain doesn't
lead to a root the phone trusts, within its dates, for the host in the address. The client is
the SDK's, so that an app needs no third-party header (the layering of `doc/architecture.md`):

- **Library**: Mbed TLS 3.6.8 (`third_party/mbedtls`, Apache-2.0; THIRD_PARTY.md), built from
  `third_party/tls` with FW89's own configuration (`fw89_mbedtls_config.h`): a TLS 1.2 and 1.3
  client with ECDHE over X25519, P-256 and P-384, ECDSA and RSA (PKCS#1 v1.5 and PSS)
  certificates and signatures, AES-GCM, SHA-256/384/512, X.509 and SNI; no TLS 1.0/1.1, no CBC,
  no static RSA key exchange, no PSK, no session resumption, no client certificates, no DTLS,
  no sockets of Mbed TLS's own (the browser's socket feeds `mbedtls_ssl_set_bio`). Mbed TLS
  3.6's TLS 1.3 needs its PSA core and threading, so both are in (`MBEDTLS_PSA_CRYPTO_C`,
  `MBEDTLS_THREADING_C`): the PSA core is shared between the phone's threads. SHA-1 and P-521
  are compiled in only because the root bundle has certificates that need them for their own
  signatures; the profile refuses SHA-1 inside a chain, and P-521 is kept out of the key
  exchange.
- **Roots**: curl's CA bundle (`assets/tls/cacert.pem`, 113 Mozilla NSS root certificates, MPL-2.0;
  `PROVENANCE` has the URL, the date and the SHA-256), compiled in as DER arrays by
  `tools/tls/gen_roots.py` (the build runs it; `--check` compares the bundle with `PROVENANCE`,
  `assets.tls_roots_check`). It is a certificate bundle in memory: there is no trust store on the
  phone yet, and no way to add a root from the UI. `fw89_tls_trust()` adds one in RAM until the next
  start (the debug image's test CA).
- **Verification**: `mbedtls_x509_crt_verify` against the roots with the system clock
  (`MBEDTLS_HAVE_TIME_DATE`), the host name against the subject's CN and the subjectAltName
  (DNS and IP entries), the chain limited to the profile's signatures and key sizes (RSA from
  2048 bits). The result is one of `enum fw89_tls_error`: `UNTRUSTED` (no root: a self-signed
  certificate too), `EXPIRED` (or not yet valid), `HOSTNAME`, `CERT` (anything else), and
  `fw89_tls_error_text()` has the reason in English with Mbed TLS's own flag for the log
  (`browser: tls untrusted certificate (The certificate is not correctly signed by the
  trusted CA)`). Nothing is ever skipped silently: there is no "continue anyway".
- **The clock**: the dates can only be checked against a real clock. The client asks the RTC
  (`platform/rtc.h`, `rtc_state()`): a phone whose RTC was never set, or lost its time, runs
  from the default date (2026-12-06, `doc/hw/rtc.md`) and the client refuses every
  certificate with `FW89_TLS_ERR_CLOCK` (*Clock not set: can't check the certificate*), as it
  does for a time before 2020. The network sets the clock when it sends its
  time, and the user does in Settings > Date and time, by hand or from a time server
  ([ui/README.md](ui/README.md#date-and-time)); debug builds have `fw89 time set SECONDS`. The next
  attempt works.
- **Random numbers**: the TLS keys and nonces come from a CTR_DRBG that the SDK seeds once from
  `/dev/urandom`, NuttX's entropy pool (`CONFIG_CRYPTO_RANDOM_POOL`: BLAKE2Xs over the
  interrupt timing it collects and the seed the board adds at start, `board_init_rngseed` in
  `os/nuttx/boards/pmb887x/src/pmb887x_board.c`: the system timer read around the RTC and the
  ADC's battery conversions, the converter's low bits and an address), as
  `CONFIG_DEV_URANDOM_RANDOM_POOL` in `net.defconfig`. The chip has no hardware RNG that FW89
  knows of; on the real phone the pool's entropy is the interrupts' timing jitter and the
  ADC's noise, which is thin for the first keys after a cold start and the reason to look for
  a better source (below). A weak timing source of the SDK's own (clock readings and addresses)
  is mixed in on the host and in the emulator, where interrupts are regular. PSA takes its
  random numbers from the same generator (`MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG`);
  `fw89_tls_random()` hands them out to apps.
- **Memory**: a fetch thread has a 32 KiB stack; a session takes about 40 KiB (Mbed TLS's 16 KiB
  input and 4 KiB output records and the handshake's structures) besides the page.
- **The calls**: `fw89_tls_new(host)`, `fw89_tls_open(t, fd)` (0, `-EAGAIN` until the handshake is
  done, then a negative errno), `fw89_tls_read`, `fw89_tls_write`, `fw89_tls_close`,
  `fw89_tls_error`, `fw89_tls_error_text`, `fw89_tls_trust`, `fw89_tls_random`, `fw89_tls_received`
  (the bytes taken from the socket so far, for a caller's timeout); see
  [sdk/README.md](../sdk/README.md). There is no TLS thread: the app's own thread runs the handshake
  between its socket waits.
- **A flight in one segment**: Mbed TLS hands each record to the socket on its own; sent like that,
  each becomes a small segment, slow over GPRS. The session keeps the records Mbed TLS writes (512
  bytes, a flight; a larger record goes out alone) and sends them together when Mbed TLS wants to
  read, at the end of the handshake, and after each `fw89_tls_write`, read and close.
- **The trace** (debug images): a line per handshake state done, `tls: <state> done at +<ms>,
  busy <ms>, rx <bytes>` (from the first step; busy is the time in the state's steps without the
  socket's waits, other threads' time included), `tls: send <n> B at +<ms>, taken in <ms>` for
  each segment before the end, and `tls: handshake <version>
  <suite> in <ms>, busy <ms>`; the browser adds `browser: timeline dns <ms> connect <ms> tls
  <ms> request <ms> answer <ms> end <ms> (err <n>)` (each from the fetch's start, -1 when not
  reached).
- **Speed**: the handshake's curve arithmetic decides how long a page takes.
  - The library is built in ARM mode and with `-O2` in the debug images too (`FW89_ARM_CODE`, as the
    audio codecs), with `MBEDTLS_ECP_NIST_OPTIM` and `MBEDTLS_HAVE_ASM`.
  - The root certificates are parsed once into a chain the sessions share (a root trusted later
    makes a new chain; the old one goes with its last session).
  - Two key-exchange groups are offered, X25519 first: TLS 1.3's ClientHello carries a key share for
    the first group only. Don't put P-256 first: it is cheaper on the ARM926 (a key and a shared
    secret in 0.23 s against X25519's 0.37 s, measured on a real EL71 with a benchmark of Mbed
    TLS), but servers that prefer X25519, as example.com's, answer it with a HelloRetryRequest,
    a round trip of 2.3 s over GPRS.
  - example.com's chain (a P-256 leaf, a P-256 and a P-384 intermediate below a P-384 root: two
    P-256 and two P-384 verifications) takes 1.3 s of the handshake's 1.4 s busy time in the
    emulator, about 1.5 s on the EL71 by the benchmark's numbers. The CPU runs at its full clock all
    the while (the lower clocks are the idle thread's, [sleep.md](sleep.md)).

## Over GPRS

- `https://example.com/` loads in the emulator's built-in cell. Its servers close a connection whose
  TLS handshake isn't done 15.2 s after the TCP connect; the phone's Finished reaches them 3.1–4.5 s
  before that (three runs, EL71 debug image). The largest parts are the server's 3968-byte flight
  and about 1.5 s of computing after it. The ClientHello takes 1.7 s to go out, most of it the wait
  under *Open*.
- An 8 KiB page over TLS 1.3 from a server on the host loaded in about 57 s, 11 s of them the
  handshake.
- TCP's first retransmission timeout is 10 s (`CONFIG_NET_TCP_RTO`, in half seconds): the round trip
  is about 6 s in the emulator's cell, and a shorter timeout sends every segment again.
- slirp's own retransmission timer is shorter than that round trip: it sends a download's segments
  again, the copies queue in the cell (its LLC queue holds 64 frames, about 24 KiB, a minute of air)
  ahead of new data, and the phone can go 20 s and more without a new byte. Hence the 60 s
  limit.
- The fetch thread runs below the UI and mediad (priority 80): the handshake computes for seconds
  without blocking, and at the UI's priority it keeps powerd from its heartbeat until the watchdog
  switches the phone off.

## The network configuration

`os/nuttx/boards/pmb887x/configs/common/net.defconfig`, included by the `fw89*` defconfig fragments
(release and debug, flash and RAM boot) and the SGOLD image's, not by `nsh` or `bare`: IPv4, TCP,
UDP, the loopback device, `/dev/net/tun`, `NET_ROUTE` with a small RAM routing table,
`NET_SOCKOPTS`, the DNS client (`NETDB_DNSCLIENT`), TCP write buffers (4 KiB a connection, so that a
non-blocking `send()` doesn't wait for the other side), the I/O buffer pool at 96 (about ten full
packets), the low priority work queue the TUN driver transmits from, and
`CONFIG_ALLOW_BSD_COMPONENTS`, without which NuttX compiles no TUN driver (it is BSD-3-Clause;
nothing else the switch gates is selected, THIRD_PARTY.md). `NETDEV_LATEINIT`: the chip has no
Ethernet driver for `arm_netinitialize()`. The DNS client's nameserver is `telephony.defconfig`'s
until the PDP context is up: the modem app adds the DNS servers of the context's PCO when the TUN
device comes up (`third_party/siegsm/third_party/osmocom/port/inproc/l23_pdp.c`, which reads the PCO
the SM's activate-accept carries and hands the servers to `os/nuttx/siegsm/net.c` through SieGSM's
`siegsm_net_dns_server()`; the built-in cell's resolver is 10.0.2.3, `fw89 net status` lists it as
`net: dns ADDRESS`). The same file caps SNDCP's uplink N201-U at 240 bytes for the built-in cell,
which drops longer uplink LLC frames ([emu-gaps](emu-gaps/README.md#fixed-upstream)).

The modem app's TUN is `os/nuttx/siegsm/osmo_tun.c`: `osmo_tundev` is `/dev/net/tun` (`TUNSETIFF`,
non-blocking, registered in layer23's select loop as an `osmo_fd` with a write queue, as
libosmocore's `tun.c` does on Linux), `osmo_netdev` is the interface behind it (`SIOCSIFADDR`,
`SIOCSIFNETMASK`, `SIOCSIFFLAGS`, `SIOCADDRT`/`SIOCDELRT` for the default route through the
interface's own address). `fw89 net status` shows the result:

```
net: if lo 127.0.0.1/8 RUNNING mtu 1518
net: if fw89tun0 0.0.0.0/0 DOWN mtu 1500        # created at the APN's start; no PDP context yet
net: routes 0
net: OK
```

## Console (debug builds)

| Command | Lines |
|---|---|
| `fw89 net status` | the devices and routes above (`services/init/src/net_cmd.c`) |
| `fw89 httpd [start [PORT]]`, `httpd start --tls [PORT]`, `httpd stop`, `httpd status` | the test HTTP server on 127.0.0.1 with one built-in page (`httpd_page.h`): `/`, `/index.html` the page, `/redirect` 302 to it, anything else 404; `httpd: listening 127.0.0.1:<port> [tls]`, `httpd: running … [tls ]served <n>`, `httpd: stopped (<n> served)` (`services/init/src/httpd.c`). A TLS record at the plain server (an `https://` to its port) closes the connection at once. With `--tls` (port 4443 unless given) every connection is TLS 1.2/1.3 with the test certificate of `httpd_tls.h` (`test/fixtures/tls/phone`: a test CA "FW89 Test CA" and a server certificate for `localhost` and `127.0.0.1`, valid 2026 to 2096; made by `test/fixtures/tls/gen.py --embedded`, `--check` compares). Debug images only: the image's TLS client trusts that CA (`fw89_tls_trust`) when the server starts, so the browser's `https://` to the phone itself works; release images answer `httpd: FAIL … TLS outside debug builds` and don't contain the certificate or the key |
| `fw89 browser fetch URL`, `fw89 browser` | the app's own command (`struct fw89_app_def.command`: the UI starts the app if need be and calls the command on the UI thread; `fw89 <id> ARGS…` is a console command for any app with one): `browser: fetching <url>`, `browser: OK`; the page's arrival is `browser: loaded <url> status=<n> bytes=<n> links=<n>[ truncated]` or `browser: failed <url> <why>`, then `browser: tls <why>` when TLS refused; before them the handshake's `tls:` lines and `browser: timeline …` (the trace, above); a bad address ends at once with `browser: FAIL <why>`; without `fetch`, `browser: idle\|loading <url>`, `browser: OK` |
| `fw89 time`, `fw89 time set SECONDS` | the clock and the RTC (`services/init/src/power_cmd.c`): `time: now=<unix> rtc=<unix> state=<ok\|not-set\|reset\|none>`; the browser's `https://` needs `state=ok` and a date from 2020 on |

## Testing

- **Host**, `scripts/check.sh` tier `host`:
  - `apps.test_browser` (`test/host/browser/test_browser.c`): URL parsing and joining (`http`
    and `https`, the default ports, the scheme kept across links and redirects), and HTML to
    text, with ASan and UBSan.
  - `apps.test_fetch` (`test/host/browser/test_fetch.c`): the client against a server of the
    test's own (Content-Length, chunked, 302, 404, HTTP/1.0 to the end of the connection, 80 KiB
    cut at 64 KiB, connections that end early, not HTTP, a timeout) and against the phone's test server (`httpd.c`, the
    same code), plus connection refused, a name that resolves to nothing, Cancel, and Cancel and
    `fetch_drop` while connecting (a loopback listener with a full backlog). Over
    TLS, against a Python TLS server (`test/host/browser/tls_server.py`) with the test
    certificates `test/fixtures/tls/gen.py` makes at build time with the openssl command: TLS
    1.3 and TLS 1.2, by name and by address, an EC and an RSA certificate, RSA-PSS and an
    ECDSA P-384 in the chain, every answer shape over TLS, the phone's test server with `--tls`
    both ways round (and `https://` at the plain one); and refused, each for its reason: an
    unknown CA, a self-signed certificate, an expired one, one not yet valid, one for another
    host, a TLS 1.1-only server, a plain HTTP server on the TLS port; the clock (the link's
    `--wrap=time` at 2 January 1970, and the RTC reporting `reset` and `not-set`); Cancel and
    the timeout while the handshake waits for a server that never speaks; the longest
    certificate text (a self-signed, expired, SHA-1, RSA-1024 one for another host: the
    reasons cut to fit, the bracket closed); the SDK's calls
    alone. `TEST_VERBOSE=1` prints each GET's result.
  - `apps.test_browser_app` (`test/host/apps/test_browser_app.c`): what the page screen says of a
    failure, of Cancel and of a page that came in part.
  - `apps.tls_roots_check`, `apps.tls_fixtures_check`: the generators' `--check`.
  - `ui.browser.<board>`: `test/ui/browser.walk` in the UI runner with `--httpd PORT` (the test
    server in-process, port 18080 for the EL71 and 18081 for the S75: the port is in the
    screenshots), against `test/host/ui/goldens/<board>/browser-*.png`: the page, the links
    list, the address, the editor (with its symbol sheet, `/` inserted and `:` typed on
    key 0: `browser-editor-symbols`, `browser-editor-slash-colon`), a 404, a redirect, the
    error dialog, the empty page, and `https://` at the plain server (*Secure connection
    failed*).
  - `ui.browser_https.<board>`: `test/ui/browser-https.walk` with `--httpd-tls PORT` (the
    server with `--tls`, 18443 for the EL71 and 18444 for the S75): the page over TLS with the
    `https` pill, the address with the scheme, the editor. `ui.browser_clock.<board>`:
    `test/ui/browser-clock.walk` with `--rtc not-set` (the RTC reports a clock that never was
    set): the *Clock not set* dialog and page. The host's test certificates are the debug
    image's (`httpd_tls.c` compiled with `FW89_DEBUG`).

- **Emulator**, `emu_test browser` (`test/emu/browser_test.py`, check.sh `emu_tests`): the plain
  debug image; `fw89 net status` (the loopback up), `fw89 httpd start`, the same walk with `{httpd}`
  = `127.0.0.1:80` against `test/emu/<board>/goldens/browser-*.png`. The walk's `emu-only loaded`
  step waits for the phone's `browser: loaded` line (its own clock, never the host's). Then `fw89
  httpd stop`, `fw89 httpd start --tls` (`httpd: listening 127.0.0.1:4443 tls`): with `fw89 time set
  86400` the clock is before 2020 and `browser-clock.walk` gets *Clock not set* (`browser: tls clock
  not set` on the serial line); with `fw89 time set <the host's time>`, `browser-https.walk` loads
  the page over TLS (`browser: loaded https://127.0.0.1:4443/ status=200 …`). The emulator's RTC
  always has the host's time and reports it as set, so a phone whose RTC was never set is the host
  tests' case. Then `httpd stop`, and, once the built-in cell's GPRS has given the TUN an address
  (`SKIP` otherwise), servers of the host's behind slirp's `10.0.2.2`: a page that never connects (a
  host listener with a full backlog) left for another address, and by Cancel and Back, with every
  key answered and no `wdt:` line; and a page of 20 links whose links list reaches link 13 and loads
  it. `--no-build` uses the build tier's image, `--update-goldens` writes the goldens. `--gprs`,
  after the loopback part, fetches `https://example.com/` through the built-in cell's GPRS
  (check.sh's `gprs-ip` row; [Over GPRS](#over-gprs) has the server's time limit). The browser
  hasn't been tried on the Osmocom network with a GGSN ([gsm.md](gsm.md)).
  With `FW89_GSMTAP` set in the environment the emulator also sends the air's frames as GSMTap to
  127.0.0.1 (`tools/gsmnet/gsmtap.py capture` records them), for decoding the RLC/MAC blocks
  of a failed load.

```sh
python3 tools/fw89.py build --board el71 --debug
python3 tools/fw89.py flash --board el71 --debug --out tmp/flash-gprs.bin --no-samples
python3 tools/emu/emu.py start NAME --device siemens-el71 --flash tmp/flash-gprs.bin --serial
python3 tools/emu/emu.py serial NAME --send 'fw89 net status\r' --expect 'net: OK' --timeout 10
python3 tools/emu/emu.py serial NAME --send 'fw89 browser fetch https://example.com/\r' --expect 'browser: OK'
python3 tools/emu/emu.py serial NAME --send '\r' --expect 'browser: (loaded|failed)' --timeout 90
```

## Open

- The ClientHello waits about 1.5 s for T3192: the phone keeps the downlink TBF that long, and
  libosmo-gprs starts no uplink TBF until it ends. Asking for the uplink TBF during T3192 (TS
  44.060 has the rules) would save it.
- A page asked for before the PDP context is up fails at once with *No data connection* (the
  resolver has no server; `fetch.c` then asks whether there is a route). The browser can't tell a
  context still coming up from no data service at all: the SDK has the registration state, not the
  data connection's. Proposal: a data connection state in `struct fw89_status` (off, connecting,
  up), and the fetch waiting in its resolving step while it is "connecting" (Cancel and the 60 s
  heard), failing at once when it is off.
- The time: where the network doesn't send it, a user who never set the clock sees *Clock not set*
  for every `https://` page, with no hint in the browser where to set it (the Settings app's Date
  and time).
- Entropy: the chip has no hardware RNG that FW89 knows of (`doc/hw/` has no write-up of one),
  so the TLS keys rest on interrupt timing and ADC noise collected by NuttX's entropy pool,
  which is thin on a quiet phone after a cold start. A hardware source (if the PMB887x has one:
  the stock firmware's use of one would say), or keeping the pool's state across restarts
  (`CONFIG_BOARD_ENTROPY_POOL`), would make the first keys better.
- The root bundle is compiled in: it is 120 KiB of DER (113 certificates) and grows with
  Mozilla's bundle; a trust store on the phone (and a way to add or remove a root) is a
  settings decision still to make. The bundle needs refreshing when Mozilla's changes
  materially: `assets/tls/PROVENANCE` says where from, and `tools/tls/gen_roots.py --check`
  keeps the two together.
- A trust store of its own would also let the user accept a certificate for a private server
  (a phone's own, a company's): there is no such way on purpose yet.
- Other legacy encodings (`apps/browser/charset.c` has the tables). A page's encoding is the one
  its `Content-Type` names, else a `<meta>` in its first 2 KiB. A page that is UTF-8 all through is
  taken as such whatever name FW89 doesn't know it gives, and one that names nothing and isn't
  UTF-8 is read as Windows-1251.
