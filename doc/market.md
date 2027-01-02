# App store

On E71, EL71, S75, S68 and C81 open **Apps → App store** (left softkey) or
**App store** in the main menu (6). The store uses the phone's Internet connection. Set
the clock before connecting so TLS can check certificate dates.

**Applications** and **Games** show up to 25 compatible packages on each page. Use Left and Right
to switch between the category and **Installed**, which has the installed packages of that category.
Packages the store doesn't list aren't shown; the Apps screen uninstalls them. The phone matches packages locally.
The Installed tab loads the remaining catalog pages once and puts all available
updates first, marked with an up arrow. In the unfiltered Installed tab,
**Options → Update all** installs the category's updates directly, one at a time. It
checks installed versions after each success, also while another app or a call is in front, and stops on
cancellation or failure. Completed updates stay installed. Open the app and press
**Options** to choose **Update directly** or **Download, then update**. After the
update, the list is shown again, without the arrow.
For installed apps, **Options → Run** starts the local version. **Uninstall** asks
for confirmation. Libraries and data packages have no Run action. After installing an app the
store asks whether to run it (**Yes** or **No**); an update doesn't ask.

The store keeps the unfiltered catalog in memory until the app closes or its URL
changes. **Options → Refresh** fetches the current listing again. A failed refresh
leaves the existing listing available.

**Search** covers both categories. It matches app names, titles and descriptions, including translated listings.
Type up to 32 characters and press **Search** or Centre. The query stays above the
results on both tabs, even when there are no matches. Use **Options → Search** to edit it.
After searching from a listing, **Back** or **#** returns to the previous tab,
page and selection without a network request.

App details show the version, download size, description and screenshots.
Scroll down for the previews. Use Left and Right to change the selected screenshot,
Centre to open it full screen in Pictures, and Back to return to the same selection.

**Updates** has the [system updates](system-updates.md) and every build to install by hand.
The Store checks space before requesting any payloads. It streams changed default
packages straight to flash and can reopen after reboot to finish an approved update.
**All builds** marks the installed build and the newer ones of its channel. A build's details
show its channel, the installed build and the sizes. A release can offer a
matching bundle of apps as a separate package under Options. While a system update or another
installation runs, no firmware can be installed by hand. Firmware with an older SDK than the phone's is
installed only after a question, also with **Install directly**. The lists don't say the SDK, so the Store asks once the
file is here. After a matching bundle or
coordinated app update succeeds, press **OK** to close the Store. A one-off build is in the
Testing tab under its file name. Installing the
firmware alone leaves the installed apps in place for the new core to relink.

## Store settings

Open **App store → Settings → Store URL** to change the store, even while
offline. The default is `https://fw89.siepatch.dev`. Enter an HTTPS URL or a
hostname, such as `store.example.org`. A port and path prefix are optional,
for example `https://store.example.org:8443/fw89`. A path prefix can be up to
128 characters and applies to every store request. The URL accepts DNS names
and IPv4 addresses. Leave out credentials, queries and fragments.

The Store saves the address when you confirm the editor. **Reset URL** restores
the default. Both addresses use HTTPS with the phone's normal certificate checks.

## Send logs

**Send logs** asks before sending the contents of `/data/fw89var/logs` to
the configured store and shows the destination in the confirmation. Then a
description of up to 256 characters can be entered. **Done** or Centre sends the logs,
also with the description left empty, and **Back** in the empty editor sends nothing. Review
[the logs](logs.md) first. They may contain
device identifiers, crash reports and saved SIM details. The store sends all
regular files in that tree, including subfolders, without redaction. It leaves
the originals in place. Memory card logs and lines still buffered in RAM are
outside this snapshot.

The worker compresses the files in memory with miniz, so the Archives package
is optional. The ZIP is limited to 2 MiB. Cancel stops packing or transmission.
Once the server has received the body, cancelling cannot recall it.

## Downloads

For [system updates](system-updates.md), open **Options** to choose **Install
directly** or **Download, then install**. The following choices apply to
individual catalog downloads and manual firmware installs.

- **Download only** keeps a file in Downloads with its name, version and a
  digest prefix. Open it later in Files. Saving again to the same destination
  shows where the file is. The store never deletes that copy.
