# Store app: plan (for the owner's review)

*2026-12-18, fw89-packages. A plan only: nothing here is implemented. Owner's brief: an internet
store for FW89's packages, with no packages on the card (D127, amended).*

The store fetches packages from a server and installs, updates and uninstalls them in the apps
area. It does not replace installing a file opened in Files or given to `install` in the
terminal: both stay.

## 1. Connectivity

| Link | State in FW89 today | Throughput | Boards |
|---|---|---|---|
| **GPRS** | Osmocom upper stack with FW89's layer 1 (doc/gsm.md, "Packet service"). Attach and PDP context work in the emulator's cells: both EL71 and S75 got PDP Accept and a TUN address. One timeslot. **Never run on a real network or handset.** The browser does HTTP and HTTPS over the TUN device, tested on the loopback and through the emulator. | CS-2 to CS-4, about 1.5–2.5 KiB/s on one slot | EL71, E71, S75, S68. **Not the S66/S65:** GSM layer 1 is not ported to the PMB8875 (doc/sgold-port.md). |
| **Bluetooth PAN** | PAN User to a tethering phone (BNEP, DHCP on a TAP interface; D94, doc/bluetooth.md). Bluetooth works on the owner's EL71 (2026-12-15). Unverified on hardware on the E71, S75 and S68. Tested end to end in the emulator against a simulated peer. | FW89 keeps the BRF6150's UART at 115200 baud (doc/hw/bluetooth.md; the stock switches to 921600): at most about 11 KiB/s. The stock's switch would raise that. | EL71, E71, S75, S68. **Not the S66/S65** (no controller driver). |
| Data cable (OBEX, D71) | The PC can write files to the phone with the stock tools. | 115200 baud and up | All, S66 included |

**Recommendation:**
- Build the store on plain sockets (TCP and DNS through NuttX), so it works over whichever
  link carries the default route. PAN is the first one to test, because it is the only one
  that works on hardware today. GPRS follows once it runs on a real network.
- The **S66 and S65 have no network link.** On them the store can't download. Their packages
  come from the flasher, or from a file put on the phone over the cable and installed from
  Files. Their store screens can still list, update from a file, and uninstall. Section 6
  covers getting packages onto an S66 without the card.

## 2. Server

### Catalog format

**Recommended:** one small JSON or line-based index per firmware build, fetched first, then the
package files.

```
catalog/<board-family>/<firmware-build>/index.txt
packages/<name>-<version>-<build>.pkg89
```

Each package entry in the index has:
- name, version, kind (app, console, library), size;
- SHA-256 of the file;
- sdk=MAJOR.MINOR and abi=STRUCTS (as in the manifest, sdk/README.md "Versions");
- requires (the libraries it needs, with minimum versions, as the manifest has them);
- firmware=1 for FW89's own packages, and the exact firmware build they belong to;
- a one-line description and its translations;
- an icon (a small PNG; optional);
- licences: the names of the licences the package carries (share/LICENSES.txt).

Format options:
- **A line-based `key=value` format,** like the manifest. Recommended, because the store already
  parses it (lib/appstore) and the S66 needs no JSON parser.
- JSON: easier for tools, but it needs a parser in the store app (the tree has none).
- A binary index: smallest, but hard to edit and review. Not worth it at tens of packages.

### Hosting

**Recommended: static files** on GitHub Releases or Pages, or any plain web server and CDN. A
release script (`tools/store/publish.py`) builds the index from the kits' packages. No server
code is needed.

