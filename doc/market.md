# App store

On E71, EL71, S75 and S68 open **Apps → App store** (left softkey) or
**App store** in the main menu (6). The store uses the phone's Internet connection. Set
the clock before connecting so TLS can check certificate dates.

**Browse apps** lists ten packages at a time, each in its newest version that runs on
this firmware. **Search** uses the same catalog
with a text query. The Search softkey lets you refine it from any page,
even when there are no matches. Choose a result to see its version, download size and
description. Options includes screenshots when available. Pictures opens a
preview on demand.

**System updates** has the latest stable and testing releases, each channel's
history and a list of one-off builds. A different Git revision can be older.
Check the release and version before installing. A release can offer a
matching bundle of apps as a separate package under Options. The details
show its size separately. One-off builds show the uploaded filename so
you can distinguish builds in the same folder. Installing the
firmware alone leaves the installed apps in place for the new core to relink.

## Downloads

- **Download only** keeps a file in Downloads with its name, version and a
  digest prefix. Open it later in Files. Saving again to the same destination
  shows where the file is. The store never deletes that copy.
- **Install** downloads a temporary copy, checks it and asks
  before installing. Cancel removes that copy. The [package installer](apps-store.md)
  removes its temporary copy when its job finishes, even if the store closed.
- A [firmware update](updates.md) needs its source across shutdown. The store
  hands the file to the phone's updater. The next boot removes the staging
  file when its volume mounts.

The phone tries the mounted memory card first, then internal storage if
space or access prevents starting there. A transfer interrupted after it
starts must be retried. The names .fw89-install.pkg89, .fw89-install.upd89
and .fw89-preview.png plus .fw89-transfer.part in Downloads are reserved.
The store replaces one that stayed behind, for example because its card was
pulled during a transfer.

## Protocol

The built-in app in apps/market uses the browser's HTTP worker with the
SDK's TLS client. It contacts https://fw89-store.siepatch.dev only. The
server project is fw89-swouta. The service uses schema 1.

- GET `/v1/apps?platform=PLATFORM&sdk=0.90&page=1&limit=10&q=TEXT` returns apps
  and the total number of matches. `sdk` is the phone's `FW89_API_VERSION`. The
  server answers with the newest version of each app that runs on it, and leaves out
  apps with none ([limits](../sdk/guide.md#sdk-versions-in-the-app-store)).
- GET `/v1/PLATFORM/{stable,testing}/{latest,history}.json` and
  `/v1/PLATFORM/one-offs.json` return updates. PLATFORM is sgold2-240x320
  for E71 and EL71, sgold2-132x176 for S75 and S68. The store checks both
  the build and the model list. The updater also checks the actual image.
- JSON responses must fit the browser's 64 KiB page buffer. The client
  reads up to eight screenshot links per entry. Archive and image requests
  use `/files/<sha256>.<extension>`. They require a fixed Content-Length.
  The worker streams the response to disk and checks SHA-256 before the
  file becomes visible under its final name. The digest is supplied by the
  same HTTPS service as the file.