- **Download, then install** uses a temporary file on disk. The store checks it and asks
  before installing. Cancel removes the file. The [package installer](apps-store.md)
  removes it when its job finishes, even if the store closed. For a
  [firmware update](updates.md), the updater needs the file across shutdown.
  The next boot removes it when its volume mounts.
- **Install directly** writes a single app to flash while it arrives, and keeps firmware or a
  matching bundle in memory until it is complete and verified. Installation then starts by itself.
  This option never creates a download file or falls back to disk.

**A single app** needs neither disk space nor room for the package in memory. The Store reads the
package's start, checks that it fits, closes what has to be closed, and writes the blocks [over the old version](apps-store.md#over-the-old-version).
Each block is checked before it is written, and the whole package's SHA-256 before the last part of
it is accepted. **An update that is cut off or cancelled after the writing began leaves the app
unusable until it is installed again**; the Store then says so. The same goes for *Update all* and for
files of the package, which are written after its code.

**Firmware and a matching bundle** need memory for the whole download. Before requesting it, the store
checks both free heap and the largest free block and allocates the full size. It leaves 512 KiB for the
system, TLS and UI, and for firmware also space next to the archive for the updater's request and
screens, with the same [limits as ADB](updates.md#ram-uploads-over-adb). For a bundle it budgets another
archive's worth of RAM, and before writing flash it checks the ZIP directory against the remaining heap
for the expanded members and the largest estimated linked module or set of shared files. A bundle needs
workspace for one package at a time. Cancelling releases the buffer. If there isn't enough RAM, close
other apps or choose **Download, then install**.

For disk downloads the phone tries the mounted memory card first, then internal storage if
space or access prevents starting there. When the connection breaks during a
transfer, the store connects again after 5 seconds, and once more after another 20, and goes on where it
stopped. Cancel ends the wait at once. A transfer that had received nothing fails without a wait, and one
that fails must be started again. After a question that a call, the battery or another
installation stood in the way of, the store asks again and keeps the file. The names .fw89-install.pkg89, .fw89-install.upd89
and .fw89-preview.png plus .fw89-transfer.part in Downloads are reserved.
The store replaces one that stayed behind, for example because its card was
pulled during a transfer.
While something is transferred, only **Cancel** and END act. Both stop it, except that END leaves the firmware of
a [system update](system-updates.md#while-it-runs) downloading in the background. A download that fails says why: a certificate, no
connection or answer, *Connection lost*, or that the memory card it went to was removed.

## Protocol

The built-in app in apps/market uses its own HTTP client (below) with the
SDK's TLS client ([browser.md](browser.md#https-the-sdks-tls-client-sdksrctlsc-fw89tlsh)).
The server project is fw89-store-backend. The service uses schema 1. The paths
below are relative to the configured store's base URL, with any prefix preserved.

- GET `/v1/PLATFORM/CHANNEL/release.json` returns the complete update inventory.
  The target export table at `/files/<sha256>.exports.json` is fetched for a firmware change.
  A retry uses the approved local copy or `/files/<sha256>.json` with its pinned hash.
  The core and changed package files use the same download paths as manual installs.
- POST `/v1/logs` sends the ZIP as the request body with `Content-Type: application/zip`
  when there is no description. Otherwise it sends `multipart/form-data` with fields
  `logs` (ZIP) and `description` (UTF-8). Both use a fixed Content-Length.
  Entries start with `logs/`. The server returns HTTP 200
  after storing the archive privately. The client does not follow redirects or retry.
- GET `/v1/apps?platform=PLATFORM&screen=WIDTHxHEIGHT&sdk=0.90&page=1&limit=25&lang=en&q=TEXT` returns apps
  and the total number of matches. `lang` selects English or Russian for searching and displaying listings.
  `screen` gives the active panel size in pixels.
  The shared `sgold` platform can have a 132×176, 130×130 or 128×160 panel.
  An app whose `categories` have `Games` is listed in Games, any other in Applications.
  An app can list supported sizes in its optional `screens` field. Firmware feeds
  use the image name alone. `sdk` is the phone's `FW89_API_VERSION`. The
  server answers with the newest version of each app that runs on it, and leaves out
  apps with none ([limits](../sdk/guide.md#sdk-versions-in-the-app-store)).
- GET `/v1/PLATFORM/channels.json` lists available channels for each model and indicates
  which channels have automatic update plans. `releases` has the names of the builds by channel
  and commit, such as `{"stable":{"4e59af1":"0.2.0"}}`. Older servers don't send it. The release manifest
  has no names, since phones refuse one with a field they don't know.
- GET `/v1/PLATFORM/{stable,testing}/{latest,history}.json` and
  `/v1/PLATFORM/one-offs.json` return updates. PLATFORM is sgold2-240x320
  for E71 and EL71, sgold2-132x176 for S75, S68 and C81, and sgold for SGOLD.
  The store checks both
  the build and the model list. The updater also checks the actual image.
- JSON responses must fit the client's 64 KiB buffer. The client
  reads up to eight screenshot links per entry. Archive and image requests
  use `/files/<sha256>.<extension>`. They require a fixed Content-Length.
  The worker streams the response to disk or the reserved RAM buffer.
  It checks SHA-256 before renaming the file or handing over the buffer. The digest is supplied by the
  same HTTPS service as the file.

While a file arrives, the progress shows the speed over the last 8 seconds and the time that is left
("12 KB/s, ~4:05", `sdk/src/rate.c`) in the place of "Receiving…", which comes back while nothing
arrives. The packages of a system update show the same; there the writing to flash counts too, and packages
that were downloaded before don't.

## The HTTP client (`apps/market/fetch.c`)

A GET or log POST on a thread of its own (`fetch_start`, `fetch_get`, `fetch_cancel`, `fetch_finish`, and
`fetch_drop`, which cancels without waiting: the thread frees the fetch when it ends, so leaving
a page, loading another or closing the app never waits on the UI thread for a connect or a name
being resolved; a sink's `discard` has run by then, so the next download can start at once; the package's code stays until the thread ends: see
[sdk/guide.md](../sdk/guide.md)),
32 KiB of stack (the TLS handshake runs on it), written for POSIX sockets and the SDK's TLS
client because `apps/` sees only `sdk/include/fw89` and libc (NuttX-Apps' `webclient` is not an
allowed include there):

- The host is a number or a name (`getaddrinfo`, IPv4; `fw89 net`'s DNS client resolves it);
  nothing found is `-ENOENT`.
- `connect()` non-blocking with `poll()` in 250 ms steps, Cancel heard between them, and a 5-minute
  limit (NuttX's blocking connect waits for the stack's own 120 s timeout), the result read with
  `SO_ERROR`.
- For `https`, the session is made before the connect (`fw89_tls_new`: the first one parses the
  root certificates, and a server counts its handshake time from the connect) and the handshake
  follows the connect (`fw89_tls_open` until it no longer says `-EAGAIN`, Cancel and the limit
  heard between the steps); everything after it, the request and the answer, goes through
  `fw89_tls_read` and `fw89_tls_write`. A failure
  of the handshake or of the certificate ends the fetch with the TLS client's reason
  (`tls_error`, `tls_text` in the result).
- A download request is `GET path HTTP/1.1`, `Host`, `User-Agent: FW89/COMMIT (MODEL)`, an `Accept` for
  text and `Connection: close` for buffered requests. For fixed-length downloads the phone
  requests `keep-alive` so that it can drain the final TLS record before closing the socket
  itself. The agent, as in `FW89/aea5a04 (EL71)`, goes with every store
  request, the log upload included. A `+` after the commit marks a build with local changes. The
  store's access log counts phones by it. Buffered GETs advertise `Accept-Encoding: gzip`
  and also accept plain responses. After HTTP dechunking, the client checks
  the gzip member, CRC and decoded length within 64 KiB. Fixed-size binary
  downloads request `identity` and reject additional content encodings.
- The answer: the status line and headers up to 4 KiB (Content-Length, Transfer-Encoding:
  chunked, Location, Content-Type); the body to Content-Length, chunked, or to the end of the
  connection, whichever comes first (a server may keep it open); at most 64 KiB (`FETCH_MAX`, `truncated` says so). A connection that ends before
  the length or the last chunk sets `incomplete`, or for a sink is `-ECONNRESET` (*Connection lost*). Something that isn't HTTP is
  shown as it came (`status` 0).
- Timeouts: `SO_RCVTIMEO` in 250 ms waits, so that Cancel is heard within one, and 5 minutes without
  a byte from the server (`FETCH_TIMEOUT_MS`) is `-ETIMEDOUT`. Time spent in
  the local download sink and time waiting at prompts do not count. Cancel is `-ECANCELED`. The handshake's time and the
  answer's are each counted from their own start (the answer's from the request sent), and over
  TLS every byte the client takes from the socket counts (`fw89_tls_received`), not only whole
  records: a record is up to 16 KiB, a minute of GPRS. The long wait accommodates slow links. In the emulator's
  cell a 1440-byte segment takes about 3.7 s of air, and the server's TCP, whose retransmission
  timer is shorter than that round trip, sends segments again that queue in the cell ahead of
  the new ones; 22 s without a new byte were measured in an 8 KiB download that then completed.

For a partially received file, a timeout or broken connection triggers up to two
HTTP range requests in the same transfer. If the initial response advertises
`Accept-Ranges: bytes`, the first reconnect starts after 30 seconds without a
network byte. Resumed connections and servers without that header retain the
five-minute wait. A retry must return 206 with the exact
remaining range and length. The download keeps its hash state and progress across
connections. Cancel, failed verification and uploads never trigger this retry.

`fetch_finish` joins the thread and returns the answer (`status`, `reason`, `location`,
`content_type`, `content_length`, `chunked`, `truncated`, `err`, `tls_error`, `tls_text`,
`body`). The thread's result body is the caller's to free.

Diagnostic builds log the position near the final 32 KiB, a network wait of
10 seconds with the raw TLS byte count since the last successful read, and
local writes taking at least two seconds. A nonzero TLS count during a wait
can indicate a partly received record. These diagnostics omit URLs and content.

Images print `fetch: timeline dns <ms> connect <ms> tls <ms> request <ms> answer <ms> end <ms>
(err <n>)` for each (from the fetch's start, -1 when not reached).

## Testing

- `apps.test_url` (`test/host/market/test_url.c`): parsing and joining URLs (`http` and `https`, the
  default ports, the scheme kept across links and redirects), plus Store URL validation and
  request construction with a custom prefix and port, with ASan and UBSan.
- `apps.test_fetch` (`test/host/market/test_fetch.c`): the client against a server of the
  test's own (Content-Length, chunked, 302, 404, HTTP/1.0 to the end of the connection, 80 KiB
  cut at 64 KiB, connections that end early, one that breaks twice and is resumed, one that gives nothing,
  Cancel during the wait between two connections, not HTTP, a timeout) and against the phone's test server (`httpd.c`, the
  same code), plus connection refused, a name that resolves to nothing, Cancel, and Cancel and
  `fetch_drop` while connecting (a loopback listener with a full backlog). Over
  TLS, against a Python TLS server (`test/host/market/tls_server.py`) with the test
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
- `test_catalog` and `test_download` in the same folder: the catalog's answers, disk downloads, RAM limits, cancellation and verification.
- `test_market_app` runs the Store's own code: keys under a transfer's progress, a second transfer, cancelling,
  why a download failed, and the list during a store job. For system updates: the channel before the first
  choice, what is offered and refused, an update that is hidden, left, refused by the installer or
  waits for another job, and what the phone's own attempts to finish one show.
- `test_release` in the same folder runs the update engine on a flash in memory, and `sdk.test_store_run`
  (`test/host/sdk/test_store_run.c`) who hears how a store job ended. `ui.test_update_retry` checks when the
  phone tries again.
- `test/host/tools/test_appstore.py` plans and installs updates with real modules, among apps that no longer
  run, with a power cut at every write.
- `ui.updates.*` walks the Updates screens (`test/ui/updates.walk`), and `ui.texts_*_updates.*` fails on
  any text there that is cut off.
- The HTTPS test also opens the ZIP received from the client and checks the contents
  against a synthetic log larger than the response buffer.
- **Emulator:** `emu_test market` (`test/emu/market_test.py`) walks the Store offline,
  including editing and resetting the URL.
  `emu_test market-update` (`test/emu/market_update_test.py`) updates an installed app
  from a private HTTPS catalog on EL71, S75, S66 and SL65. It checks editing and clearing
  searches, cached navigation and refresh, matching and empty tabs, the update indicator, both download methods, the progress
  dialogs and the new version.
