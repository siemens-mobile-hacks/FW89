<!-- SPDX-License-Identifier: MIT -->
# Building programs, apps and packages

Apps in `apps/` are linked into the image (sdk/README.md). The same SDK also builds **modules**
that the phone loads by itself: a console program, a UI app or a library, each one
relocatable ARM `.elf` file. You can open a module from Files or the terminal to run it from RAM,
or install it, alone or in a **package** (`.pkg89`, several modules and their resources). How the
phone stores, links and runs them is in [../doc/apps-store.md](../doc/apps-store.md).

## Quick start

With Python 3.11 or newer, a native C17 compiler (`cc`) and the ARM GNU toolchain on PATH, run these commands
from the unpacked SDK or a built tree.

```sh
python3 tools/sdk/fw89pkg.py new sample
python3 tools/sdk/fw89pkg.py build sample
python3 tools/sdk/fw89pkg.py check sample/sample.pkg89
python3 tools/sdk/fw89pkg.py info sample/sample.pkg89
```

Use `new sample --console` for a terminal program or `new sample --launcher` for a home screen. Set
`FW89_SDK` or pass `--sdk DIR` to select a different SDK. For a standalone
distribution run `python3 tools/sdk/distribute.py build/sgold2-240x320 sdk.zip`.
The SDK keeps private service headers and exports out of the distribution.
Transfer the package to Files and open it to run or install it. With ADB enabled,
`adb push sample/sample.pkg89 /data/` followed by
`adb shell fw89 install /data/sample.pkg89` installs it directly.

## Project manifest

Commit one `fw89.json` at the repository root. The same `fw89pkg.py build DIR` works locally
and in automation. It writes `DIR/<name>.pkg89` unless you pass `-o FILE`. Use
`--modules-dir DIR` to keep the linked modules for debugging. The SDK checks the package
before writing it. A project created by `new` has a manifest and `src/main.c`.

```json
{
  "schema": 1,
  "name": "counter",
  "version": "1.0",
  "title": "Counter"
}
```

These four fields are required. The ID follows the module naming rules below. Versions are
strings in the form `N`, `N.N` or `N.N.N`. Raise the version when publishing changed code.
One repository builds one UI app or console program, optionally with up to seven libraries.
There is no dependency resolver. Commit source dependencies, generated inputs, artwork and
license notices with the project. Check out the chosen FW89 revision and prepare its SDK
before the build. The builder selects the SDK, compiler and revision. SDK compatibility
bounds describe what the app can run on.

By default the SDK compiles `src/**/*.c`, adds `src` to the include path and includes the
files directly under `share/`. Use `FW89_APP(FW89_APP_NAME, FW89_APP_VERSION, counter_app);`
or `FW89_CONSOLE_PROGRAM(FW89_APP_NAME, FW89_APP_VERSION);` in your code. The compiler defines the
two strings from the manifest for each module. The primary module also gets
`FW89_APP_TITLE` for its English display name. Existing literal names and versions must
match. Keep the entry point, exported symbols, stack size and file handlers in C.

Here is a project with a bundled source dependency, an independent library and store data.

```json
{
  "schema": 1,
  "name": "weather",
  "version": "1.2.0",
  "title": { "en": "Weather", "ru": "Погода" },
  "description": { "en": "Five-day forecast.", "ru": "Прогноз на пять дней." },
  "authors": [{ "name": "Example developer" }],
  "license": "MIT",
  "homepage": "https://example.org/weather",
  "categories": ["Applications"],
  "screenshots": {
    "240x320": ["screenshots/large.png"],
    "132x176": ["screenshots/small.png"]
  },
  "sdk": { "min": "1.0" },
  "build": {
    "sources": ["src/**/*.c", "vendor/cjson/cJSON.c"],
    "includes": ["src", "vendor/cjson"],
    "defines": { "CJSON_NESTING_LIMIT": 32 }
  },
  "libraries": {
    "units": { "version": "1.0", "sources": ["lib/units.c"] }
  },
  "resources": { "cities.dat": "assets/cities.dat" }
}
```

- Paths are relative to the project and must stay inside it. An explicit list replaces
  its default. Each source pattern must match. Files are sorted within a pattern, and
  overlapping patterns compile the same path once. Sources can be C or assembly (`.c`, `.s`, `.S`).
  Defines accept integers or strings, which become C string literals.