Alternatives:
- A dynamic API, e.g. for search or per-phone updates. Not needed: the index is a few KiB.
- Hosting on the phone owner's PC over PAN: useful for development (a local `python -m
  http.server`). The store takes a configurable base URL for it.

GitHub serves only HTTPS, and redirects release downloads to another host. The store follows
redirects, at most 3.

### Versions and what each package needs

- **SDK packages** (apps and libraries built with the SDK alone) carry `sdk=` and `abi=`. The
  store offers them to any firmware whose SDK is compatible (same major version, minor at least
  as new, same abi), as the installer already checks.
- **Firmware packages** (`firmware=1`: javavm, videoengine, codecs, cjkfont) import the core's
  internal functions (sdk/exports-firmware.txt). They are built with one image, and the store
  must offer only the build for the exact firmware build.
  - Today the relink after a new image also relinks them against the new core. An internal
    struct that changed between the two images would then go unnoticed, so this is an open risk
    now, not only for the store.
  - **Recommended fix (before the store):** fw89pkg writes `build=<firmware build id>` into a
    firmware package's manifest. The store refuses to open (or relink) one whose build differs
    from the core's, and the UI says "Update needed". The store app then fetches the matching
    build.
- **Per board, SGOLD vs NewSGold.** A package is built for one image family: sgold2-240x320
  (EL71, E71), sgold2-132x176 (S75, S68) and sgold-132x176 (S66, S65). The firmware packages
  differ for each family. SDK apps are ARM code with no board specifics, but today they are
  built per image (the image's `FW89_DEBUG` and `FW89_SGOLD_FULL`). The catalog's path carries
  the family and the firmware build, and an SDK package may be listed in several families'
  indexes as the same file.

### Integrity and signing

D111 decided: no signing and no prompts for installing a local file. The network changes the
threat: a file from the internet runs with full rights (FW89 has no process isolation).

Options:
1. **HTTPS and SHA-256 in the index, no signature.** Integrity is that of the TLS connection
   and of the hosting account. A compromised hosting account means a compromised store.
2. **A signed index** (recommended). One ECDSA P-256 signature over the index, made by the
   release script with a key kept off the server. The core holds the public key (64 bytes).
   Package files are checked against the index's SHA-256.
   - Mbed TLS (in the "tls" package) verifies P-256. Mbed TLS 3.6 has no Ed25519.
   - The cost is one verification per index fetch, under a second on the phone.
   - A stolen hosting account can then only withhold updates, not push code.
3. Signing every package. It adds nothing over (2), as the signed index pins each file's
   hash.

The local-file installs stay unsigned and without prompts, as D111 says.

### Licence texts

Each package that contains third-party code carries `share/LICENSES.txt` (D127). The details
screen shows the licence names from the index, and About lists the texts once the package is
installed, as now. The server also publishes each package's LICENSES.txt next to it, so that
the licence can be read before the download.

## 3. On the phone

### Screens

- **Browse:** a list of the catalog's packages: name, size, and a state (installed, update,
  not installed). The default apps come first, then by name. A filter: All / Installed /
  Updates.
- **Details:** description, version, size, what it requires and what requires it, licences, and
  the free apps area. Buttons: Install, Update, Uninstall, Open.
- **Install and update:** the existing progress dialog (D111): download first, then the
  install. Cancel during the download.
- **Uninstall:** the existing confirmation and job. A library that others need is refused, as
  now.
- **Updates:** an "Updates (N)" entry on the store's first screen, and "Update all".

### Updates

- When the store opens with a link up, it fetches the index (If-Modified-Since). It then compares
  versions and, for firmware packages, the build.
- No background polling at first: GPRS costs money and battery. Later, an opt-in daily check
  could run while charging.
- An update installs the new record and then removes the old one (the store's existing
  replace). A power cut between the two leaves one of the two, never neither (D111's power-cut
  test).

### Downloads: where they land, and resuming

| Option | For | Against |
|---|---|---|
| **A temp file in /cache** (`/cache/store/<name>.part`), resumed with HTTP Range after a drop or a power cut; checked against the SHA-256, then installed with the existing installer, then deleted | Resumes at any byte. The installer stays as it is. The SHA-256 is checked before any flash write in the apps area. | Needs room in /cache for the largest package (FFmpeg 0.9 MiB as .pkg89; EL71 /cache is 5 MiB). Each byte is written twice. |
| Streaming into the apps area | No temp space. One write. | The installer must accept a stream. A drop or cut means starting again, as the record is not complete. The hash is only known at the end, after the flash was written. |

**Recommended: /cache temp files with Range resume.** On a phone where /cache is in RAM (an S66
with no FW89 disk), the store downloads nothing (the S66 has no link anyway).

### The S66 and S65: low RAM and a small screen

These have 8 MiB SDRAM and a 132x176 screen. They have no network link (section 1), so the
store there is a list of installed packages, an "Install from file" action, and Uninstall. That
is what Settings → Apps already does. **Recommended:** no separate store on the SGOLD phones
until they have a link. Settings → Apps remains their store.

On the S75/S68 (132x176), the screens are lists with one line per package and the details on a
separate screen.

### TLS: how the store gets it while Mbed TLS is a package

Mbed TLS (257 KiB) is still in the core today (the SDK's `fw89_tls_*`). The owner wants it in a
package. The store needs it to fetch anything over HTTPS, including the package itself.

Options:
1. **Keep TLS in the core.** Simplest, at 257 KiB of core.
2. **A "tls" library package behind a shim** (as the video engine), plus a bootstrap without TLS
   (recommended):
   - The core keeps SHA-256 (a few KiB) and, at build time, a list of the default packages
     built with the image: name, size, SHA-256.
   - With no tls package installed, the store fetches tls.pkg89 over plain HTTP. It checks the
     file against that built-in hash before installing it, then continues over HTTPS.
   - A changed or poisoned HTTP download fails the hash check and is not installed.
3. Requiring the tls package to be flashed with the kit, and failing without it. Fragile:
   uninstalling it locks the store out.

## 4. Bootstrapping a phone with an empty apps area

An empty apps area now only happens after a flasher run without packages, or a broken store.
Erase drives keeps installed packages (D127).

**Recommended:** the core keeps a small "Restore apps" action (Settings → Apps). With a link
up, it fetches the default packages for this firmware build over plain HTTP: tls first, then
the store app, then the rest. It checks each against the SHA-256 list built into the image.
- It needs no TLS and no trust in the server: the hashes come from the image itself.
- It costs the list (about 40 bytes a package) and a minimal HTTP GET with Range (a few KiB).
- The store app itself is a package. It is installed by this action or by the flasher.

Alternatives:
- The flasher always writes the defaults (as the kits do now). This remains the primary path;
  the action is for recovery without a PC.
- Keeping the store app in the core: more core for a screen rarely used.

On the S66, recovery is the flasher, or package files sent over the cable (OBEX) and installed
from Files.

## 5. Open risks

- GPRS has never run on a real network. The store's first hardware test has to use PAN
  (EL71).
- Firmware packages and the image must match exactly (section 2). The fix is a small change
  and is worth doing before the store.
- The relink after a new image rewrites every package (D127). A store update of the image
  (not planned here) would bring the same delay.

## 6. Phases and effort

| Phase | Content | Effort |
|---|---|---|
| S0 | `build=` in firmware packages' manifests and the store's check (section 2) | 1–2 days |
| S1 | Server side: `tools/store/publish.py` (index, hashes, signature, licences), static layout, hosting on GitHub | 2–3 days |
| S2 | TLS as a package: "tls" library, a shim for `fw89_tls_*`, plain-HTTP bootstrap with built-in hashes | 3–4 days |
| S3 | The store app (SDK app package): index fetch and verify, browse, details, install/update/uninstall via the existing jobs, /cache downloads with Range resume | 5–8 days |
| S4 | "Restore apps" in the core | 2 days |
| S5 | Emulator tests: a local HTTP server through the emulator's PAN peer (doc/bluetooth.md) and its GPRS relay; drops, power cuts, a bad hash, a bad signature, a full apps area | 3–4 days |
| S6 | Hardware: PAN on the owner's EL71 with Android tethering, then GPRS when it is ready | with the owner |

About 3–4 weeks of work in all, S6 not counted. S0 is useful on its own and could come first.
