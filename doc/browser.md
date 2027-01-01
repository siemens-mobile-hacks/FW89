# The web browser, HTTPS and the network

FW89's web browser is Agave (*Agave Browser* on the phone), a package among the default ones. This page
covers how it comes into FW89, the SDK's TLS client that it and other apps use, the network
configuration under them, the console commands and the tests.

## Agave

Agave shows HTTP and HTTPS pages as graphics, with WebCore as its engine and QuickJS for scripts. Its
own repository, `third_party/fw89-agave` (a submodule), has the documents about it: the keys, options,
limits and its tests are in its `README.md`.

- **A package like any other:** `agave.pkg89` is installed with the default packages
  ([apps-store.md](apps-store.md)); Settings > Apps or Files uninstalls it, and opening its file in
  Files installs it again. The image has only its stub (`ui/appmgr/packaged.c`): the menu's key 3 and
  apps that start `agave` say that it isn't installed when it is gone. An image started from RAM has no
  apps area, and too little memory to run Agave from its file as it runs other packages: linking takes
  the unpacked 3.4 MB and the 2.3 MB of the result at once. Files then says that memory is short.
- **On the SGOLD phones** it comes with an apps file for the cable, one for layout A (S66 …) and one for
  layouts B (C75 …) ([sgold-install.md](sgold-install.md)). A running phone can't install it from its file: that takes the unpacked 3.4 MB and the 2.3 MB of the result at once, and
  8 MiB of memory leave 5.6. So once uninstalled it needs the apps file again. While it shows a light page 4.8 MB are free,
  and only light pages show as graphics. The phones without Bluetooth
  use GPRS.
- **Build:** `tools/fw89.py build` builds Agave from `fw89.json` through `tools/agave/build.py`, in a copy
  under `build/agave/`. The outer app and zlib use ARM, and the upstream browser engine uses
  Thumb. One build serves both SGOLD2 images, and nothing is built again while Agave,
  the SDK's exports and the compiler are the same. The engine sources are bundled in
  `third_party/fw89-agave/vendor/agave.tar.gz` and checked before unpacking.
- **Licences:** the engine has code under the LGPL besides BSD, MIT and curl code, which is why it is a
  package of its own, never code in the image. The host build writes `build/<image>/notices/agave.txt`
  from `tools/licenses/agave/`. Its `NOTICE` says
  where the corresponding source is. `tools/agave/build.py` fails when the engine's own notices no
  longer match. To run a changed engine, build Agave with it (`AGAVE_SOURCE`) and install the package.
- **Memory:** the engine has a budget of 6 MiB of heap, which it takes only as a page needs it. A page
  that doesn't fit, or that finds less memory free, is shown as text under the title "Text: page
  limit"; music and telephony go on. On the S75 with both running, a 150 KB page with pictures takes
  4.7 MB and leaves 7.8 MB free.
- **A link from another app** opens in the page's place, whatever was open over the page: a list, a
  field, a question or a menu is closed, with what was typed there and not sent. Downloads go on.
- Its texts are in English only.

## HTTPS: the SDK's TLS client (`sdk/src/tls.c`, `fw89/tls.h`)

Agave and the app store ([market.md](market.md)) use it. Certificates are verified for real: nothing
comes over `https` whose chain doesn't lead to a root the phone trusts, within its dates, for the
host in the address. The client is the SDK's, so that an app needs no third-party header (the
layering of `doc/architecture.md`):

- **Library**: Mbed TLS 3.6.8 (`third_party/mbedtls`, Apache-2.0; THIRD_PARTY.md), built from
  `third_party/tls` with FW89's own configuration (`fw89_mbedtls_config.h`): a TLS 1.2 and 1.3
  client with ECDHE over X25519, P-256 and P-384, ECDSA and RSA (PKCS#1 v1.5 and PSS)
  certificates and signatures, AES-GCM, SHA-256/384/512, X.509 and SNI; no TLS 1.0/1.1, no CBC,
  no static RSA key exchange, no PSK, no session resumption, no client certificates, no DTLS,
  no sockets of Mbed TLS's own (the app's socket feeds `mbedtls_ssl_set_bio`). Mbed TLS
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
  start (the image's test CA).
- **Verification**: `mbedtls_x509_crt_verify` against the roots with the system clock
  (`MBEDTLS_HAVE_TIME_DATE`), the host name against the subject's CN and the subjectAltName
  (DNS and IP entries), the chain limited to the profile's signatures and key sizes (RSA from
  2048 bits). The result is one of `enum fw89_tls_error`: `UNTRUSTED` (no root: a self-signed
  certificate too), `EXPIRED` (or not yet valid), `HOSTNAME`, `CERT` (anything else), and
  `fw89_tls_error_text()` has the reason in English with Mbed TLS's own flag for the log
  (`untrusted certificate (The certificate is not correctly signed by the trusted CA)`). Nothing is ever skipped silently: there is no "continue anyway".