- `libraries` maps each library name to a version and build fields. Each library uses
  `FW89_LIBRARY` and `FW89_EXPORT`. Libraries are built in declaration order and available
  to following modules. Every required non-core provider and imported symbol must come
  from the bundle. Declare runtime version requirements in C with `FW89_REQUIRES`.
- `resources` maps up to 32 flat installed names to source paths. An empty object disables
  automatic inclusion. Screenshots are separate store assets and stay out of the download.
- `title` and `description` can be strings or language maps with an English (`en`) default.
  The package carries English text. The store reads translations from the repository
  (currently Russian, `ru`). `screenshots` is an ordered list of PNG paths, or a map
  from screen sizes to lists, with an optional `all` fallback. Authors have a required
  `name` and optional `email` and `homepage`. Use an SPDX identifier for `license`.
- `categories` is `["Applications"]` or `["Games"]`, the two lists of the phone's App store. Without it
  the app is in Applications.
- `icon`, `platforms`, `screens`, `sdk.min` and `sdk.max` use the values in
  [App store metadata](#app-store-metadata). Unknown fields and duplicate keys fail the build.

### Custom commands

For ports such as Agave, replace source lists with argument arrays and paths to the
linked ELF modules. The SDK still owns packaging. The following shape matches Telegram.

```json
{
  "schema": 1,
  "name": "telegram",
  "version": "1.3",
  "title": "Telegram",
  "build": {
    "commands": [["make", "-j8", "modules"]],
    "output": "build/telegram.elf"
  },
  "libraries": {
    "emoji": { "version": "1.2", "output": "build/emoji.so" }
  }
}
```

Commands run sequentially in the repository root, with no shell expansion. A nonzero
exit stops the build. They inherit the process environment plus `FW89` (absolute source
or distribution root), `FW89_SDK` (selected SDK directory), `FW89PKG` (absolute script path),
`FW89_APP_NAME`, `FW89_APP_TITLE` and `FW89_APP_VERSION`. Use `python3 "$FW89PKG" cc --sdk "$FW89_SDK" ...`
and `elf` for modules. A command can invoke a checked-in build script or Makefile. Provide
the toolchain it needs. Agave needs the full FW89 source tree for zlib. Never fetch inputs
at build time. The SDK does not enforce network isolation.

**Custom commands run with your user privileges.** Use `--no-commands` to reject them.
Build third-party checkouts in disposable isolated workers without network, credentials,
or publication access. Pin the app and FW89 commits and use a fresh checkout for each build.

### Firmware projects

The firmware's own `apps/` manifests use `build.firmware: true` and source and screenshot
paths relative to the FW89 root. CMake supplies board-specific sources, generated headers,
private imports and platform libraries. After a platform build, for example, run
`python3 tools/sdk/fw89pkg.py build apps/organizer/calculator -o build/calculator.pkg89`.
Only apps selected as packages on that board have a package target. Built-in system
screens remain part of the image. External projects cannot select firmware mode.

Firmware libraries, fonts and dictionaries have a `packages/<id>/fw89.json` with
`"build": {"firmware": true}`. CMake owns their build targets and inputs. Their
screenshots also use paths from the FW89 root. To build one, run
`python3 tools/sdk/fw89pkg.py build packages/cjkfont -o build/cjkfont.pkg89`.

Each platform build writes `build/<image>/packages/store.json`. This JSON object
maps the filename of each distributable module or package to its manifest path
relative to FW89. It includes optional packages and respects each manifest's
`platforms`. The separate `packages.txt` lists packages preinstalled by the image.

Projects without `fw89.json` keep the legacy behavior of compiling top-level C files,
reading the ID and version from C and using optional `share/` and `catalog.json` files.

## Tools and examples

Everything here goes through `tools/sdk/fw89pkg.py` and a firmware build's SDK directory,
`build/<image>/sdk` (`tools/fw89.py build` makes it): its `include/` (POSIX from NuttX and the
SDK headers), `exports.txt` (every name the firmware exports to modules) and `sdk.json` (the
compiler flags). A module built against one firmware runs on any later one that still exports
the names it imports, with the structures in versions it accepts (see "Versions").

## The templates

`sdk/templates` has one of each kind; `make` in a directory builds it (set `FW89_SDK` to your
build's SDK directory; the default is `build/sgold2-240x320/sdk`):

| Template            | Makes          | What it shows                                              |
|---------------------|----------------|------------------------------------------------------------|
| `console`           | `hello.elf`    | `main(argc, argv)`, stdout, reading stdin until Ctrl-C    |
| `ui-app`            | `counter.elf`  | a `struct fw89_app_definition` app, as in sdk/README.md            |
| `library`           | `textutil.so`  | `FW89_LIBRARY` and `FW89_EXPORT`                            |
| `package`           | `shout.pkg89`  | a program and the library it uses, plus a resource file    |

The app templates each contain a working `fw89.json`. The library template also shows
how to build a single module directly. The image build compiles the examples (`build/<image>/sdk/examples`), so they keep up with the SDK.

### A launcher

Run `python3 tools/sdk/fw89pkg.py new myhome --launcher` and then
`python3 tools/sdk/fw89pkg.py build myhome`. The generated UI app declares
`FW89_LAUNCHER` and sets `"launcher": true` in its project. Keep both declarations.
The sample stores four favorites and uses a snapshot for keypad search. Copy any
borrowed selection before returning from the picker callback.

Opening the file runs the launcher as an ordinary app. After installing it from Files,
choose Preview to try it or Use as home screen to activate it. You can also switch
at any time in Settings → Appearance → Launcher. END leaves a child screen and
returns home. At home, END opens the system Phone menu, where you can restore the
built-in home. The shell owns the lock screen. A startup interrupted during the first
minute can restore the previous home, so verify the selection after a restart.

A launcher that closes starts again the next time the idle screen is needed. If it closed within its
first minute or had no memory to start, the built-in home stands in until another screen has been
open. The held switcher key (Stop current app) closes it from a child screen only.

## A module

```c
#include <stdio.h>
#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("hello", "1.0");   /* name, version */
FW89_STACK_SIZE(32768);              /* optional: the stack, 16 KiB if not named */

int main(int argc, char **argv) {
	printf("hello, %s\n", argc > 1 ? argv[1] : "world");
	return 0;
}
```

```sh
SDK=build/sgold2-240x320/sdk
tools/sdk/fw89pkg.py cc --sdk $SDK -c hello.c -o hello.o
tools/sdk/fw89pkg.py elf --sdk $SDK -o hello.elf hello.o
tools/sdk/fw89pkg.py info hello.elf
```

`fw89pkg.py cc` is `arm-none-eabi-gcc` with the SDK's flags (`fw89pkg.py flags` prints them for
a build system of your own). `fw89pkg.py elf` links objects and archives with `ld -r` into the
module, keeps only what the entry point and the exports reach, and records what the module
imports and from whom. It fails for a name that neither the firmware nor a `--lib` library
exports, for Thumb code unless `--thumb` is given (modules are ARM code, which is faster on the
ARM926 and what the hot code needs), for thread-local variables, constructors and any relocation
the phone's linker doesn't apply.

The manifest macros of `fw89/package.h` describe the module:

- `FW89_CONSOLE_PROGRAM(name, version)`: a console program; its entry point is `main`. It runs as a task
  of its own with the terminal as stdin and stdout; Ctrl-C (the left softkey while it runs)
  kills it, and so does a crash, without taking the phone down.
- `FW89_APP(name, version, def)`: a UI app; `def` is its `struct fw89_app_definition`. While it runs
  it is an app like the built-in ones; installed, it is in the Apps menu with the icon `def` names
  (one of `fw89/icons.h`).
- `FW89_OPENS_FILES_WITH_EXTENSION("md");` declares a file type for a UI app. Repeat on separate lines
  for more extensions, or pass `--extension md` to the module builder. Omit the dot. Use
  1–31 ASCII letters, digits, underscores, plus signs or hyphens, starting with a letter or digit.
  Files and `fw89_file_open_in_app` match the final extension ignoring case and pass the full path to
  `.open`. The first ready matching app in module name order wins, including hidden apps.
  Built-in viewers handle unmatched files. `fw89_file_get_kind` keeps its built-in classification.
  Program formats and paths in `/app/bin` stay reserved. Files handles theme and icon pack
  installation separately.
- `FW89_HIDDEN_IN_MENU`: a UI app that only makes sense when another app or a file opens it. The Apps menu
  leaves it out; Settings → Apps lists it.
- `FW89_LIBRARY(name, version)` with `FW89_EXPORT(function)` for each function or variable it
  offers. Other modules import those by name from the library (`fw89pkg.py elf --lib lib.so`).
- `FW89_REQUIRES(provider, version)`: the oldest version of a library, or of the SDK
  (`"core"`), the module works with. A library it imports from is required in any version
  otherwise.
- `FW89_STACK_SIZE(bytes)`: a console program's stack, 4 KiB to 1 MiB.

Sources without a manifest (a port of a POSIX tool) get one from options instead:
`fw89pkg.py elf --name grep --version 3.11 --kind console [--stack N] [--requires P>=V]`.

A program or an app is an `.elf` file, a library an `.so`. Names are 1 to 31 of `a-z 0-9 . _ -`; versions are `N`, `N.N` or `N.N.N`.

## Idle widgets

An installed UI app can offer up to eight widgets (SDK 1.4). Declare each in a module
with `fw89/package.h`. Put the SDK minimum in the project and require core 1.4.
For example, a mail app can add these declarations alongside its `FW89_APP`.

```c
FW89_WIDGET("count", "small", "Unread mail");
FW89_WIDGET("latest", "large", "Latest mail");
```

An ID is 1–15 lowercase ASCII letters, digits, underscores or hyphens. Keep it stable
across updates. The label in the picker is 1–47 UTF-8 bytes. A small widget uses one row,
a large one two. Use `"both"` to let the user choose the size of a single widget.

From a UI callback, publish new values when the data changes.

```c
fw89_app_widget_set(app, "count", "Mail: 3", NULL);
fw89_app_widget_set(app, "latest", "Pat", "Meet at noon?");
```

The firmware copies one line from each string, up to 63 and 127 bytes respectively.
Only the first line appears at the small size. Pass NULL for the first line to clear
both. The function returns zero on success or a negative errno, including `-ENOENT`
for an undeclared widget. A locked keypad hides published values. They stay in RAM
until cleared or the app closes. Publish again on startup.

Installation makes a widget available before the first launch. The idle screen
shows its label until the app publishes. It never starts the app to obtain data.
Running a package temporarily does not register widgets. Removal hides its widgets
in both Settings and the idle screen. The catalogue holds 32 entries including the
phone's widgets. See [Idle screen](../doc/ui/README.md#boot-and-idle) for the controls.

## What a module may call

The SDK's functions (sdk/README.md) and the C library and POSIX names of `sdk/exports-libc.txt`,
which is short on purpose: every name there is in every image. A module may link its own copy of
anything else (static archives are fine), and a library package can share larger code between
modules. `fw89pkg.py info` shows what a module imports, from whom.

Run UI calls on the UI thread. Use `fw89_work_start` for bounded background jobs.
The worker wakes the UI for completion. Use a foreground timer
(`fw89_timer_start_foreground`) for periodic display updates. The period starts over
when the app returns to the front. Ordinary repeating timers keep running while hidden.

For progress from a private worker, call `fw89_app_listen` on the UI thread and give
the worker the returned positive ID. Publish the latest state under a lock, release the
lock and call `fw89_app_post(id)`. Several posts can result in one callback, so read
all pending changes there. The callback also runs while hidden. Stop the listener with
`fw89_timer_stop` before releasing its context. A late post is harmless. Keep private
worker data and code alive until the worker has exited.

A console program uses POSIX and the C library from its own task. See the
[callback and lifetime rules](README.md#rules).

**App files** live in the app's own folder, `/data/fw89var/apps/<app's ID>`. FW89 works out which app
is calling, on any thread, and makes the folders:

```c
char path[128];
if (!fw89_app_get_path("saves/slot1", path, sizeof(path)))
	fw89_file_replace(path, &save, sizeof(save));
```

That folder is always in the phone's memory, so settings and saves are there with the memory card in or
out. For caches, recordings and other large files use `fw89_app_get_large_path` (SDK 1.2): it gives
`/card/fw89var/apps/<app's ID>` while a card is in the phone, else the folder in the phone. What was begun
in the phone without a card goes on there, by the first part of the name, and what is on the
card is out of reach without it. Keep nothing there that the user would miss.

A name that ends in `/` is a folder (`"cache/"`), and `""` is the app's folder itself. A library
gets the folder of its package. Files that an app built with SDK 1.0 kept as `<ID>.<name>` move into
the folder as `<name>` when the app first asks for a path. Small files that SDK 1.1 put on a card move
to the phone when the app asks for them. Uninstalling an app keeps its folders.

Save with `fw89_file_replace`. For streaming writes,
begin a file update, write chunks and call commit or cancel exactly once. Commit consumes
the handle even if publication fails. Use `fw89_file_open_read` or `fw89_file_read_all`
so an interrupted replacement can recover. Keep the suffixes `.~fw` and `.~fw.tmp`
free. Validate your own record size, format and version after reading.

## Streaming sound

See `fw89/audio.h` for PCM playback and tones. Use a single writer
per stream. Call `fw89_audio_stream_open(rate, channels, &stream)` with a sample rate in Hz
and one or two channels. Feed signed 16-bit samples to `fw89_audio_stream_write` in frames.
A stereo frame is a left and right pair. Advance by the returned frame count,
retry later on zero, and close the stream on an error. `fw89_audio_stream_writable_frames` estimates
the next write capacity. `fw89_audio_stream_queued_frames` counts unread frames once playback starts.
It excludes audio already read by the decoder, so it cannot tell you when the
last sample reaches the speaker. Starting playback replaces the current track.
If another track interrupts the stream, a write returns `-EPIPE`. Close the
handle even after a failed write. Each close consumes the handle, including
when it returns an error.

After a successful open, call `fw89_audio_stream_finish(stream)` to drain the remaining
frames or `fw89_audio_stream_close(stream)` to discard them. Write and close can
wait for the audio service to start a track, so use a worker for continuous playback.
For a single tone, `fw89_audio_play_tone(hz, ms, level)` queues it without waiting.

## Publishing generated code

Use `fw89_instruction_cache_sync(address, bytes)` in `fw89/runtime.h`.
The caller supplies executable storage.
On systems with coherent instruction caches the call may do nothing.
After writing instructions into memory owned by the app, synchronize the modified
range before calling it or sharing the entry point. Coordinate with other threads
so none execute code that is being changed.

## Recording sound

The microphone is `fw89/audio.h`'s capture ([../doc/audiod.md](../doc/audiod.md)): mono
16-bit PCM at 16 kHz (`FW89_MICROPHONE_RATE_16K`) or 8 kHz in 20 ms blocks, each with the `CLOCK_MONOTONIC` time the phone saw it, so a
recorder can line the sound up with pictures or notice a lost block (a jump in the times). Capturing
has the audio path to itself: it stops playback, playback and beeps are refused (-EBUSY) until it
stops, and a call ends it (`read` returns -EINTR). The capture calls are the exception to the
UI-thread rule above: `read` blocks, so a UI app reads on a thread of its own, and start and stop
may come from that thread too.

```c
fw89_microphone *mic;
int16_t pcm[FW89_MICROPHONE_BLOCK_MAX_SAMPLES];
uint64_t t_us;
if (fw89_microphone_start(FW89_MICROPHONE_RATE_16K, 2000, &mic) == 0) { /* 2 s of buffer */
	long n;
	while ((n = fw89_microphone_read(mic, 500, &t_us, pcm, FW89_MICROPHONE_BLOCK_MAX_SAMPLES)) >= 0)
		if (n > 0)
			consume(pcm, (size_t)n, t_us); /* n samples ending at t_us */
	/* n: -EPIPE once stopped, -EINTR when a call took the microphone, -ESHUTDOWN at a switch-off:
	   the phone waits a moment for the file, until stop */
	fw89_microphone_stop(mic); /* always, after a successful start */
}
```

A start fails with -EBUSY in a call or while another capture runs, -ENOTSUP for another rate or
on a phone without the microphone path (the S66), and -ENOSYS without the audio service (host
tests). `fw89_microphone_lost_blocks(mic)` counts the blocks lost because the reader fell more than
its buffer behind.

## Packages

```sh
tools/sdk/fw89pkg.py pkg -o shout.pkg89 --name shout --version 1.0 \
	--title Shout --res motd.txt=motd.txt textutil.so shout.elf
```

The packager writes a standard ZIP. The first two entries are stored uncompressed
so a phone can check the index before writing any app data.

| Entry | Contents |
| --- | --- |
| `manifest` | UTF-8 lines beginning with `fw89-package=2`, then package identity, SDK limits, `bin=` and `res=` entries and a `length=` for each payload in order |
| `checksums` | Concatenated 32-byte SHA-256 digests of uncompressed 32 KiB blocks, restarting at each file and including any final short block |
| `modules/NAME.bin` | DEFLATE-compressed ARM code with imports, exports and relocation information |
| `share/FILE` | DEFLATE-compressed resources, each with a flat name of at most 89 UTF-8 bytes |

Keep ELF and shared objects as build inputs. The native linker tool builds on
first use. Package members use a canonical physical source address. The phone
resolves imports and relocates to the final address during installation. Code
executes directly from flash. Running from RAM uses the same module format.

A package holds up to eight modules and 32 resources. Libraries precede their users.
The ZIP and each uncompressed member are limited to 8 MiB each. The checksum
table holds at most 512 block digests (16 KiB).
Installed files appear under `/app/share/<package>/`. Standalone programs and
libraries remain available as `/app/bin/<name>.elf` and `/app/lib/<name>.so`.
Copying `/app/packages/<package>.pkg89` exports an ordinary stored ZIP with
binary modules and ZIP CRCs. In Files, opening a `.zip` still browses it.
Choose **Install** on a ZIP containing a v2 package to install it from disk.
The disk reader uses the central directory, accepts a compressed manifest
in any position and checks CRCs before writing. The streaming table is optional
on disk. Use `fw89pkg.py check` for the stricter Store format.

**Several packages in one file.** `fw89pkg.py collect -o all.pkg89 --name all --version 1.0 FILE...`
puts packages and lone modules into one `.pkg89`, at most 8 MiB. Installing it installs each as its
own package, which updates and uninstalls by itself.

**Friendly names.** A name is an id (`a-z 0-9 . _ -`); the phone's lists can show a title
instead: `FW89_TITLE("Counter")` in the sources (`fw89/package.h`), or `--title TEXT` on
`fw89pkg.py elf`. Titles are English and shown as they are in every UI language; the store can show translated
listings separately. Settings → Apps, the Apps menu, Files' install and uninstall questions and its
Info show the title, else the id; the terminal, the logs and `/app` keep the ids. A title is one
line of 1–95 bytes of UTF-8. A package takes its title from the first program or app in package
order. A library-only package uses the library named after the package, or the first library
if none matches. `pkg --title` sets the title on that module and in the package manifest.
Without `--title`, `pkg` copies the module's title. A module or package without a title shows
its id.

## App store metadata

Both `fw89pkg.py pkg` and `collect` write optional listing fields directly into the
format 2 package manifest. For example, in Bash:

```sh
tools/sdk/fw89pkg.py pkg -o shout.pkg89 --name shout --version 1.0 \
  --description $'Read text aloud.\n\nWorks offline.' --icon 62 \
  --platforms sgold2-240x320,sgold2-132x176 shout.elf
```

Each description line gets its own record, including blank lines:

```ini
description=Read text aloud.
description=
description=Works offline.
icon=62
platforms=sgold2-240x320,sgold2-132x176
```

The store joins the records with newlines. The entire UTF-8 manifest must fit in 8192
bytes. Use `fw89pkg.py info` to inspect the result. A collection has its own listing.
Omit `--icon` to use the module icon, or give an ID from 0 to 99. Omit `--platforms`
to allow all firmware images unless a module specifies platforms.

Use `--platforms sgold` for the shared SGOLD firmware. To restrict a listing to specific
panels, add `--screens` with the supported widths and heights in pixels. For example,
`--platforms sgold --screens 132x176,128x160` excludes the 130×130 panels. Omit
`--screens` for an app that adapts to every display. The store uses the active panel
size, which can differ from the original phone specification. These fields describe
store compatibility and do not block manual installation.

For existing build scripts, `--catalog listing.json` supplies defaults for the same fields
(`description`, `icon`, arrays of `platforms` and `screens`, `sdk_min`, `sdk_max`). Explicit flags win.
A null SDK limit leaves that bound unspecified, so module requirements still apply. The JSON input stays
on the build machine. Older packages with a separate `catalog.json` still work.

## SDK versions in the App store

The [App store](../doc/market.md) keeps several versions of an app and offers a phone the newest one
that runs on its SDK:

- The oldest SDK is the one the modules name with `FW89_REQUIRES("core", "1.0")`, or the one they
  were built with if they name none. Name it when the app also runs on older firmware.
- `fw89pkg.py pkg --sdk-max 1.0` limits a version that a newer SDK breaks (`sdk-max=1.0` in the
  package's `manifest`). `--sdk-min` replaces the modules' oldest SDK.

The v2 packager copies explicit bounds into the modules. The phone checks them
for file installation and RAM execution, alongside `FW89_REQUIRES` and actual
symbol and structure checks. An explicit minimum cannot lower a required core
version. Rebuild unpublished v1 packages. The same compressed packages
serve the catalog and [system updates](../doc/system-updates.md).

## Installing

**Running.** On the phone, opening an `.elf` runs it, wherever it is. In Files a UI app opens and a
console program runs in the terminal. In the terminal a path (`/data/x.elf`, `x.elf`, `./x.elf`)
runs it, and an installed program or app runs by its bare name, with or without `.elf`.

**Installing is asked for.** Files offers **Install** in the options of an `.elf`, `.so` or `.pkg89`
outside `/app`. Opening a `.pkg89` asks whether to run it without installing or to install it, except one in `/app/packages`, which shows
its details. The terminal has `install FILE`, `uninstall NAME` and `packages`. For the emulator,
`tools/fw89.py flash --package FILE` puts packages into the flash it makes, as the phone would
install them.

**Where it shows.** A package is one entry, with all its modules and files, in Files' Apps drive and in
Settings → Apps, whose information lists the parts; UI apps are in Apps (key 7 in the main menu). The parts
are files under `/app`: programs in `bin`, libraries in `lib`, files in `share`.
Every installed package, a lone `.elf` too, is also `/app/packages/<name>.pkg89`: copied to the
phone, the card or over the cable (the OBEX folder Apps), it installs again on this phone or
another.

**Uninstalling.** Settings → Apps and the options in Files' Apps drive uninstall a package whole. In the
terminal, `uninstall NAME` removes package
NAME if there is one, else module NAME (`NAME.pkg89`, `NAME.elf` and `NAME.so` say which). Uninstalling a
package removes its modules and files, but keeps a library another package still uses.

**What it closes.** Every install, update and uninstall first closes every installed app and program
that runs, since a write may move any module's code. If one doesn't close within 10 s, nothing
changes. The confirmation in Files and Settings → Apps says which ones it closes, and the terminal
prints what it closed. FW89's built-in apps are never closed, but what the firmware itself does with
an installed library is stopped too: music playing through the codecs package stops where it is
(Play resumes it), and a running MIDlet ends.

**What is refused.** The store refuses to remove a library others use, and a package that doesn't
fit. A module whose provider is missing installs and waits for it. One whose import the firmware no
longer has "needs a rebuild". After a firmware update the phone relinks modules whose bindings changed.

## Hot code

Installed packages run from flash; their hot code is copied to SDRAM when the module starts
(it stays in flash when memory is short) and runs there. How much that gains depends on the code, so
measure it. `FW89_HOT` marks a function hot, `FW89_COLD` keeps one in flash whatever the
measurements say. Without marks, the choice comes from a benchmark:

```sh
test/emu/java_bench.py --board el71 --profile 4000 --samples-out samples.txt
tools/sdk/fw89pkg.py hot --samples samples.txt --elf build/sgold2-240x320/fw89-sgold2-240x320.elf \
	--module mymodule.o --budget 16384 -o hot.txt
tools/sdk/fw89pkg.py elf --sdk $SDK --hot hot.txt -o mymodule.elf mymodule.o
```

`hot` maps each PC sample (a `count address` line; a function name works too) to its function
in the ELF the samples were taken against, and lists the hottest functions of the module up to
the budget, hottest first; `elf --hot` moves those into `.fw89.hot`. Functions a module marks
`FW89_COLD` are never chosen. A module run from RAM ignores the split.

## Versions

A module must include a single `sdk=major.minor` manifest entry for the running
firmware's major. Rebuild 0.x projects and all libraries they use. Changing the
version string by hand leaves incompatible imports and data layouts.

The SDK's version is `FW89_SDK_VERSION` (`fw89/version.h`, sdk/README.md "Versions"). Each public
structure carries one of its own, `FW89_STRUCT_V_<NAME>` right before it, raised on every change
to it; `fw89/abi.h` lists them all and every module's manifest records the ones it was built with.
When a module is linked on the phone, every SDK function it imports that passes a structure
(directly or through another structure) is checked against the firmware's version of it, and the
firmware may still accept older ones (`FW89_STRUCT_MIN_<NAME>`). `tools/sdk/gen_api_table.py`
keeps `fw89/abi.h` and the export table in step with the headers, and the build fails when a
public structure has no version.

Within a released major, keep function signatures stable and preserve old exports. Use a new name for changed behaviour.
