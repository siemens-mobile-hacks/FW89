# System updates

**App store → Updates** shows the installed build and three rows.

* **Check for updates** asks the chosen channel for its newest release.
* **Channel** is **Stable** or **Testing**. The phone remembers the choice. Before the first choice it is
  the channel that lists the phone's own build: Testing if only that one does, otherwise Stable.
* **All builds** lists the builds of each channel under its own tab, newest first, to
  install one by hand. It opens on the chosen channel. Left and Right change the tab.

A build goes by its name with the commit next to it, such as `0.2.0 · 4e59af1`. The names come from
`channels.json` ([store server](market.md#protocol)). Without them a build goes by its commit.

## A found update

**Update found** shows the offered and the installed build, and whether the phone restarts. It names
the apps that would be removed and the reason for a smaller offer.

* **Install now** starts the update. The row shows how much there is to download.
* The next row names what to install. It is there only when both have changed.
  * **Firmware and apps** is the default. If the new apps cannot fit, the Store offers the
    firmware alone and says why.
  * **Only the firmware** checks the installed modules against the target export table and SDK,
    including any space needed to relink them.
  * **Only the apps** keeps the installed firmware. If the apps need a newer SDK, the Store
    offers both. This choice installs without a restart.
* The last row names how to install.
  * **Install directly** keeps the firmware archive in RAM and streams compressed
    app packages straight to flash. It needs no free disk space.
  * **Download first** checks the combined space for all required files,
    preferring a mounted card and then internal storage. It downloads the firmware
    and verifies every required package before starting the firmware installer or
    changing the apps area. Keep the card inserted through the restart. The phone
    checks saved packages again before installing them and deletes them on success.
    Temporary packages live in `/card/Downloads/.fw89-update` or
    `/data/fw89var/updates/packages`.

If the chosen way lacks space or memory, the message names the other one. Either way an update of the apps
needs about 1 KB on the phone's own disk to be remembered. When that disk is full, the Store says so and
offers the firmware alone.

The list of builds has no dates, so the Store can't tell which of two channels is ahead. If the phone's
build is from the other channel, the offer is called **Newest build** and says that the phone's build may
be newer. A channel whose firmware has an older SDK than the phone's gives "Your build is newer than the
ones in this channel". Its builds can still be chosen under **All builds**.

An app that runs now and wouldn't with the new firmware stops the update. The Store names it, and once it
is uninstalled the update can go on. An app that doesn't run now, for example because it was made for an
older SDK, is in nobody's way. It stays as it is, unless the release has it too
([ownership](#ownership-and-retirement)).

## While it runs

Nothing is downloaded while the battery is too low for the firmware installer. The firmware comes first.
**Cancel** stops that and leaves the offer on the screen. The packages follow. **Hide** closes their progress and lets the update go on, and so does **Back**, to any screen of the
Store. Until the update ends, **Updates** has the row **Update in progress**, which shows the progress again, as does
**Install now**.

END goes to the idle screen at any point, and the update goes on in the background. While the firmware is being
downloaded, the Store opens on its progress again. What goes wrong meanwhile is shown over whatever is in front, under
the words **System updates**.

An update that will restart the phone needs the Store: Back from its first screen leaves it open in the
background, and ending it, for example in the task switcher, gives the update up. **Only the apps** goes
on without the Store.

If another app is being installed or removed when the packages are due, the update waits for it. No other
firmware can be installed until the update has ended.

When everything is ready the phone restarts by itself if **Update found** is still on the screen. Otherwise
the Store asks with **Ready to update**, where **Cancel** gives the update up. After END the question waits in the
Store. It asks again after a call, a
low battery or a running installation was in the way, and what was downloaded is kept meanwhile.

Other apps are closed only when the first change of the apps area is due. An update that fails before that,
for example in a download, closes none.

An update that fails or is given up before the restart has changed nothing. Its saved packages and plan are
deleted, and the next update starts from the beginning.

## An unfinished update

After an interruption **Updates** is called **Unfinished update**. It shows the approved build, the
number of apps still to update and why the last attempt failed.

* **Continue update** installs the remaining apps. The phone also
  [does this by itself](#the-phones-own-attempts), and this row does it at once.
* **Cancel update** asks first, then leaves the remaining apps as they are and relinks them for
  the installed firmware. Completed changes stay installed.
* **All builds** stays available.

If the phone has other firmware than the approved build and that build's export table isn't at hand, the
update cannot continue. This happens when the power failed before the firmware was written, or when
another build was installed by hand. The Store then cancels it, relinks the apps and asks to
check for updates again.

With a firmware change the phone restarts once. The new core relinks surviving
apps and defers obsolete records identified by their installed sequence and
body CRC. An app that still needs relinking cannot run until the Store finishes
or the phone successfully relinks it. **Cancel update** attempts that
relink immediately. If there is too little room for a second copy of an old
app, free space or finish updating to use it again.

### The phone's own attempts

The phone goes on with an unfinished update when the home screen, the Store's first screen or **Updates**
is in front and no Store job runs. It looks every two seconds. What is still to be downloaded needs an
Internet connection: mobile data, Bluetooth or USB. Packages that are already on the card or the phone's
disk need none.

* After a failure it waits a minute, then twice as long each time, up to an hour. The wait starts when the
  error is closed, so there is time to cancel the update. Losing the connection and **Continue update** both
  set it back.
* Without the card, or with too little space, waiting doesn't help. The phone tries again when a card is
  inserted, when the phone's disk or the apps area has more free space than at the failed attempts, or when
  the Store is opened.
* The first attempt is shown in the Store. After a failure the next ones run behind the home screen. Each
  reason is shown once until the phone is started again. After that only **Updates** tells it. An attempt
  behind the home screen that succeeds ends with the message "Update complete".

## Publishing a release

Keep the three platforms `sgold`, `sgold2-132x176` and `sgold2-240x320`.
Each phone checks its own flash map. A clean flasher kit build writes four
kinds of Store input in each platform directory.

* The core-only `.upd89` still works on its own.
* A sibling `.release.json` lists the core size and SHA-256, revision, SDK, every default
  module and resource group, migration rules and the digest of the target export table. Include
  unchanged apps so the phone can update from any previous release.
* A sibling `.exports.json` contains SDK structure versions and the public
  and internal exports. The Store checks its digest against the manifest.
* `packages/<sha256>.pkg89` contains one ordinary [SDK package](../sdk/guide.md#packages)
  per bundle. Use the same file for the app catalog. Keep the optional offline
  collection for cable installs if desired.

Place the core and both JSON files together in the Store's dated stable or testing folder.
Merge package files into the shared `uploads/packages/` directory. Upload each
hash once across all platforms and dates. The publisher also looks in the
release's `packages/` and its existing public pool. It checks the core, package
hashes, binary metadata and checksum tables, sets the channel and publishes
`/v1/PLATFORM/CHANNEL/release.json` and immutable copies at
`/files/<sha256>.json` and `/files/<sha256>.exports.json`. Keep the files for retries.
Each JSON document is limited to 64 KiB after HTTP decoding. The SHA-256 covers
the decoded file, including the final newline. The client requests the exports
only to check an update to a different firmware revision.

The release contains `format` (`FW89/2`), `platform`, `channel` (null in the kit),
`commit`, `sdk`, `firmware`, `packages` and `migrations`. Package entries group all
parts of one archive, so sizes and hashes appear once per download. Migration
pairs give the old and new IDs, with null for a retirement. Export rows contain
a name, physical address, structure mask and optional console address. Addresses
and masks are strings to preserve the full integer range.

Package and manifest digests detect corruption and pin retries. **The configured Store
is trusted to supply firmware and executable code.** Use a trusted HTTPS endpoint.
There is no separate signature or rollback counter. Publishing a new manifest with
the same core revision updates only the apps.

The builder writes `build/PLATFORM/sdk/contracts.json` for the maintainer. Save a
copy per published platform. To compare the current SDK with a saved snapshot,
run the following command before publication.

```sh
python3 tools/appstore/release.py build/sgold path/FW89-REV_SGOLD.upd89 \
  --previous archive/sgold/contracts.json
```

## Ownership and retirement

The build's packages.txt is the complete default set for each platform. The
factory image and release builder use the same host linker. Each managed record
has a receipt derived from its input, independent of its linked address.
Reinstalling a file locally does not bestow managed ownership. User data lives outside the
records being retired.

An update leaves a package that was installed by hand alone while something in it runs. When nothing in it
runs with the phone's SDK or the new one, it counts as missing: the release's package takes its place and
is managed from then on. Its data stays.

Uninstalling records the name of every package that went in
`fw89var/updates/omitted`, the users of a library included, whether it was managed or
installed by hand. If the job stops half way, it records those of which nothing is left. The next update
completes the others. When the name can't be saved, the package stays uninstalled and the
log says so, but the next update installs it again. Explicit installation clears
the name of that package alone. Others that went with it stay out until the user
installs them too.

An update respects these choices and propagates them to replacement IDs. It also
leaves out a package that isn't installed and requires an omitted one that isn't
there, directly or through others. An installed package is not left out: if its
new version requires a package that is missing, the Store refuses the app update
and offers only the firmware. Installing the missing package resolves this.

Record each change once in [updates.toml](../tools/appstore/updates.toml). Keep
the history. For example, retiring `oldcalc` and replacing `reader` with `viewer`
uses the following entries.

```toml
[retired]
packages = ["oldcalc"]

[replacements]
reader = "viewer"
```

Chains resolve to the final ID. A cycle, reuse of a retired ID or an absent
replacement fails generation. Omission of an entire bundle leaves it installed.
A changed bundle can shed obsolete parts. A shared library in use stays installed.
Updates preserve unrelated packages, local overrides and newer versions. Rules
operate on package IDs. They do not rewrite application data or shortcuts.

## Space and recovery

The Store downloads the inventory first. Before any payload request it simulates
record slots, writable runs, erase blocks, RAM windows, moves and relinks on the
actual layout. It can reclaim the records it replaces when keeping both copies
would exceed capacity. Other user packages remain protected. No fixed allowance is held
back. Firmware-only gets its own check. The selected storage mode is checked before a payload GET.

The Store saves the approved manifest in `/data/fw89var/updates/release.json`.
The separate `pending` record contains its digest, channel, update mode, storage
choice and the identities of records to skip during startup relinking. A combined
update saves consent after verifying downloads and before reboot. An apps-only
update saves it before requesting packages. On restart the Store verifies the
local manifest against the approved digest. A missing or damaged copy can only
be replaced from the immutable URL for that digest. Direct installation and a
download to the card also allow this fallback when only the small consent record fits.

The separate `omitted` file stores package IDs as NUL-terminated names
and an extra zero. Both binary records have a CRC-32 prefix and use the existing
temporary file and rename mechanism. Neither consumes space in the apps area.

Each changed bundle needs one GET from `/files/<sha256>.pkg89`. The manifest pins
the hash of the manifest and checksums together. The phone inflates one 32 KiB
window at a time, checks each block before use and verifies the complete ZIP
digest. It resolves imports and relocates code to physical flash during the
write. It skips matching records inside a changed package. Direct installation needs no card or temporary
package file.

For a managed replacement the planner first tries the existing address, including
growth into adjacent space. It accounts for every erase block that could change
and for moving any neighbours out of those blocks. If that layout cannot fit,
it tries a separate copy and then early reclamation of approved records. It can
also try the largest independent single-record package first. If these attempts
fail the Store refuses the app update before requesting any packages.

An in-place write uses one erase block of working RAM plus four bytes for
relocations that cross a boundary. The writer compares the relocated bytes
against flash. It skips identical blocks and writes the new header and commit
after verification. The package checksums cover the incoming bytes before
relocation, so a changed package still needs a complete download.

With a separate allocation the old copy normally survives until the new one
commits. In-place updates mark the old record dead just before the first erase.
Early reclamation can also remove old records after the first verified input
block. An interruption can then leave an app temporarily unavailable, until the phone
[finishes the update](#the-phones-own-attempts). A damaged record of the approval or of the plan is logged
and deleted, and the apps are relinked for the installed firmware. If the record can't be read at all, for example while a PC has the
drive, nothing is deleted and the phone looks again after a minute.
The planner compares receipts again and restarts an incomplete package.
Success clears pending consent and cached update files. If the Store is in front when the
apps finish, it waits for OK and closes. Preferences survive. The
firmware flash operation has its own [power-loss limits](updates.md).
