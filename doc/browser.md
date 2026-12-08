# Browser

FW89's web browser (`apps/browser`, D57): a simplistic one, built to be the first user of the
phone's Internet connection end to end (TUN device, routing, DNS, TCP, HTTP) once the GPRS layer
1 (`platform/gsm-l1`, D30) brings a PDP context up. It shows a page as plain text, with its links
numbered and listed; it does HTTP only. Everything it needs beyond the loopback is in place and
tested on the loopback, so when GPRS lands the only missing piece is the one nobody can test
yet: `http://example.com/` through the emulator's network.

## What it does

| Screen | What |
|---|---|
| **Address** (`browser/address`, the app's first screen) | the current address; *Go* (left softkey or Centre) opens the multi-tap editor with it; a line under it says what was loaded last ("836 B · 4 links") or why nothing was. Starts at `http://example.com/`. |
| **Editor** (`browser/editor`, the UI's own) | the address, up to 255 characters; Done validates it: `http://host[:port]/path`, the scheme may be left out, `https://` is refused with a hint (no TLS stack), fragments are dropped, the host is lower-cased, userinfo is ignored. Typing it: `:` is the 14th and `/` the 13th character of key 0 (the stock's punctuation key, `.,?!'"0+-()@/:_`), or the first two symbols of the `*` sheet; `?`, `=`, `+`, `&`, `%`, `#`, `@`, `~`, `_`, `-` and `.` are on the sheet's first two rows as well. |
| **Page** (`browser/page`) | the page as text in a scrolling view (Up/Down: three lines); the header shows the address (an ellipsis when long) and a pill with the size, the HTTP status when it isn't 200 ("HTTP 404") or "2/5" when the text runs over several pages (Left/Right turn them). *Links* (left softkey or Centre) opens a sheet with the numbered links; choosing one loads it. Right softkey or END goes back to the address. |

A download runs on a thread behind the progress dialog (*Loading*, with *Resolving…*,
*Connecting…*, *Sending…*, *Receiving…* and the bytes so far; Cancel stops it). A page that
fails shows a dialog naming the cause (no such host, connection refused, no answer in time, no
data connection, not enough memory, or "HTTP 404 Not Found" for an answer without a page) and
then the same on the empty page screen. A 3xx with a Location is followed, up to five times.
Backing out of the page screen stops its download.

What it does not do: HTTPS, gzip (it asks for `identity`), encodings other than UTF-8 (others
pass through as they are), images (their `alt` text is shown in brackets), forms, frames,
cookies, JavaScript (dropped with `<script>`), pages over 64 KiB (cut, with a note at the end),
IPv6 literals. One page at a time; no history beyond Back.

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

A GET over a thread of its own (`fetch_start`, `fetch_get`, `fetch_cancel`, `fetch_finish`),
24 KiB of stack, written for POSIX sockets because `apps/` sees only `sdk/include/fw89` and
libc (NuttX-Apps' `webclient` is not an allowed include there, D57):

- The host is a number or a name (`getaddrinfo`, IPv4; `fw89 net`'s DNS client resolves it);
  nothing found is `-ENOENT`.
- `connect()` non-blocking with `poll()` and a 20 s limit (NuttX's blocking connect waits for
  the stack's own 120 s timeout), the result read with `SO_ERROR`.
- The request is `GET path HTTP/1.1`, `Host`, `User-Agent: FW89-browser/0.1`, an `Accept` for
  text, `Accept-Encoding: identity`, `Connection: close`.
- The answer: the status line and headers up to 4 KiB (Content-Length, Transfer-Encoding:
  chunked, Location, Content-Type); the body to Content-Length, chunked, or to the end of the
  connection; at most 64 KiB (`FETCH_MAX`, `truncated` says so). Something that isn't HTTP is
  shown as it came (`status` 0).
- Timeouts: `SO_RCVTIMEO` in 250 ms waits, so that Cancel is heard within one, and no data for
  20 s is `-ETIMEDOUT`; a reset after data is the end of that page. Cancel is `-ECANCELED`.

`fetch_finish` joins the thread and returns the answer (`status`, `reason`, `location`,
`content_type`, `content_length`, `chunked`, `truncated`, `err`, `body`). The thread's result
body is the caller's to free.

## The network configuration

`os/nuttx/boards/pmb887x/configs/common/net.defconfig`, included by the four `fw89*`
defconfig fragments (release and debug, flash and RAM boot), not by `nsh` or `bare`: IPv4, TCP,
UDP, the loopback device, `/dev/net/tun`, `NET_ROUTE` with a small RAM routing table,
`NET_SOCKOPTS`, the DNS client (`NETDB_DNSCLIENT`), the I/O buffer pool at 64 (a 1500-byte TUN
packet is 9), the low priority work queue the TUN driver transmits from, and
`CONFIG_ALLOW_BSD_COMPONENTS`, without which NuttX compiles no TUN driver (it is
BSD-3-Clause; nothing else the switch gates is selected, THIRD_PARTY.md). `NETDEV_LATEINIT`:
the chip has no Ethernet driver for `arm_netinitialize()`. The DNS client's nameserver is
`telephony.defconfig`'s, the emulator's resolver 10.0.2.3; a real PDP context's PCO is not
parsed yet (osmocom-bb's `sm.c`).

The modem app's TUN (`third_party/osmocom/port/nuttx/osmo_tun.c`, D57) replaces the stubs that
`osmo_port.c` had: `osmo_tundev` is `/dev/net/tun` (`TUNSETIFF`, non-blocking, registered in
layer23's select loop as an `osmo_fd` with a write queue, as libosmocore's `tun.c` does on
Linux), `osmo_netdev` is the interface behind it (`SIOCSIFADDR`, `SIOCSIFNETMASK`,
`SIOCSIFFLAGS`, `SIOCADDRT`/`SIOCDELRT` for the default route through the interface's own
address). `fw89 net status` shows the result:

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
| `fw89 httpd [start [PORT]]`, `httpd stop`, `httpd status` | the test HTTP server on 127.0.0.1 with one built-in page (`httpd_page.h`): `/`, `/index.html` the page, `/redirect` 302 to it, anything else 404; `httpd: listening 127.0.0.1:<port>`, `httpd: running … served <n>`, `httpd: stopped (<n> served)` (`services/init/src/httpd.c`) |
| `fw89 browser fetch URL`, `fw89 browser` | the app's own command (`struct fw89_app_def.command`, SDK 0.6: the UI starts the app if need be and calls the command on the UI thread; `fw89 <id> ARGS…` is a console command for any app with one): `browser: fetching <url>`, `browser: OK`; the page's arrival is `browser: loaded <url> status=<n> bytes=<n> links=<n>[ truncated]` or `browser: failed <url> <why>`; a bad address ends at once with `browser: FAIL <why>`; without `fetch`, `browser: idle\|loading <url>`, `browser: OK` |

## Testing

- **Host**, `scripts/check.sh` tier `host`:
  - `apps.test_browser` (`test/host/browser/test_browser.c`): URL parsing and joining, and
    HTML to text, with ASan and UBSan.
  - `apps.test_fetch` (`test/host/browser/test_fetch.c`): the client against a server of the
    test's own (Content-Length, chunked, 302, 404, HTTP/1.0 to the end of the connection, 80 KiB
    cut at 64 KiB, not HTTP, a timeout) and against the phone's test server (`httpd.c`, the
    same code), plus connection refused, a name that resolves to nothing, and Cancel.
  - `ui.browser.<board>`: `test/ui/browser.walk` in the UI runner with `--httpd PORT` (the test
    server in-process, port 18080 for the EL71 and 18081 for the S75: the port is in the
    screenshots), against `test/host/ui/goldens/<board>/browser-*.png`: the page, the links
    sheet, the address, the editor (with its symbol sheet, `/` inserted and `:` typed on
    key 0: `browser-editor-symbols`, `browser-editor-slash-colon`), a 404, a redirect, the
    error dialog, the empty page.
- **Emulator**, `emu_test browser` (`test/emu/browser_test.py`, check.sh `emu_tests`): the
  plain debug image; `fw89 net status` (the loopback up), `fw89 httpd start`, the same walk with
  `{httpd}` = `127.0.0.1:80` against `test/emu/<board>/goldens/browser-*.png`. The walk's
  `emu-only loaded` step waits for the phone's `browser: loaded` line (its own clock, never
  the host's). It ends with `httpd stop`. `--no-build` uses the build tier's image,
  `--update-goldens` writes the goldens.
- **End to end, when GPRS lands**: `test/emu/browser_test.py --gprs` builds the modem image
  (`--telephony modem`), and after the loopback part fetches `http://example.com/` through the
  emulator's slirp network (DNS 10.0.2.3). Until the TUN has an address (`fw89 net status`:
  `fw89tun0 … RUNNING` with a real address) that is `SKIP`, exit 77; then check.sh's line gets
  `--gprs` instead of `--no-build`.

```sh
python3 tools/fw89.py build --board el71 --telephony modem --debug
python3 tools/fw89.py flash --board el71 --telephony modem --debug --out tmp/flash-modem.bin --no-samples
python3 tools/emu/emu.py start NAME --device siemens-el71 --flash tmp/flash-modem.bin --serial
python3 tools/emu/emu.py serial NAME --send 'fw89 net status\r' --expect 'net: OK' --timeout 10
python3 tools/emu/emu.py serial NAME --send 'fw89 browser fetch http://example.com/\r' --expect 'browser: OK'
python3 tools/emu/emu.py serial NAME --send '\r' --expect 'browser: (loaded|failed)' --timeout 90
```

## Open

- GPRS: the PDP context (osmocom-bb's GMM/SM over `platform/gsm-l1`'s RLC/MAC), then the
  `--gprs` end-to-end test above and the first real page. The DNS server of a real context
  comes from the PCO (`sm.c`), not from `telephony.defconfig`.
- The S75's emulator goldens are not rewritten yet (no S75 fullflash was at hand): with
  `FW89_FULLFLASH_S75` set, run `test/emu/browser_test.py --board s75 --update-goldens` (the
  new `browser-*.png`), `test/emu/uidemo.py --board s75 --update-goldens --walk test/ui/uidemo.walk
  --walk test/ui/hello.walk` and `test/emu/idle_test.py --board s75 --update-goldens` (the menu
  with six apps; Hello's "SDK 0.6"), all with `--no-build`, until the s75 emu tier is green.
- HTTPS needs a TLS stack (mbedTLS, Apache-2.0, is in NuttX-Apps) and memory for it: a
  decision for the owner, not this task.
- Pages in legacy encodings (CP1251, the S75's home market) pass through as they are, so their
  letters beyond ASCII show wrongly; the settings' `legacy_cp1251` (D50) is the place to decide
  from.