- **The clock**: the dates can only be checked against a real clock. The client asks the RTC
  (`platform/rtc.h`, `rtc_state()`): a phone whose RTC was never set, or lost its time, runs
  from the default date (2026-12-06, `doc/hw/rtc.md`) and the client refuses every
  certificate with `FW89_TLS_ERR_CLOCK`, as it
  does for a time before 2020. The network sets the clock when it sends its
  time, and the user does in Settings > Date and time, by hand or from a time server
  ([ui/README.md](ui/README.md#date-and-time)); builds have `fw89 time set SECONDS`. The next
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
- **Memory**: a thread that runs the handshake needs a 32 KiB stack; a session takes about 40 KiB (Mbed TLS's 16 KiB
  input and 4 KiB output records and the handshake's structures).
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
- **The trace** (images): a line per handshake state done, `tls: <state> done at +<ms>,
  busy <ms>, rx <bytes>` (from the first step; busy is the time in the state's steps without the
  socket's waits, other threads' time included), `tls: send <n> B at +<ms>, taken in <ms>` for
  each segment before the end, and `tls: handshake <version>
  <suite> in <ms>, busy <ms>`.
- **Speed**: the handshake's curve arithmetic decides how long a page takes.
  - The library is built in ARM mode and with `-O2` in the images too (`FW89_ARM_CODE`, as the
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
  before that (three runs, EL71 image). The largest parts are the server's 3968-byte flight
  and about 1.5 s of computing after it. The ClientHello takes 1.7 s to go out, most of it the wait
  under *Open*.
- An 8 KiB page over TLS 1.3 from a server on the host loaded in about 57 s, 11 s of them the
  handshake.
- TCP's first retransmission timeout is 10 s (`CONFIG_NET_TCP_RTO`, in half seconds): the round trip
  is about 6 s in the emulator's cell, and a shorter timeout sends every segment again.
- slirp's own retransmission timer is shorter than that round trip: it sends a download's segments
  again, the copies queue in the cell (its LLC queue holds 64 frames, about 24 KiB, a minute of air)
  ahead of new data, and the phone can go 20 s and more without a new byte. An app's time limit for
  an answer allows for that (the app store's is 60 s).
- An app's download thread runs below the UI and mediad (priority 80): the handshake computes for seconds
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
`net: dns ADDRESS`). The client holds one server: during a Bluetooth or USB gateway session it is the
gateway's, and the operator's last one takes its place afterwards (`platform/net.h`). The same file
caps SNDCP's uplink N201-U at 240 bytes for the built-in cell, which drops longer uplink LLC frames
([emu-gaps](emu-gaps/README.md#fixed-upstream)).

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

## Console (builds)

| Command | Lines |
|---|---|
| `fw89 net status` | the devices and routes above (`services/init/src/net_cmd.c`) |
| `fw89 httpd [start [PORT]]`, `httpd start --tls [PORT]`, `httpd stop`, `httpd status` | the test HTTP server on 127.0.0.1 with one built-in page (`httpd_page.h`): `/`, `/index.html` the page, `/redirect` 302 to it, anything else 404; `httpd: listening 127.0.0.1:<port> [tls]`, `httpd: running … [tls ]served <n>`, `httpd: stopped (<n> served)` (`services/init/src/httpd.c`). A TLS record at the plain server (an `https://` to its port) closes the connection at once. With `--tls` (port 4443 unless given) every connection is TLS 1.2/1.3 with the test certificate of `httpd_tls.h` (`test/fixtures/tls/phone`: a test CA "FW89 Test CA" and a server certificate for `localhost` and `127.0.0.1`, valid 2026 to 2096; made by `test/fixtures/tls/gen.py --embedded`, `--check` compares). Images only: the image's TLS client trusts that CA (`fw89_tls_trust`) when the server starts, so `https://` to the phone itself works; images answer `httpd: FAIL … TLS outside builds` and don't contain the certificate or the key |
| `fw89 app-open agave URL` | opens URL in Agave, starting it if need be: `app-open: OK`. Agave prints `agave: response <status> bytes=<n>` when the page is there or `agave: failed err=<errno> tls=<enum fw89_tls_error> status=<n>` when it isn't, and `agave: paint <w>x<h> … links=<n> …` when it is on the screen |
| `fw89 time`, `fw89 time set SECONDS` | the clock and the RTC (`services/init/src/power_cmd.c`): `time: now=<unix> rtc=<unix> state=<ok\|not-set\|reset\|none>`; `https://` needs `state=ok` and a date from 2020 on |

## Testing

- **Host**, `scripts/check.sh` tier `host`: `apps.test_fetch` checks the TLS client through the app
  store's HTTP client ([market.md](market.md#testing)); `apps.tls_roots_check` and
  `apps.tls_fixtures_check` are the generators' `--check`.
- **Emulator**, `emu_test agave` (`test/emu/agave_test.py`): the image with its default packages.
  The menu opens Agave; the test server's page, a redirect, a 404 and a refused connection; the page
  while music plays; TLS refused with the clock before 2020 and loaded with the time set; uninstalled in
  Settings > Apps, missed by the menu (`test/emu/<board>/goldens/agave-missing.png`) and installed again
  by Files. A page counts when Agave has painted it and the screenshot has dark text on a light
  ground, so a new Agave needs no new goldens.
- `emu_test gprs-ip` is the same script with `--gprs`: `https://example.com/` through the built-in
  cell's GPRS ([Over GPRS](#over-gprs) has the server's time limit). SieGSM's telephony tests load a page
  over GPRS too, and `emu_test bluetooth` one over the PAN.

## Open

- The ClientHello waits about 1.5 s for T3192: the phone keeps the downlink TBF that long, and
  libosmo-gprs starts no uplink TBF until it ends. Asking for the uplink TBF during T3192 (TS
  44.060 has the rules) would save it.
- A page asked for before the PDP context is up fails at once (the resolver has no server). An app
  can't tell a context still coming up from no data service at all: the SDK has the registration state, not the
  data connection's. Proposal: a data connection state in `struct fw89_status` (off, connecting,
  up), and apps waiting while it is "connecting" and failing at once when it is off.
- The time: where the network doesn't send it, every `https://` page fails for a user
  who never set the clock (Settings > Date and time).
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
