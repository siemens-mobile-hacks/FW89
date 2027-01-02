# Java on FW89 (J2ME)

How FW89 runs Java programs: the virtual machine and its host, FW89's MIDP classes, what they do for
games, their speed, and how to build and test them. The user's side is
[java-games.md](java-games.md).

- **phoneME Java** (package `j2me`) uses the CLDC HotSpot VM (CLDC 1.1) through its javacall port.
- **FW89's own MIDP 2.0**, written in Java, sits on top: LCDUI with the game package, record stores,
  media, files, M3G and the MIDlet launcher.
- A CLDC program's output goes to the screen while it runs (new output is announced at most every
  300 ms, `JAVA_OUTPUT_MS`) and to the console; the screen follows its end. A MIDlet draws on the
  phone's display and gets its keys. At most one frame's event waits for the UI, however fast a game
  draws, so that the keys keep their turn (`java_frame_announce()`). The UI takes the latest frame
  every 30 ms at most. Compact screens allow a 20 ms interval after a gap of at least 30 ms.
  [Java display](java-display.md) describes the hold while the frame goes to the panel.

Related documents: [java-display.md](java-display.md) (from a MIDlet's pixels to the panel),
[java-siemens-api.md](java-siemens-api.md), [java-vendor-api.md](java-vendor-api.md) (Nokia,
Samsung, Motorola and LG, and the key codes), [java-siemens-keys.md](java-siemens-keys.md),
[java-missing-classes.md](java-missing-classes.md) and [hw/stock-java.md](hw/stock-java.md) (the
stock's VM).

Unless a figure says otherwise it comes from the emulator. "Memory timing" is its memory cost model
(`PMB887X_MEMORY_TIMING=1`, `--timing memory`), the mode closest to a phone. Emulator figures
compare FW89 builds with each other; none is a phone's speed.

## Nano J2ME package

[Nano J2ME](https://github.com/lucinhu/nano_j2me) is a second VM with its own Apps entry.
It runs independently of `j2me.pkg89`. Installing it leaves Files, the Java library and their
JAR associations with phoneME. The normal image and kit builds do not download or install Nano.

Nano requires a core with SDK 1.2 or newer. Upgrade older firmware once before
installing this package. Later compatible cores can run the same package if they
retain its imports and accept its structure versions.

From the repository root, with the hardware kit environment loaded, build the SDK
and package. The manifest runs the Makefile to build the VM from the pinned sources and
licenses in `packages/nano/upstream.tar.gz`. The Makefile also places the notices beside
the package. Run `python3 tools/sdk/fw89pkg.py build packages/nano` for just the package
in the project directory.

```sh
python3 tools/fw89.py build --board el71
make -C packages/nano -j4
```

Copy `build/nano/nano.pkg89` to the phone or card and open it in Files to install it.
With an existing SDK, skip the firmware build and pass
`FW89_SDK=/absolute/path/to/image/sdk` to make. Nano uses only public package imports.
It streams sound with `fw89_audio_stream_*` and `fw89_audio_play_tone` and publishes generated ARM
code with `fw89_instruction_cache_sync`. The SDK handles the audio service connection.

In **Nano J2ME**, select **Choose JAR**, pick a file and press **Start**. From the terminal use
`nano /data/Java/game.jar` for a new launch or `open nano /data/Java/game.jar` when the
launcher is already running. A sibling with the same stem and a `.jad` suffix
supplies additional properties. Only launch trusted JARs. The package runs native code in the
firmware address space. It has no separate process sandbox.

- Centre cycles the device profile, Java heap (512 KiB to 4 MiB), frame cap, speed, MIDlet
  number and screen size. Native uses the panel size. Other sizes fit the panel with black
  borders. The default **Adaptive** setting lets a thread waiting in `serviceRepaints()`
  resume as soon as the frame is ready. Background work keeps its 30 FPS pacing. Games that
  use a repaint as a timer can run faster in this mode. Choose a fixed 15, 25, 30 or 60 FPS
  limit to control their speed. The launcher still refreshes the screen every 33 ms.
  Select **Font** to pick a TTF, then select it again to return to the bitmap faces.
- The joystick, softkeys, numbers, star and hash go to the game. Hold End to leave.
  Press Send for **Nano tools**. Save and load happen between frames. **Restore state**
  in the launcher starts from the same slot. Use the same heap and geometry when restoring.
- Each JAR gets the folder `<eight hex digits>/` in Nano's own (`fw89_app_get_path`), keyed by the
  FNV-1a 32-bit hash of its bytes. The debug log names the directory on the `nano: started` line.
  It holds the record stores and `cheats.txt` and is always in the phone's memory. Replacing
  the JAR with a different build changes this directory. Nano and phoneME keep separate saves.
- Large files are beside it, on the memory card while there is one (`fw89_app_get_large_path`): the
  files a game writes itself (FileConnection) in `files-<eight hex digits>/`, and the snapshot
  `state-<eight hex digits>`, which can be as large as the Java heap. What a game has in the phone
  already stays there, for the folder and the snapshot each; the other games don't follow it. Without
  its card a snapshot can't be restored. One saved meanwhile stays in the phone, and with the card
  back the card's comes first.
- Savegames in Nano's folder on a card move to the phone when their game starts. The newer of two
  stays, and an older one on the card is renamed to `<name>.old`. If one can't be moved, the game
  doesn't start and a dialog says why; on a full phone: "No room for the saved games. Free some
  space in the phone." A `files/` folder and a `state` among the savegames get the names above on their
  own drive and are never copied to the other.
- A snapshot is written as `state-….tmp` and is `state-….new` once it is whole, until it has the old
  one's place. The next start finishes what a power cut left.
- A record store too is written beside the old file, which the whole new one then
  replaces: a full drive or a power cut leaves the save before. The game gets a
  `RecordStoreException` for a change that couldn't be saved. Each change writes its whole store;
  closing an unchanged one writes nothing.
- An HTTP address may have up to 2047 bytes, another connection's name 255. `Connector.open()`
  refuses a longer one with `ConnectionNotFoundException`.
- **Cheats** enables the upstream `cheats.txt` format in that directory and adds debugging
  tools to Send. Search for a signed 32-bit integer, play, then narrow by value. Or record
  a baseline and compare changed, equal, increased or decreased values. Cycle through the
  first 1024 matches and write once or freeze a value. Hex codes take an arena offset,
  a colon and up to 16 bytes. Wrong values can corrupt the game. Interactive codes last for
  the session. **Clear codes** stops applying them.
- **Mobile data** enables TCP and HTTP/HTTPS for the session. Network charges may apply.
  **Bluetooth** allows discovery on an already enabled adapter. Both default to off.

### How Nano compares with phoneME

| Area | Nano 0.6.6 | FW89 phoneME |
|---|---|---|
| Execution | Threaded C interpreter with an ARM926 compiler for small integer loops | CLDC HotSpot, ARM compilation and FW89's Java service |
| Class library | Upstream C implementations of CLDC, MIDP, M3G, Mascot, M2G, vendor APIs and codecs | ROMized CLDC and FW89's Java MIDP with native methods |
| Launch | Separate picker, JAR argument and optional sibling JAD | Java library and Files, also standalone CLDC programs |
| Display | RGB565, full panel or scaled virtual handset, 33 ms UI refresh | Integrated Java frame path described below |
| State | RMS, files, VM snapshots and debug searches | FW89 record stores and file support |
| EL71 debug, HelloMIDlet | 240×320, 889504 bytes reported free with 1 MiB heap, weak-reference check fails | 240×320, about 5.6 million bytes reported free, weak-reference check passes |

The FW89 package patches build copies of the pinned Nano sources. It enables Nano's
loop decoder alongside threaded dispatch. The ARMv5TE compiler handles short loops with
integer arithmetic, comparisons, and selected primitive array loads and stores. It caches
up to 16 blocks per game, keyed by bytecode and frame layout. The cache holds no Java
references. Each entry checks array receivers again and each access checks its index.
Nested loops and internal branches can stay in ARM code when their targets have an
empty operand stack. These blocks check the thread budget at the loop header and at
each inner backward jump destination. If an index check fails, the interpreter retries
the current expression. Earlier writes remain visible and execute only once.

The loop compiler can inline simple integer arithmetic helpers and select between two
constant values or read-only integer getters. It checks the resolved virtual targets and
rejects receivers whose locals can change. These blocks run for one scheduling slice.
The next slice reads the fields again. ARM code can also read the length and UTF-16
characters of a string with direct storage. Each cache hit checks the resolved methods,
receiver and storage layout. Wrapped strings use the C decoder. An invalid index
returns to the interpreter to raise the Java exception.

The C loop decoder handles long, float and double arithmetic. It tracks two-slot
operands and clears unused upper slots for the garbage collector. Short loops with a
single initial comparison can use ARM register pairs for long addition, subtraction,
constant multiplication and right shifts. These blocks run for one scheduling slice
because they can embed constants from the current class or locals. Unsupported
operations fall back to the decoder or ordinary interpreter.

For repeated division by a fixed positive integer, Nano multiplies by a reciprocal
and corrects the quotient using the remainder. Both native and decoded
`Math.sqrt(double)` use the same integer calculation. A fixed-point estimate supplies
the initial digits and the exact remainder determines rounding.

The decoder can issue up to two resolved LCDUI drawing calls per loop body. It checks
the receiver on every call and publishes the original argument stack before entering
the native frame. Exceptions resume Java exception handling at the drawing call.

Opaque solid lines use the clipped endpoints and a single color conversion. Aligned,
disjoint ARGB sprites can be composited directly, including mirrored and rotated regions.
For untransformed sprites, groups of four pixels with binary alpha use conditional
stores. A translucent group switches the rest of the row to per-pixel blending.

Within one interpreter invocation, Nano remembers the last class used by `new` and the
field layout for a simple constructor. The constructor must call the built-in `Object()`
and assign arguments to at most three integer or reference fields. The receiver and
stack limits are checked on each invocation. A per-heap bitmap tracks nonempty small
free lists so the allocator can find the smallest eligible size class without scanning
each list.

The C loop decoder can combine one allocation, a simple constructor and a local store
when the class is initialized and the constructor is resolved. It evaluates only
arguments that cannot throw or change Java state. If allocation would require garbage
collection, execution resumes at the original `new` instruction. This keeps collection
and out-of-memory exceptions on the normal interpreter path.

Nano caches the two `StringBuffer` fields per VM and clears them on snapshot restore.
`toString()` copies UTF-16 characters directly into a new string while the buffer
keeps its backing array live.

On the EL71 debug emulator, `test/java/bench.jar` reported these times in milliseconds.
The last two columns show medians of three paired runs, two with Nano preinstalled
and one with Nano installed from the terminal. The prior build and the 30 FPS control
each ran once. The control uses the current VM with a fixed frame rate. The frame
test measures 50 synchronous repaints. The total
excludes the three byte encoding tests. The emulated clock advances in 10 ms steps, so
short tests such as Calls give only a rough indication of speed.

| Test | Prior Nano Adaptive | Nano at 30 FPS | Nano Adaptive | phoneME |
|---|---:|---:|---:|---:|
| Sieve | 90 | 90 | 90 | 110 |
| Calls | 10 | 10 | 10 | 50 |
| Objects | 70 | 70 | 70 | 40 |
| Arrays | 50 | 50 | 50 | 60 |
| Longs | 60 | 10 | 10 | 20 |
| Floats | 120 | 30 | 30 | 50 |
| Strings | 110 | 100 | 90 | 70 |
| Lines | 40 | 30 | 30 | 40 |
| Image alpha | 80 | 60 | 50 | 50 |
| Image blend | 50 | 50 | 50 | 40 |
| Region | 50 | 40 | 50 | 40 |
| Frames | 270 | 1610 | 270 | 300 |
| Total including other tests | 1280 | 2390 | 1050 | 1100 |

Both VMs passed the PNG check. The final scene checksums differed (Nano
`7d54ffdd`, phoneME `440da0d0`). These emulated phone-clock times cannot predict hardware
performance for individual games.

The heap figures are from different heap settings and do not measure total RAM cost.
The weak-reference fixture requests collection immediately after returning from a helper.
Nano conservatively scans unused operand slots as well as live ones. This test does not
establish how long the referent survives.

The port uses software rendering and monochrome CJK glyphs. HTTP uses HTTP/1.0 with up to
1 MiB per response and rejects transfer encodings.
The package API lacks the UDP operations used by Nano and generic Bluetooth data channels.
Bluetooth discovery does not expose service lookup or multiplayer connections. The sensor
adapter reports battery voltage when available. There is no touch input or hardware graphics
backend. JARs above 8 MiB are rejected and smaller games can still exceed available memory.

Run the opt-in emulator test with `CHECK_BOARDS=el71 CHECK_TESTS=nano scripts/check.sh emu`.
The standalone command after building is `.venv/bin/python packages/nano/test.py --bench`.
The test uses `javac` to build LoopCheck for Nano. It exercises integer overflow,
branch exits, array guards, virtual calls with changing receivers, constructor stores,
UTF-16 reads, wide arithmetic, floating-point results and decimal conversion. It also runs the
same unmodified benchmark JAR on both VMs. Screenshots and the serial log go to
`build/check/nano/`.

## Licence

- The VM's source is `third_party/phoneme`: [magicus/phoneME](https://github.com/magicus/phoneME), a
  git conversion of Sun's java.net repository, commit `5a13f65`
  ([PROVENANCE](../third_party/j2me/PROVENANCE)).
- **It is GPL-2.0-only.** `legal/license.txt` is GPLv2 with no "or any later version" and no
  Classpath exception. Sun's "Assembly Exception" covers only Sun's own binary modules.
- An image with the VM is therefore a GPL-2.0 work as a whole ([D61](decisions.md)).
  The build writes the VM's notices to `build/<image>/notices/j2me.txt`. FW89's own code stays MIT.

## What is in the tree

| Piece | Where |
|---|---|
| phoneME: CLDC VM and class library, PCSL, preverifier | `third_party/phoneme` (submodule), patches in `third_party/j2me/patches`, each described in [PROVENANCE](../third_party/j2me/PROVENANCE) |
| FW89's build of it | `tools/java/build_phoneme.py`: cross-builds against NuttX's headers, ROMizes the class library |
| FW89's classes in the VM's ROM | `services/java/cldc` (`java.security`'s digests) and the network and certificate interfaces that `ROM_INTERFACES` in the build script names |
| FW89's MIDP 2.0 and the other APIs | `services/java/midp/src`, built by `tools/java/build_midp.py` into `midp20.jar`, a 355 KiB file of the `j2me` package |
| M3G (JSR-184) | the classes in `javax/microedition/m3g`, the renderer in `services/java/src/m3g.c` and `m3g_kni.c` |
| The VM's host | `services/java/src`: `javad.c` (the daemon on the bus), `vm.c` (the `JVMSPI_*` contract and the slave-mode loop), `vm_library.c` (opens the VM's package), `javacall.c`, `midp.c` (the MIDP natives), `gfx.c` and `gfx_kni.c` (drawing), `frame.c` |
| The SDK | `fw89/java.h`: run, stop, status, output, key, frame, shown, a suite's options; `FW89_EV_JAVA`. In host builds the calls fail with `-ENOENT` |
| The app | `apps/j2me` ("phoneME Java") displays a CLDC program's output or a MIDlet's screen |
| Tests | `test/java` (jars from `tools/java/build_midlets.py`), `test/host/java`, `test/emu/java_*.py` ("Tests" below) |

**Where the VM lives.** On images with an apps area the VM is the `javavm` library of the j2me
package ([apps-store.md](apps-store.md)). javad stays in the image and opens the
library for each run, so the store can write while nothing runs. A RAM boot has no Java until
`j2me.pkg89` is run from the card ([apps-store.md](apps-store.md#without-installing)). The
code named in `services/java/javavm.hot` is copied to SDRAM while the library is open. Without the
package a run fails with `-ENOPKG` and javad logs `no Java VM`.

## How a program runs

- **One program at a time.** `vm_run()` is one run, from the class path to the clean-up. javad calls
  it from its run thread, and it starts the VM on a thread of its own and joins it. The next run
  starts from a fresh VM.
- **A CLDC program** runs its main class. **A MIDlet suite** runs `fw89.midp.Midp`, which reads the
  manifest and the `.jad`, picks the key set and the canvas's place, creates the class of
  `MIDlet-1`, calls `startApp()` and runs the display's event loop.
- **The class path** of a MIDlet is `/app/share/j2me/midp20.jar` (`/rom/midp20.jar` in a RAM boot), read in place from the flash, and the
  jar after it: as MIDP 2.0 asks, a suite can't replace the platform's classes. Some games bring
  copies of a vendor's API whose methods do nothing; FW89's are used instead. The exception is a
  class under a vendor's name whose superclass only the jar has (FotoQuest Fishing's and Blade's
  `FullCanvas`): FW89's can't stand in for it, since the game uses what it inherits, so the jar's is
  taken. `keyscan.c` finds these before the run, and patch 0027 asks for them. A CLDC program gets
  the jar alone.
- **MIDP resources.** Each class and each Ark Pixel font in `midp20.jar` uses DEFLATE. The VM
  reads one entry at a time. Each FNV2 font records the glyph pool length in its header so
  `BitmapFont` can read the metrics and bitmap rows directly into their final arrays, even if
  the stream reports just one byte available.
- **FW89's natives** are for the classes of `midp20.jar`; a CLDC program that declares them gets an
  `UnsatisfiedLinkError`. Each checks its arrays' types and lengths itself (`services/java/src/array.h`)
  and takes only descriptors it opened.
- **Files:** a MIDlet can read, change and delete all of the user's own files on the phone and the card,
  without a question. FW89's own files, other suites' record stores and everything outside the two
  drives are closed to it ([java-siemens-api.md](java-siemens-api.md#files-the-stock-roots-on-fw89)).
- **Class files** of version 45.3 to 48 load. A newer javac's output must be rewritten before it is
  preverified, as `build_midlets.py` does.
- **The VM's own packages come from its ROM only:** `java.*`, `com.sun.cldc.*` and
  `javax.microedition.io` can't come from a jar. `build_midp.py` leaves those sources out of
  `midp20.jar` and refuses a class that is in neither place. Protocols are found through the VM's
  fallback package `fw89` (`fw89.j2me.file.Protocol` for `file:`).
- **Encodings:** ISO 8859-1 is phoneME's; patch 0011 adds UTF-8 (`"UTF-8"` and `"UTF8"`) to the
  converters for strings, readers and writers. `System.out` and `System.err` write UTF-8
  (patch 0028).

### Threads and priorities

The VM's thread has SCHED_FIFO priority 50, below the UI's and the system's 100. NuttX has no time
slicing: at the priority of the rest, a MIDlet that never waits starves powerd, whose watchdog
switches the phone off after ten seconds. The VM's tick thread is one above the VM
(`JAVA_TICK_PRIORITY`, 51). Without that a computing Java thread would never see a tick, and so
never a stop. A thread made without attributes inherits its creator's priority, so this one must be
set.

Java's threads are green threads on the VM's one NuttX thread. `JVMSPI_CheckEvents()` walks a
snapshot of the blocked threads and reads the list again with `SNI_GetBlockedThreads()` after its
wait: unblocking a thread twice corrupts the VM's list.

### The event loop

- One pass runs the serial calls that were queued before it, each after the repaints asked for
  before it, and reads keys and the exit between passes. A game or benchmark whose frame is
  `repaint()` and then `callSerially()` of itself gets a paint for every call (`serial.jar`).
- An exception in a callback (paint, key, command, serial call) ends that event, not the run, as on
  the stock VMs. The first three are printed with their traces.
- A foreground MIDlet may poll `isShown()` on the event thread inside `startApp()`. Age of
  Empires 2 waits here before it will return. That thread sees its pending screen if there is no
  previous one to hide. Other threads still wait for the event loop to deliver the change.
- A thread that `showNotify()` starts gets up to 0.5 s to ask for its first repaint before the first
  paint: NY Nights makes its back buffer there.
- A MIDlet that called `notifyDestroyed()` gets no `destroyApp()`: Brick Challenge runs its own
  first.
- `serviceRepaints()` waits up to 500 ms for the paint. After that it returns, and the repaint stays
  for the event loop.
- A callback can show a canvas and paint it before it returns (a loading bar in `startApp()`):
  `serviceRepaints()` on the event loop's thread first calls `hideNotify()`, `showNotify()` and
  `sizeChanged()`, then paints. On another thread it leaves a canvas that isn't shown yet to the event
  loop. `flushGraphics()` reaches the screen from `setCurrent()` on.
- `Display.setCurrent(null)` keeps the screen. A null command is ignored.

### Forms, lists, alerts and text boxes

- **A form's Up and Down** move the mark inside a `ChoiceGroup` (a blue row), then to the next item
  or by a line of the form. Fire chooses the marked choice or ticks and unticks it. A `CustomItem`
  gets `traverse()` when the focus comes to it (`NONE` when no key moved it) and `traverseOut()` when
  it leaves.
- **An alert** follows MIDP 2.0. Its timeout and the keys give its one command, `DISMISS_COMMAND`
  when it has none, to the listener, which must then set the next screen. Without a listener the
  next screen comes by itself. With two commands or more, or a message longer than the screen (Up and
  Down scroll it), the timeout doesn't count. More lenient than MIDP: every negative timeout is
  `FOREVER`, and 0 is allowed.
- **A text box** moves its caret by lines with Up and Down. `UNEDITABLE` text starts at its first line
  and scrolls. A password shows stars, but for the letter being chosen. Its keys are the phone's
  editor's as far as they fit:
  - `#` goes from small letters to one capital, to digits and back; right after a capital letter, to
    capitals and back. The line above the soft keys says which ("Abc", "ABC", "123"), for a password
    too.
  - `*` gives a sign; each further press the next one of those that the line shows then.
  - A held digit gives itself, a held `0` at the start of a phone number `+`.
  - The letters are Russian while that is the phone's input language (`fw89.input`), but for
    addresses and passwords.
  - Clear, the right soft key, deletes the letter before the caret while there is one and the MIDlet
    has a box of its own up. Its command that leaves is in the left soft key's menu meanwhile.
- **A form's text field** is a framed line with the end of its text. It is edited in a text box of
  its own: OK (left) returns to the form, Clear (right) deletes the letter before the caret.
- **The library's own soft keys** ("Menu", "OK", "Clear") follow the phone's language.
- **A ticker** wider than the screen runs, four steps a second.
- **Timeouts, tickers and the players' time** don't follow the clock the user sets
  (`Native.monotonicMs()`). `System.currentTimeMillis()` does.
- The left soft key opens the menu of all commands when there are two or more, the right one runs the
  command that leaves; in the menu the right one closes it. A canvas without commands gets the soft
  keys' presses, repeats and releases. A soft key whose hold is set in Settings → Keyboard → Keys
  ([ui/README.md](ui/README.md#keys)) gives it a short press when it is let go, and nothing when held.

### platformRequest

`MIDlet.platformRequest` (and Siemens' static one) opens two kinds of address, each after a question
to the user, while the MIDlet goes on:

- `http:` and `https:` in Agave, when it is installed.
- `tel:` in the dialler, with the number typed but not called. Separators and parameters (`;ext=`)
  are left out.

It returns `false`, since the MIDlet needn't end first; one that ends at once is asked about all the
same. Anything else, a web address without the browser included, throws `ConnectionNotFoundException`.
Nothing tells the MIDlet what the user answered. `java_link_set()` (`runpath.c`) checks the address and
keeps the last one until the app `apps/j2me` takes it.

### Stopping a program

A stop (`JAVA_REQ_STOP`: the switcher's close, Stop in Java, `fw89 java stop`) goes in steps on
javad's clock, while javad keeps answering other requests ([D72](decisions.md)):

1. A MIDlet gets the exit event and its `destroyApp()`, for `JAVA_MIDLET_STOP_MS` (1 s).
2. The VM is stopped at its next time slice, within `JAVA_VM_STOP_MS` (2 s). A CLDC program starts
   here. The interpreter returns to the slice loop at a branch once the tick has come.
3. A run still going is **stuck**: only native code that doesn't return can do that. The stop is
   answered `-ETIMEDOUT`, the status is `FW89_JAVA_STUCK`, and every run is refused with `-EBUSY`
   until it ends or the phone restarts. Java says "The last program did not stop…".

`JVM_Stop()` is meant for native code inside a time slice, where it switches back to the C frame the
slice saved. FW89 calls it between slices, so `stop_vm()` (`vm.c`) first clears the saved stack
pointer (`_primordial_sp`); otherwise the VM returns to a frame that is gone and the phone stops. A
stopped run reports "failed -4" (`-EINTR`). Files a MIDlet left open, its vibration and its sound
end with the run.

Java shows a MIDlet's screen only for a run it started, and starts the next one only after the last
has ended. The last frame of a run that ended by itself stays until a key goes back to the list, or
until something else comes in front: the frame buffer goes then, and the screen says that the program
has ended.

### Errors of the VM

- **A fatal VM error ends the run, not the phone.** phoneME's `BREAKPOINT` calls `jvm_fw89_fatal()`
  (patch 0007), which ends the VM's thread. The run is "failed -5", its output ends with
  `VM fatal error: …`, and `JVM_CleanUp()` runs on another thread under the same guard. The VM's
  library then stays loaded until the phone restarts.
- **A data abort still stops the phone:** NuttX panics on every one, so a wrong pointer in the VM or
  the interpreter isn't caught. The VM's own asserts are off in the build.
- **An exhausted Java heap** throws `OutOfMemoryError` in the thread that asked, the last one too: a
  program may catch it. Uncaught in the last thread it ends the run with 1. The host never asks the
  VM to retry: it has freed nothing, and a retry collects the same live objects for ever and never
  sees a stop.
- **A method in no class of the jar** throws `NoSuchMethodError` (patch 0006).

### Minimized

By default a minimized run (END, or another app chosen in the switcher) continues without drawing
on screen. In Apps, the suite's **When minimized** option can instead pause it immediately or
after five seconds. The choice applies on the next launch. The console command is
`fw89 j2me background NAME run|delay|pause`. The pause waits until the MIDlet has heard of it: its
`hideNotify()` has returned, or has taken two seconds. A paused VM waits between time slices with
its tick thread parked, and the music the MIDlet plays is paused with it. Returning to the app
resumes the threads and that music; a game that stopped its music in `hideNotify()` starts it
itself. A stop or exit request wakes the VM even while it is minimized.
Java's pause and resume call `fw89_java_shown()`, and javad drops its 52 MHz idle floor while the run
is hidden ([sleep.md](sleep.md)). A call screen or the open switcher in front of Java doesn't count as
minimized.

**The MIDlet is told when something covers it**, so that a game can pause: its canvas gets
`hideNotify()`, and `showNotify()` and a whole repaint when it is seen again. Minimized, a call, the
switcher, a menu or dialog of the phone and an alarm count; a toast and the volume bar don't. The app
manager decides it at each tick (`java_front()`) and sends `JAVA_REQ_FRONT`. javad joins it with
`JAVA_REQ_SHOWN` (minimized or not) into one event each time the answer changes, and `Display.front()`
does the rest. While it is covered `isShown()` is false, `paint()` isn't called, a held key counts as
released, and a screen set meanwhile is shown on return. Its threads, timers and `callSerially()`
continue until the VM parks. The phone does not call `pauseApp()`.

## What does not run, and why

- **Networking** (HTTP, sockets): the classes are in the ROM, so suites that name them load, but
  opening `http:` throws `ConnectionNotFoundException` and `socket:` an `IOException` from
  `socket_stubs.c`. phoneME's network stack isn't built.
- **Sounds other than MIDI, tone sequences and single tones:** WAV, MP3, AMR and MMF players are
  silent ("Sound").
- **SMS, calls, Bluetooth, PIM lists, push:** the classes are there, without a provider
  ([java-siemens-api.md](java-siemens-api.md)).
- **MascotCapsule 3D** and Motorola's iDEN and file APIs are absent. Motorola's `FileConnection` has
  JSR-75's name with other return types, so both can't exist.
- **GIF and BMP** in `Image.createImage`: PNG and JPEG only.
- **Suites that CLDC itself refuses:** jars that were never preverified ("Inconsistent or missing
  stackmap"), a MIDlet class that isn't public (`IllegalAccessException`), jars without `MIDlet-1`
  in the manifest or the `.jad`.

[java-missing-classes.md](java-missing-classes.md) lists the stock's classes that FW89 lacks.

## The Java heap

A CLDC program gets 1 MiB. A MIDlet suite gets the largest whole number of MiB from 6 down that
fits, since FW89's images are `int[]` in the Java heap (a 240x320 one is 300 KiB). The VM's thread
has a 320 KiB native stack.

### MIDlet heap after video playback

The choice (`java_heap_capacity()`, `vm_heap.h`) runs on the VM's thread, after its stack and the
MIDlet's frame are allocated. For each size it probes one block with 16 KiB more, for phoneME's 8
KiB marking stack, alignment and start-up. While holding it, it checks that

- the free memory anywhere is at least the native reserve, 1.5 MiB, of which the thread's stack and
  those 16 KiB count as paid;
- another block can hold the mark bitmap and slice table (1/16 of the size).

The reserve needn't be next to the heap, so one block that another service allocated during a run
doesn't shrink the next MIDlet's heap. It protects the other services: with memory exhausted and
telephony on, an unchecked allocation in the GPRS stack stopped the phone.

If 3 MiB doesn't fit, 2 MiB and then 1.5 MiB are tried under the same rules; larger games can exhaust it. If that
fails too, the run ends with `-ENOMEM` and "Not enough memory to start Java. Close other apps." This
happens after something else has split the free memory: in a RAM boot, which shares SDRAM with the
firmware, playing a video did. The probe is an estimate: another thread can allocate between it and
PCSL's real allocation. `fw89 free` prints the size a MIDlet would get now.

The log says what was chosen, `javad: MIDlet heap N bytes, native free F largest L`, and at the end
`javad: native free low N`: the least native memory seen, sampled every 250 ms and whenever javad
holds a large buffer of the run's.

### MIDlet heap on the S66

On SGOLD phones with 8 MiB of SDRAM, a RAM boot takes 3.3 MiB of it. There the native reserve
is 1 MiB. The smallest heap, on every phone, comes from the stock S66, whose VM has a 1500 KiB heap:
its `HeapCapacity` variable (0xA8725668, named in the VM's option table) holds 0x177000 after boot
(read in the emulator).

The RAM boot has no Java app: `j2me.pkg89` opened from Files loads, but the 2.0 MiB it leaves free are
less than the smallest heap and the reserve, so a MIDlet doesn't start.

Measured on an emulated S66, about a minute of keys per game: the flash image chose 3 MiB, with
1.18 MB of native memory left beside it. The most a run used of that was
180 KB (Rayman Raving Rabbits), 18 % of the reserve; the peak is the PNG decoder's buffer. The
memory card and the other SGOLD phones weren't measured.

With native memory nearly gone (`fw89 heap leave KIB`), games go on: a MIDI sound is refused
(`javad: MIDI refused (-12)`) and a PNG the native decoder can't take is decoded in Java.

## System properties

`JVMSPI_GetSystemProperty()` (`vm.c`) answers `System.getProperty`.
[java-siemens-api.md](java-siemens-api.md#system-properties) lists them all. Those with a reason to
know, from a scan of 5,776 MIDlets:

- **`microedition.platform` is `FW89 (phoneME CLDC HotSpot)` and must never change:** Mobipocket
  Reader derives the device id its books are bound to from it. It contains no `SIE`, `-`, `/` or
  `j2me`, so vendor checks take their generic branch.
- **A suite can have the phone's own string,** `SIE-<model>/<version>` (`SIE-EL71/45`): through its
  "Phone name" option set to Siemens (`fw89 j2me platform NAME siemens`, `platform=` in the options
  file), or, with the option on "As the game asks", through `FW89-Platform: siemens` in its manifest
  or `.jad`. The console prints the string a run got (`MIDP: platform …`).
- **`com.siemens.OSVersion` is the phone's newest stock version** (`45` on the EL71, `0` on an
  unknown phone; `stock_version.h`). Eleven jars, MicroReader among them, parse it without a null
  check.
- **Bombus and its mods get the Siemens key set** (`Keys.knownSiemens`), since they build
  `SIE-…` from that version and take their Siemens key profile. A `FW89-Keys` property still wins.
- **`microedition.encoding` is `ISO8859_1`,** the stock's spelling and the only one phoneME's fast
  path takes: 2,000 round trips of 64 bytes take 310 ms with it and 710 ms with `ISO8859-1`.
- **`microedition.locale` is `en-US`** (the stock's is `en`). Every reader in the scan falls back to
  English for either, and the longer value is safer for `substring(3,5)`.

## Key codes

FW89 picks one maker's key codes per suite, from the suite's classes:
[java-vendor-api.md](java-vendor-api.md#key-codes). The stock's behaviour is in
[java-siemens-keys.md](java-siemens-keys.md).

## Sound

MIDI plays as on the stock phones: through the DSP's synth with the stock instrument bank
([audiod.md](audiod.md), "MIDI"). The SGOLD phones use the 0602's synth with the Siemens bank
bundled at build time. `fw89.midp.MidiSound` is the one engine behind every API:

- **MMAPI** (`javax.microedition.media`, and Siemens' copy `com.siemens.mp.media`):
  - A stream plays when its data is an SMF and its content type is empty or contains `mid` or
    `tone`. A stream of any other type isn't read and is silent.
  - A resource (`"x.mid"`, `"/x.mid"`, `"resource:/x.mid"`) or a file (`file:///0:/x.mid`) plays
    when its name ends in `.mid`, `.midi` or `.kar`.
  - `device://tone`, `audio/x-tone-seq` data and `.jts` files play tone sequences
    (`midi_from_tones` in `lib/midi`).
  - `setLoopCount`, `VolumeControl`, `setMediaTime`, `getMediaTime` and `getDuration` work.
    Listeners hear `STARTED`, `END_OF_MEDIA` at the end of each loop, `STOPPED`, and
    `VOLUME_CHANGED` when the level or the mute changes, on the event loop's thread.
- **`createPlayer(DataSource)`** connects the source and treats its first `SourceStream` as a stream
  above, read whole, then stops and disconnects the source, also after an error. An empty type falls
  back to the stream's `ContentDescriptor`. There is no live streaming or track selection.
- **Time base:** players share `Manager.getSystemTimeBase()`, microseconds at millisecond
  resolution. Another clock throws `MediaException`: the synth can't follow it. Siemens'
  `NativePlayer` ignores the call.
- **`StopTimeControl`** stops within the 100 ms at which the synth is polled.
- **Siemens** `Melody` becomes a tone sequence with its repeats unrolled (up to 2000 notes; one that
  repeats for ever from its start loops).
- **Samsung** `AudioClip` and **Nokia** `Sound(byte[], type)` play data that is an SMF. A Nokia
  `play(0)` loops for ever.
- **Single tones** (`playTone`, Nokia's `Sound(freq, ms)`) go to audiod's tone request
  (`AUDIOD_REQ_TONE`). Only another tone ends one there, so Nokia's `stop()` and `release()` send an
  inaudible one of 1 ms.
- **Everything else is silent** but behaves: the player goes through its states and reports
  `END_OF_MEDIA` after about a second, or after the sound's length for MIDI that couldn't start. A
  game that repeats its music from the listener thus doesn't keep the CPU busy. A locator of a
  resource the jar lacks fails, as on the phones.

**One sound at a time.** javad sends the SMF to audiod (`AUDIOD_REQ_MIDI`), which plays it as its
current track, in place of the music. A sound that starts takes the synth from the one playing,
whose player hears `STOPPED`. A watcher polls audiod every 100 ms for the end, the loops and a
take-over. javad logs a run's first play (`javad: MIDI played, N bytes`) and first refusal (`MIDI
refused (-E)`).

Starting a MIDI sound can wedge the DSP ([hw/dsp-midi.md](hw/dsp-midi.md), open questions): seven of
45 corpus jars that play MIDI ended or stayed black that way in one emulator run.

`test/emu/midi_test.py` checks every API with `midi.jar`; `test/emu/sgold_java_midi.py` does it on
the S66 and S65.

## Record stores

A suite's stores (`javax.microedition.rms`) are files in `/data/fw89var/java/rms/<suite>/`, one per
store: a 12-byte header (the magic `RSDB`, format 1, the lowest next id), then entries of an id, a
length and the record's bytes, all big-endian.

- **The file is a log.** `addRecord`, `setRecord` and `deleteRecord` each append one entry. The last
  entry of an id counts, and a negative id deletes it. A power cut or a full flash at any byte
  leaves the store as it was before the change or after it: opening it drops an entry cut short.
  sieffs writes a file's size at a flush or its close, so changes to a store that is open when the
  power goes are lost whole. Files in which a deleted entry's id was negated in place also read
  correctly.
- **Compaction** writes the live entries to `<file>.tmp`, renames the store to `<file>.bak`, moves
  the new file into its place and removes the backup. It runs when a store closes with at least as
  many replaced bytes as live ones, and while it is open once the replaced ones exceed the live ones
  by 32 KiB. When it fails, the old file stays in use. The next run finishes what a power cut left.
- **File names.** `/data` folds case and refuses some characters. A store name in small letters is
  its file's: `scores.db`. Others end in `.dbe`: small letters, `#xx` for a character no file name
  takes, and `%` with a hexadecimal mask of the capitals' places (`Save/1` is `save#2f1%1.dbe`).
  Files with a plain mixed-case name (`Save.db`) are renamed at a run's first use of the stores; one
  that can't be renamed stays in use under its name.
- A store closes with as many `closeRecordStore()` calls as it had openers; one more, or
  another call on the closed store, throws `RecordStoreNotOpenException`. `deleteRecordStore()` of a
  store that is still open throws `RecordStoreException`. `getSizeAvailable()` is what `/data` has
  free, at most 1 MiB.
- **A suite is known by its jar's file name**, without `.jar`: suites with different names share no
  stores, two jars of the same name in different folders share their stores and options. A jar whose
  ending has capitals (`GAME.JAR`) once had it in the directory's name; such a directory stays in use.
- `nextRecordId()` and `previousRecordId()` of an enumeration move and throw
  `InvalidRecordIDException` at the end: Chess Master's start loops until they do.

`test/host/java/javax/microedition/rms/StoreTest.java` cuts each change and a compaction at every
byte, and fills the flash at every byte.

## Screen size

A canvas (`Canvas`, `GameCanvas`, Nokia's `FullCanvas`, Siemens' `GameCanvas`) is shown in a window
of the screen, centred, the rest black ([D74](decisions.md)). A window smaller than the screen is
scaled up ("Scaling"). Forms, lists, alerts and text boxes have the whole screen.

Each suite has a "Centre on screen" option: Options in the Java list, or
`fw89 j2me centre NAME auto|off|WxH`. It is kept in `/data/fw89var/java/options/NAME`
(`centre=auto|on|off`, `size=WxH`; `fw89_java_options_get`/`set`). A CLDC program has no options.

- **Automatic** (the default). `keyscan.c` looks in every class for a reference to `getWidth()I` or
  `getHeight()I` on `Displayable`, `Canvas`, a `GameCanvas`, `FullCanvas`, or a class of the jar
  that extends one of them. A suite with none never learns the size, so it draws for the phone it
  was written for. `fw89.midp.Centre` then watches for the first **full frame**: a fill or an image
  that covers the canvas from (0, 0) to 96x65, 101x64, 101x80, 128x128, 128x160, 132x176, 176x208,
  176x220 or the screen, give or take 4 pixels. That is the game's size. Until then the game is
  drawn from the top left. A later full frame of a larger size moves it again, a smaller one never.
  A suite that asks for the size, or whose classes couldn't be read to the end, has the whole
  screen. The console prints `MIDP: game size WxH`.
- **On:** the canvas is the size chosen (128x128, 128x160, 132x176 or 176x220, those the screen
  holds; the default is 132x176, on a 130x130 screen 128x128), and
  says so in `getWidth()`, `getHeight()`, `paint`'s clip, `sizeChanged` and a `GameCanvas`' buffer.
  For games that ask for the size and still draw for a smaller phone. A size larger than the screen
  gives the screen. Choosing a size ("Game size" in the app) turns this on.
- **Off:** the whole screen from the top left.

A full frame decides rather than everything drawn, because sprites leave the screen, backgrounds
scroll past it and the commands' menu over a canvas spans more than the game. The first frame alone
won't do either: it is often a logo smaller than the game. Drawing that the library does for the
MIDlet doesn't count: a `GameCanvas` whose own `paint` puts its buffer on the screen says nothing
about the game's size.

javad draws the window (`java_frame_window`, `frame.c`): outside it the frame stays black. Keys
carry no position and FW89's phones have no pointer, so input needs no mapping. The commands' menu
opens in the middle of the game's window.

In a sample of 231 jars, 87 never ask for the size; on the EL71 54 of them are centred and 7 draw
over the whole screen. The other 26 never draw a full frame. About ten of those are games that stay
at the top left because they build the frame from tiles: they need the option set to On.

### Scaling

Each suite has a "Scale to screen" option (`scale=fit|smooth|integer|fill|off` in the options file,
`fw89 j2me scale NAME …`):

- **Fit, keep aspect** (the default): as large as the screen holds with the game's aspect, by a
  whole factor when that reaches the screen's edge, else by any factor: 132x176 becomes 240x320,
  176x208 240x284, 128x128 240x240. Each screen pixel is the game's nearest, so it costs little. A
  window that would grow by less than a quarter stays at its size (128x128 on 132x176): uneven
  repeats aren't worth it.
- **Smooth:** Fit's size through an area filter. Softer and dearer.
- **Whole steps only:** the largest whole factor.
- **Fill the screen:** the whole screen, the aspect not kept, nearest pixels.
- **Off:** the game at its size, centred.

The canvas keeps its size: only what the screen shows grows. Forms, lists and alerts are never
scaled; the commands' menu over a scaled canvas is scaled with it. The console prints `MIDP: scaled
WxH to WxH`.

javad scales while it writes a flush into the screen-sized frame (`put_scaled`, `frame.c`), only the
destination pixels over the flushed region, so the path to the panel is the same as unscaled. Tables
name the game's pixel per screen column and row. Nearest writes a row once and copies it for rows
that take the same game row. Smooth copies a screen pixel that lies over one game pixel and blends
one that straddles two, in quarters, without multiplications.

| V-Rally's menu, 176x208 to 240x284, EL71 | default timing | memory timing |
|---|---:|---:|
| Off (176x208 written) | 0.57 ms | 1.9 ms |
| Fit | 2.2 ms | 4.6 ms |
| Smooth | 8.2 ms | 17.9 ms |

A phone is estimated at two to three times the emulator's default mode, so about 5-7 ms a frame for
Fit and 20 ms for Smooth: that is why Smooth isn't the default.

Rows are written four pixels at a time with one `stm` (`store4`). The ARM926's D-cache allocates no
line for a store, so a single store costs about 19 cycles in the memory model against 3.6 a word in
a burst. Blending down before across is slower (24.7 ms), and so is staging eight pixels on the
stack (22.3 ms).

## Games

How FW89 is checked against games written for J2ME phones of 2003-2007 (Siemens, Nokia, Sony
Ericsson, Samsung, Motorola). The jars are third-party and never committed: they come from the
owner's archives, and lists, results and screenshots stay in `tmp/java-corpus/`. `bsReader` is
excluded from the corpus and from API gap reports; the indexer skips it.

**Method** (`test/emu/java_corpus.py`): each jar goes onto a card image, `fw89 j2me open` starts it
on an image, and screenshots are taken at 3, 3.7, 10 and 20 s with keys pressed between them. A
run is **draws+animates**, **draws+responds**, **draws only**, **black** or **exception**; the first
two count as working. This says nothing about sound, speed or whether a game can be played to its
end.

| Sample | Board | Working |
|---|---|---:|
| base: 231 jars, stratified over the archives | EL71 | 192 (83 %) |
| fresh: 230 other jars, not looked at while fixing | EL71 | 184 (80 %) |
| the 50 jars of base for 132x176 Siemens phones | S75 | 43 (86 %) |
| the 85 titles that use M3G | S75 | 76 (89 %) |

The first three were measured without the dynamic compiler. With it, no jar of the base sample did
worse and 15 did better, mostly games that had been too slow for the 20 s.

**What the remaining failures are:**

- MascotCapsule 3D (6 jars of base) and Motorola's iDEN and file APIs (5).
- `NullPointerException`s without a known cause (7). The phone's traces of the VM's own exceptions
  show only the outermost frames. Three of these games run on the host's JDK with FW89's MIDP.
- Slow starts and near-black first screens, which the classifier counts as black.
- One each: a jar that misses its own picture, a game that needs an earlier version's record store,
  the network, a tool that pokes memory through `ExtendedImage`.

`test/emu/java_games_test.py` reruns a list and fails when a jar that worked in a reference results
file no longer does (exit 77 without the corpus; not part of `check.sh`).

### Playing a game on the S75

`test/emu/java_play.json` has keypad scripts for 81 games from the 132x176 archive. Each has
a stable numeric ID, the SHA-256 of the local jar, keys to get through setup, a separate stretch
of play and a description of what the controls did in a reviewed run. A renamed jar still works.
The scripts include playable tutorials and practice modes. No game files are included.
IDs 79 and 80 drive Siemens 3D Rally 1.6.3LG3 and 1.6.5LG4 on the Training stage.
Keep the matching `.jad` with 1.6.5LG4.

After building the S75 firmware, use a new output directory for each run.

```sh
.venv/bin/python test/emu/java_play.py --list
.venv/bin/python test/emu/java_play.py "$ARCHIVE" --games 1 2 23 --out tmp/play-a --jobs 3
```

Omit `--games` for the full set. Supply `--flash FILE` to reuse an S75 flash and
`--memory` for emulator memory timing. Use `--routes FILE` to try edited scripts. Every jar gets
a fresh boot and card. The runner looks for a sibling `.jad`. With no matching jars it skips
(exit 77). A missing member of a partial set, a failed run or an early exit gives status 1.

Both `setup` and `play` are space-separated actions. `s` takes a screenshot and `w1.5` waits
1.5 phone seconds. Press `l r u d` for directions, `a b` for the left and right soft keys, `c`
for centre, `f` for 5, or a digit, `*` or `#`. A press lasts 100 ms with 350 ms after release.
`r:800` holds right for 800 ms and `r+5:800` holds both keys together.

Check each game's `sheet.png` against its `route.json`. The runner also saves `events.csv`,
`serial.log`, individual screenshots and `stats.txt`. **Review** means that the script ran.
A moving menu can produce high frame counts. Loading times vary, especially with memory timing.
Check that the first play picture is in the intended stage and that the keys affect play before
using a run for comparisons. Scores and game events can differ from the example.

`run.json` identifies the flash and timing. The debug VM logs
`javad: startup pre 100 scan 80 first 490 ms` once per suite. In `results.csv`, `pre_scan_ms`
runs from suite setup to key detection, `scan_ms` covers key detection and `first_flush_ms`
runs from suite setup through the first MIDP flush, including both earlier stages. This can
be a splash screen. These phone-clock times exclude opening the Java app and loading its VM
library. Older images leave the columns empty on a full replay. With `--startup-only` the
runner requires the debug report within 40 phone seconds, sends no game inputs and stops
at the first report. Add `--startup-shot` to allow 50 phone milliseconds for presentation
after the report, then take screenshots until the panel has more than one colour. The
runner saves that sample as `startup.png`. Its `panel_sample_ms` runs from sending the open
command to requesting that screenshot. This includes launcher overhead and polling delay.
Inspect the sample, which can be a loading bar, splash or later screen. The resulting
`started` status provides no evidence of gameplay.

The graphics counters measure the play section only, from
the graphics reset after the start picture to the final read before the end picture. Times are
in phone milliseconds for the window and microseconds for each stage. `java_write` counts game
flushes, `java_direct` counts direct panel transfers and `ui_frames` includes UI work. None
measures distinct game states. `java_wait_us` is time spent waiting to overwrite a held frame.
See [Java display](java-display.md) for the transfer path.

## The phones' own MIDlets

The preinstalled MIDlets of the S68, E71, EL71, S75 and SL75 (never committed), run with
`java_corpus.py` on the matching board:

| Board | Jars | Working |
|---|---:|---|
| S68 | 23 | all but Survival Dictionary (an A31 build, standing in for the S68's own) |
| EL71 | 16 | all |
| S75 | 16 | all |

Survival Dictionary's A31 build reads an array that its loader thread hasn't made yet: it depends on
a new thread running before `startApp` goes on. Races of the same kind were seen once each and not
reproduced in Download Assistant (a soft key before its screen is set up), News2Mobile (its splash
skipped) and Chess Master (a key during loading).

What these suites rely on, checked by `stock.jar` in `java_test.py`:

- `com.siemens.IMEI` is 15 digits: Wappo 2 binds its settings to it.
- The Siemens player's volume control is also MMAPI's `VolumeControl`.
- `com.siemens.mp.lcdui.OptionsMenu` sends `List.SELECT_COMMAND`.
- A suite of the Siemens API and no other maker's gets the Siemens key set.
- The event-loop rules on `showNotify()` and `notifyDestroyed()` ("The event loop").

## Speed

The owner's S75 scored 2500 on JBenchmark 1.0.3 with the stock firmware, whose VM is an interpreter
with Jazelle and, by its scores, native drawing, at 104 MHz ([hw/stock-java.md](hw/stock-java.md)).
With FW89 it scored 999 before native drawing and the compiler; the current VM hasn't been scored on
a phone. In the emulator, FW89 scores 3044 on the S75 with memory timing against 2223 for the
stock's software path. That mode overcharges indirect jumps, which flatters the compiler
([emu-gaps](emu-gaps/2026-12-11-fetch-span-indirect-jumps.md)).

**Measuring.** `test/emu/java_bench.py --board B` runs `bench.jar`: CPU tests, every drawing
primitive, PNG decoding and full frames, by the phone's clock, which ticks every 10 ms. It passes
when the scene it draws hashes to the JDK's result for the same Java code and the PNG checks pass.

- For a comparison use `--timing memory --settle 10`: the settling time keeps start-up work, such as
  flash writes, out of the result. Alternate the two builds, and use the same boot conditions.
- `--profile N` samples the PC; `--profile-from` and `--profile-until` limit it to one stage. PCs
  outside the image are the VM's compiled code.
- `--jar J --shot-after S` runs another jar. `--flag-file nojit` turns the compiler off.
- In games, time in `nxclock_gettime` and the VM's scheduler is mostly the game waiting for its next
  frame: V-Rally polls the clock 178,000 times a second. Judge a game by its drawing, scaling and
  compiled code instead.

### Drawing and images

The MIDP pixel loops are C natives in ARM code at -O2 (`gfx.c`, `gfx_kni.c`, called through
`fw89.midp.Native`). The Java classes keep the clipping, translation and argument checks. **The Java
loops they replaced are the reference:** the host twin `test/host/java/fw89/midp/Native.java` is
that code, and a change to a native changes the twin with it ([D78](decisions.md)).

- **Fills, lines, blits.** Opaque fills and copies between distinct arrays use four-word stores.
  The last block ends at the right edge and may repeat up to three pixels. A self-copy walks
  left to right so it reads earlier writes in order. Tightly packed source and destination rows
  form one run. A one-pixel-wide ARGB strip needs only a vertical loop. A line far outside the
  screen is clipped before it is drawn, since one native call holds the VM's time slice.
  Solid horizontal and vertical lines are fills.
- **Images keep what they know:** decoding records whether an image has transparent and partly
  transparent pixels, which selects an opaque copy, a masked copy or a blend. Drawing on an opaque
  mutable image keeps it opaque.
- **Text** is passed to the native as a range, measured and drawn in one call. Underlined text takes
  the one-glyph path. Styles of one size share their bitmap.
- **Triangles** with coordinates in [-8192, 8192] and ellipses up to 1024x1024 use integer edges
  with exact half-pixel ties; partial arcs use integer sweep tests with a double fallback near the
  boundary. Larger shapes keep the double path.
- **Sprites and tiles:** `TiledLayer` draws its visible cells in one native call; sprites of an
  immutable sheet share its pixels. A sheet drawn into itself still takes a snapshot.
- **PNG** (`Native.pngDecode`): miniz's `tinfl` inflates into a buffer of the exact size, C
  unfilters and converts. FW89's copy of miniz keeps the fixed Huffman tables within a stream, which
  cut PNG time at Tetris' start from 1.87 to 0.30 s. The Java decoder takes what the native refuses.
- **JPEG** decoding uses the core's copy of libjpeg-turbo. The private firmware export
  `java_jpeg_decode` (core 0.104) reads the dimensions or fills the MIDlet's ARGB8888 array.
  The VM samples native memory while the decoder holds its buffers.
- **Resources:** single-byte reads of a compressed entry come from the decoded window (patch 0023),
  and plain resource names skip path normalization (patch 0022).

### Time to the first flush

The verifier walks stack maps in bytecode order. On a fall-through instruction without a
map, the walk already establishes that there is nothing to merge. Patch 0029 avoids looking
up that offset again, which would search linearly beyond the 512-byte cache. Map checks
at branches, handlers and instructions following a break in control flow still apply.
The same patch gives the ROM class lookup table 512 buckets and uses a mask to index it.

### Getting a frame out

- The game draws into the VM's Java screen array; javad's frame is a second, independent copy that
  the UI may be reading. Both are up to date when a flush returns, since the game can go on drawing.
- A full `Canvas` repaint copies only the bounds of what was drawn. Handing out the raw screen array
  turns this off for that display, because a game can then write anywhere at any time.
- The unscaled frame copy uses eight words per iteration. On the S75 with memory timing,
  Rayman 3 takes about 1.2 ms per write with eight, 2.4 with four, 1.6 with twelve and 1.8 with
  sixteen. The wider copies save instructions but cost more with memory timing.
- An opaque `GameCanvas` flush inside a stable window writes both copies directly
  (`java_frame_game`). It copies each row twice in turn: alternating between the destinations every
  four pixels took 20 % longer. `game_pixels` must stay out of line: inlined, GCC splits its block
  transfers and it takes twice as long.

### Clock reads

`javacall.c` is ARM code at -O2, and so is NuttX's tick conversion (`clock_systime_timespec.c` at
-O2): the constant divisions become multiplications, which halves the cost of
`System.currentTimeMillis()`.

### Float arithmetic

Patches 0019 and 0021 use the toolchain's single-precision routines instead of phoneME's generated
ones: about 27 % faster to multiply, 25 % to add, 19 % to divide, with bit-identical results.
Multiplication and division must be switched together, because the generated ones share their
underflow handling.

### Tried without a gain

| Tried | Result |
|---|---|
| Hand-written ARM copies and blits, eight-word vectors, `memcpy` per block | equal or slower than the four-word form; `memcpy` calls in the loop are several times slower |
| Testing several pixels at once for opacity in the alpha blit | `image-alpha` 90 to 130 ms |
| Comparing rows on every full-width frame copy | costs more than it saves. Only check for a duplicate during a hold |
| A VM tick of 10, 20 or 50 ms instead of 30 | no gain in games, more timer wake-ups |
| Smaller Huffman tables, a reversed-byte table, skipping Adler | mixed results within 10 ms |
| phoneME's product build (`FW89_PHONEME_BUILD=product`) | no speed; 251 KiB smaller, but loses the trace and the VM's error messages |

### The dynamic compiler

phoneME's compiler turns often-run methods into ARM code inside the Java heap, in at most 20 % of it
(`CompilerAreaPercentage`). `/data/fw89var/java/nojit` turns it off for the runs that follow
([D80](decisions.md)).

| Images | S75, interpreter | S75, compiler | S75 memory timing, interpreter | S75 memory timing, compiler |
|---|---:|---:|---:|---:|
| CPU microbenchmark (ms) | 8210 | 2110 | 21680 | 2900 |
| JBenchmark 1.0.3 | 10596 | 14098 | | 3044 |

The port needs these, and each prevents a crash or wrong results:

- **Cache maintenance:** `javacall_os_flush_icache()` calls `cache_code_sync()` (`platform/cache.h`)
  on `hal_code_sync()` for every piece of code the VM writes, patches or moves. It is C on purpose:
  NuttX's `up_coherent_dcache()` returns with `mov pc, lr`, which lands in ARM state for a Thumb
  caller.
- **`-fno-delete-null-pointer-checks`:** `CompilerState::oops_do()` tests `this` for NULL. GCC drops
  the test, and a collection between two compilations crashes.
- **`-fcheck-new`:** `CompilerObject::operator new` returns NULL when scratch space runs out.
- **`ENABLE_CSE=false`:** with common subexpression elimination two games (Rayman Bowling, Rainbow
  Six 3) draw lines with garbage coordinates. The miscompiled method isn't known; the benchmarks
  don't change.
- **Methods with monitors stay interpreted** (patch 0013): compiled, they now and then left a frame
  whose monitor block the interpreter's `monitorenter` searched to the end of SDRAM, a data abort.
  The cause in the compiler isn't known.
- **`arraycopy` at a constant position** uses `add_imm()` (patch 0012): an offset that is no rotated
  8-bit immediate stopped the VM.

Two library methods with monitors have fast paths of their own. `StringBuffer.append(String)` has an
ARM entry (patch 0018) that falls back to Java for a held lock, null, more than 128 characters, a
shared array or growth. `Vector.indexOf` keeps its monitor in the interpreter and runs the search in
a helper that can be compiled (patch 0024).

In the emulator a run gets less phone time per host second with the compiler: translated code that
is written again is expensive for it.

### Jazelle

The ARM926EJ-S can run bytecode in hardware (Jazelle DBX), and the stock's VM does
([hw/stock-java.md](hw/stock-java.md) facts 1-6). FW89 has a back end for it, **off by default**
until it has been run on a phone ([D82](decisions.md)). It is never used on the SGOLD phones, whose
stocks run Java in software too (fact 19). The SGOLD2 emulator runs Jazelle bytecode and is used for
the handler self-test, probes and an opt-in CLDC run.

**Confirmed on the owner's S75** (facts 15 and 16): the probe's bytecodes ran in hardware, the
configuration was asked for once and kept, local 0 is loaded from memory, and longs are low word
first. **Not yet shown on a phone:** a MIDlet run with the back end on, thread switches and the
tick's exit, and what it gains with the compiler on and off. The gain is expected to be modest: the
stock's software path in memory timing (2223) is close to its phone's 2500.

**Design:**

1. **The interpreter is one Jazelle can run** (patch 0014, `ENABLE_FW89_JAZELLE`): Sun's
   `ENABLE_JAZELLE` settings without its closed CPU code. An upward Java stack, a 1 KiB-aligned
   dispatch table padded to +0x414, no top-of-stack caching, no stack tags, operands in Java order,
   and I-cache flushes after bytecode rewrites and heap compaction. Templates end in
   `ldr r12, [r5, r12, lsl #2]; bxj r12`. With JMCR.JE set, `BXJ` runs the bytecodes at `lr` in
   hardware until one it hands back through the table. With JE clear, or without Jazelle, it is a
   plain branch. The cross ROM generator keeps a downward stack; the ROM holds no compiled code.
2. **Frames are the interpreter's.** Invokes, returns, field accesses, `new` and anything that
   reaches the VM's C++ are software handlers, entered with the stack in memory. The GC, exceptions
   and the compiler see nothing new.
3. **The special handlers** (`hal/src/jazelle/jazelle_handlers.S`, `hal/jazelle_vm.h`): +0x400 null
   and +0x404 bounds go to phoneME's throwers. +0x410 (configuration invalid) writes the stock's
   configuration (JMCR, c3 = 0x1200, c0 = 0; fact 5) and enters again. +0x40C (JE clear) goes on in
   software. Table entries 0xFE outside the spill, 0xFF, +0x408 and +0x414 go to the VM's fatal
   error. Before going on in software each puts the stack words the hardware still holds into
   memory the stock's way (fact 6) and clears r5's low bits.
4. **Interrupts and time slices:** nothing is masked while `BXJ` runs. NuttX's exception return
   restores the J bit and `lr`. Jazelle never checks the VM's tick, so the tick also clears JE
   (`jazelle_vm_preempt()`): the thread leaves through +0x40C and sees the tick at the next branch.
   The slice loop sets JE again (`jazelle_vm_resume()`). FW89 has one user of CP14, so the
   configuration survives thread switches; if not, +0x410 answers. A run starts with JOSCR = 0 and
   ends with JMCR = 0.
5. **The switch:** a run uses it when `/data/fw89var/java/jazelle` exists, `nojazelle` beside it
   doesn't, and the CPU has Jazelle (an image also without, to exercise the code). The run
   prints `javad: Jazelle on` and at its end the counts of preempts, configurations, spills, null
   and bounds.

Without top-of-stack caching the interpreter isn't slower: the CPU part of `bench.jar`, interpreter
alone, takes 930 ms against 1060 before (instruction-count timing).

**An empty Java stack** (`ENABLE_FULL_STACK` 0) means the stack pointer is one word past the top
while bytecodes run and at the top at every call into the VM. Code that mixes the two overwrites the
frame's stack bottom pointer, as `newarray`'s slow case did (patch 0017). It shows only where
collections hit interpreted frames, which is why `check.sh` also runs the Java test with `nojit`.

**On the console** (images, not the SGOLD ones; the code is `hal/src/jazelle`,
`platform/cpu/jazelle_*.c` and `services/init/src/java_cmd.c`):

| `fw89 java jazelle …` | |
|---|---|
| `probe` | JIDR, JOSCR and JMCR |
| `run [HEX...]` | runs bytecodes through `BXJ` with interrupts masked (default `1a 06 60 fe`: iload_0, iconst_3, iadd, impdep1), locals 0x10 to 0x40, and prints how they came back |
| `tests` | the back end's assumptions, each with the answer it expects: r4 as local 0's copy, the word order of longs, array access, the stack at null and bounds exits |
| `scan [all]` | hardware, software handler or special exit for each opcode, excluding the 0xFE probe terminator and 0xFF breakpoint |
| `preempt [je\|cv\|code]` | a loop through `BXJ` with interrupts on, ended from another thread |
| `selftest` | the handlers entered directly. Without Jazelle the configuration is skipped and the spill must fail |
| `on`, `off`, `status` | the switch for the next runs, and how the last one went |

The Jazelle debugger breakpoint (`0xFF`) raises a prefetch abort outside debug halt mode. The console
probe can trigger it explicitly with `fw89 java jazelle run ff`.
[ARM9EJ-S Technical Reference Manual, §§2.9.10 and 6.10.3](https://documentation-service.arm.com/static/5e8e476f88295d1e18d3aecb)
· [libjz opcode table](https://github.com/SonoSooS/libjz/wiki/Java-instruction-set)

### Repeated garbage collection requests

Patch 0025 combines bursts of `System.gc()`. A repeat returns at once within 250 ms of the last full
collection when at least 1 MiB is free, the heap has grown by less than 128 KiB and no finalizer is
pending. A skipped request doesn't extend the interval, and `freeMemory()` then still counts the
garbage as used. Allocation failures and the VM's own collections aren't affected. Creating a Java
`WeakReference` turns this off for the rest of the run, since a program may then watch what a
collection frees.

The S75's Marble Madness asks 20 times while loading: 1695 ms in collections without this, 337 ms
with it (EL71, memory timing).

## M3G (JSR-184)

FW89's own M3G 1.1 (MIT, [D81](decisions.md)), written from the JSR-184 specification. The scene is
in Java (`services/java/midp/src/javax/microedition/m3g`), the vertex and pixel work in C behind the
natives of `fw89.m3g.Render` (`m3g.c`, `m3g_kni.c`). In the corpus 123 of 5,332 suites (70 titles)
use it; among the phones' own MIDlets, Super Stack Attack and Vijay Singh Pro Golf.

**In Java:**

- The whole scene graph with the specification's rules, animation (`KeyframeSequence` with every
  interpolation, `AnimationController` weights), `duplicate()`, `find()`, `pick()` (sprites by their
  rectangle).
- `Loader`: the whole file format, zlib sections with Adler-32 checked, external references, PNG
  files.
- `Graphics3D`: binds a `Graphics` or a mutable `Image2D`, immediate and retained mode, submeshes
  sorted by layer with blended ones after opaque. `getProperties()` says 2 texture units, 8 lights,
  1024 for textures and viewports, no mipmaps, antialiasing or dithering. Mipmap filters fall back
  to the base level.
- Rendering and picking share read-only local transforms until a setter, animation or alignment
  changes them. Plain meshes reuse a vertex buffer's attribute bindings. Skinned and morphed
  meshes build their own geometry. Picking reuses the inverse only for an unchanged transform
  to the group. For rays parallel to a coordinate plane, a mesh with 4 to 256 strips can cache
  strip bounds (24 bytes per strip). Writing positions or changing their scale or bias invalidates
  those bounds.
- Sine, cosine and tangent are M3G's own, in float (`Mat`), which is faster in software than the
  VM's doubles and gives the same frames everywhere.

**In C**, in fixed point:

- Each matrix has one shift for all its elements, products are summed in 64 bits, and clip
  coordinates share one scale per draw. Colours are Q16, depth 16 bits, texture coordinates 256ths
  of a texel.
- Per vertex: transform, morphing, skinning, lighting (ambient, diffuse, specular, attenuation,
  spots, two-sided), linear and exponential fog, two texture units with projective matrices.
- The fixed-point matrix bounds can reject a whole draw. Otherwise the renderer transforms
  positions first and checks for a common outside plane before setting up lights, fog or textures.
  Only triangles that survive trivial rejection request shading and projection of their vertices.
- Clipping against near, far and a guard band four viewports wide.
- A scanline rasteriser with the top-left rule: depth with write mask and offset, flat (the last
  vertex) and smooth shading, perspective-correct texture coordinates every 16 pixels, nearest and
  bilinear filtering, the five texture functions, alpha test, the five blendings, write masks,
  culling.
- **The natives trust nothing:** class and length of every array, every index and every rectangle
  are checked. A call that doesn't fit draws nothing.

**Memory** is all the MIDlet's Java heap, so its end frees everything: a `short[]` depth buffer (46
KiB at 132x176, 150 KiB at 240x320), 80 bytes of scratch per vertex, textures as ARGB ints.

**What makes it fast enough,** and must keep the frames bit-identical:

- Span loops specialized for the common states: one modulated or replaced texture, no texture,
  constant tint, no dependence on alpha. ARM GCC emits a multiply whose result isn't needed unless
  the choice is a compile-time constant, so tinted and untinted spans are separate loops. Splitting
  further made the bilinear scene slower.
- Per triangle only the channels that vary are stepped. Divisions use one reciprocal helper with an
  exact correction.
- Bones with the same node and rest matrix are merged when they are added. A geometry call keeps one
  inverse per mesh and one transform per ancestor. Only plain `Group` bones take this path, since a
  subclass can override `getTransformTo`.
- A world needs a light search only if a visible mesh uses both normals and a material.
  Empty groups need no modelview, and a node with an identity transform shares its parent's.
  Packed lights and the normal matrix are kept between submeshes of one render call.
- The drawing natives check array types with `java_array` (phoneME patch 0026) without
  allocating class handles on each draw.
- Backgrounds of the viewport's exact size are copied by rows; scaled ones reuse the row above.
- `find()` keeps a hash set local to one search. `Loader` marks references by index.

`m3g.jar`'s scenes on the EL71 at 240x320 with memory timing: 13.1 frames/s immediate (lit,
textured, bilinear, fog) and 17.6 for the world; 11.0 and 9.3 interpreted only.

**Tests:** `test_m3g` (C, sanitizers) compares the renderer with a reference in doubles and with the
formulas. `test_m3g_java.py` runs `m3g.jar` on the host's JDK with the C renderer behind JNI, and
`java_m3g.py` in the emulator: the frames are bit-identical on the JDK, the EL71 and the S75.
`scene.m3g` is written by `tools/java/m3g_scene.py`.

**Licences.** FW89's image is GPL-2.0-only through phoneME, which rules out the existing M3G
engines: J2ME-Loader's is Apache-2.0, Nokia's m3gcore EPL-1.0, and KEmulator's states no licence and
is partly decompiled. freej2me-plus (GPL-3.0) has MascotCapsule but no M3G. TinyGL and PortableGL
are usable but are rasterisers only.

## Doubles

FW89's compiler is EABI soft float: a double is low word first, in memory and in r0/r1. phoneME's
ARM configuration defaults to high word first, the old FPA layout. The build sets phoneME's own
switch `ALWAYS_LSW_FIRST_FOR_DOUBLE=true`, which the loop generator, the ROM generator and the VM
follow. Without it `Math.sin`, `cos`, `tan`, `ceil` and `floor` return garbage, because their
constants are the compiler's.

- **`-fwrapv`** for the VM's C++: `jvm_l2d` and `int64_to_float32` rely on signed overflow wrapping,
  and `(double)Long.MAX_VALUE` is negative without it.
- **Patch 0015:** `ceil` and `floor` test the carry out of the low word unsigned, as fdlibm does.
- **One unit off is allowed:** phoneME's tangent kernel is fdlibm's before its 2004 fix, and five of
  the test's tangents differ from `StrictMath` by one unit in the last place, as Java permits.

`test/emu/java_math.py` runs `math.jar` (CLDC 1.1's `Math`, `Double` and `Float`, the casts, the
arithmetic bytecodes and the ROM's constants on edge cases) with and without the compiler. Every
value must be the host JDK 8's bit for bit, except sine, cosine and tangent, which may be one unit
off. The test leaves out parsing "NaN" and "Infinity", which CLDC's parser refuses.

## Building and running

What the build needs (JDK 8, the 32-bit host compilers), `FW89_PHONEME_PREBUILT` and
`phoneme.failed` are in [development.md](development.md), "Java". phoneME's
generators are 32-bit host programs and must be built with `-O0`.

```sh
python3 tools/fw89.py build --board el71
python3 tools/java/build_midlets.py                       # test/java/*.jar, only after a change
mkdir -p tmp/data-java/java && cp test/java/*.jar test/java/*.jad tmp/data-java/java/
python3 tools/fw89.py flash --board el71 --data-dir tmp/data-java
python3 tools/emu/emu.py start java --device siemens-el71 --flash build/el71/flash.bin --serial
fw89 java run hello-cldc.jar HelloCLDC          # on the console; then fw89 java status, output
fw89 j2me run hello                             # phoneME Java shows the MIDlet
```

`fw89 java` takes `run JAR CLASS`, `midlet PATH`, `stop`, `status`, `output` and `jazelle …`;
`fw89 j2me` takes `list`, `run`, `open`, `centre`, `scale` and `platform`; `fw89 apps` takes `wait`,
`icons` and `dir` for the list.
`fw89 test-cfg hold=1` keeps the screen on for screenshots. `FW89_PHONEME_FLAGS` adds phoneME make
options for experiments, never for a committed build.

### Where to put games

FW89's folder for games is `Java`, on the phone (`FW89_JAVA_DIR`, `/data/Java`) and on the card,
with a folder per game holding its `.jar` and `.jad`. The list also shows the stock firmware's
folders: `Games` and `Applications` on the phone and the card, and on the SGOLD phones
`/data/Java/jam/Games` and `/data/Java/jam/Applications`. A suite is a jar in a folder of its own
there, or a jar right in it; at most 512 on the phone and as many on the card.

- **FW89's own files** are in `/data/fw89var/java` (`JAVA_OWN_DIR`): `rms/`, `options/`, and the
  developer's switches, which are files:

  | File | Effect |
  |---|---|
  | `nojit` | the interpreter alone |
  | `jazelle`, `nojazelle` | the Jazelle back end on; off whatever else |
  | `trace` | builds: the VM prints the classes and jars it loads |
  | `fatal` | builds: the next run ends in a fatal VM error. Used up |
  | `hang` | builds: the next run takes its stop too late. Used up |

- **The stock layout.** All 31 EL71 and E71 dumps checked keep their suites in
  `/Applications/<Name>/<Name>.jar` and `/Games/<Name>/<Name>.jar` at the root of FFS_0, beside
  their `.jad`; `/System/Java/Data/…` holds each suite's own data. None has suites in a root `Java`
  folder, and no string of the stock EL71 v45 names a Java folder on the card's drive `4:\`. The
  S66's stock FFS has `Java/jam/Games` and `Java/jam/Applications`.
- **Case.** sieffs folds case, NuttX's FAT only for 8.3 names (`fat_cmplfnchunk`). The app therefore
  finds the card's folders by listing its root, and makes the card's `Java` only when no folder of
  that name in any case is there.
- **Made when missing:** `/data/Java` by javad at boot, the card's `Java` when Apps is opened with a
  card that has no programs. A card that is only put in is left as it is. No stock folder is made.

**A jar anywhere** runs from Files as the list would run it. Its path is too long for a bus message,
so the SDK stages it and javad takes it using the ID in the launch request. A name over 39 bytes
with its `.jar`, a path over 255 or one with `;` (the class path's separator) can't run in place:
Files offers to install the jar and its `.jad` into a folder in `/data/Java`, named after the
`.jad`'s `MIDlet-Name` or else the jar. The folder's name is cut to 33 bytes, the jar's to 39.

**A `.jad` opened** runs the jar it names: the last path element of `MIDlet-Jar-URL`, beside the
`.jad`, else the `.jad`'s own name with `.jar`. The VM takes the suite's attributes from the `.jad`
with the jar's name.

Keep the matching `.jad` beside Siemens 3D Rally 1.6.5LG4, including when copying the game
to a card. It supplies `MIDlet-IntVersion`, `Content` and `Lang`. Without it the MIDlet exits
with `NumberFormatException` before drawing. Version 1.6.3LG3 includes them in the jar.

### The programs on the phone

Apps lists the Java programs beside FW89's own apps ([ui/README.md](ui/README.md#apps)).
The image maintains the list (`sdk/src/jars.c`, `fw89/system/jars.h`). Even without the
phoneME Java package, Apps lists, describes and uninstalls the programs. Opening one explains
what is missing. `sdk/src/jar.c` finds and describes the jars, for the list and in
the j2me package.

**The list is kept in files**, so that Apps has every program in its first frame, also right after a
start: `/data/fw89var/cache/java.idx` for the phone and `java-card.idx` for the card, which names its
card by the card's own identity (`storaged_card.id`), so another card's programs never show. Each is
one block, as in RAM: a head with a version and a checksum, a record per jar by path, then the texts.
It is replaced through `lib/safefile`, and only when something changed. A file that is missing,
damaged or of another version isn't used. Without a list, Apps says "Reading…" until the folders were
read, and shows no part of it before.

**The folders decide.** A thread at a priority below everything else walks them and compares path,
size and time of each `.jar` and `.jad` with the list. FAT and the phone's own files don't give a
folder a new time when something in it changes, so nothing less would do. Only what differs has its
`.jad` read, and the manifest of a jar whose `.jad` gives no `MIDlet-Name`. A `.jad` or jar with a
time within 4 s of its reading, in the future or before 2000 (a clock that isn't set) is read again
at every check: the next change could leave the same size and time. A folder that can't be read, or
a card that goes during the walk, changes nothing.

**Names from manifests come after the list.** A manifest has to be unpacked, so a list with new jars is
there at once under their files' names, and the names follow in growing batches. They are kept
in the list's files: no jar is opened again for its name until it changes.

The thread checks at the start, when a card comes, each time Apps comes to the front, and when files
changed: a PC's changes over USB (`STORAGED_EVT_FILES`), `path_changed()` (`path/changed.h`) from
the OBEX servers (cable and Bluetooth) and the debug console, `jars_changed()` from Files, and
`fw89_media_rescan()`, which the packaged apps call. `JAVA_EVT_PROGRAMS` then tells the UI of another
list, and Apps moves its rows around the one in focus. What a running program writes itself is seen
the next time Apps comes to the front. The image prints each check ("jars: /data 14 programs,
0 read, 12 ms") and each build of Apps' list.

A program's options and record stores are kept under its jar's file name, so two jars of one name
share them, wherever they are. `java_data_path()` names those files; uninstalling
(`apps/apps/uninstall.c`) deletes them unless another program uses them. A program that runs is
stopped first; one that doesn't stop (`FW89_JAVA_STUCK`) isn't deleted.

**A program on the card** ends when the card goes, with a message: it could load nothing more from its
jar.

**A MIDlet that ends before it drew anything** (`apps/j2me/j2me.c`) gets one sentence: the jar is
damaged, has no MIDlet, or the program stopped because of an error. What it printed, its trace for
example, is behind *Details*.

**Installing** from Files is `apps/files/jarinst.c`, a job on the thread of the file operations
(`fop_start_work`), with the questions in `install.c`. `jar_suite()` reads the name, vendor and
version, and refuses a jar whose entries don't lie in the file or that has no `MIDlet-1` (nor a
`Main-Class` in its `.jad`). `jars_walk()` finds the installed program of the same name and vendor;
the manifest is read only of jars whose `.jad` doesn't name another program. The new files are
written as `<name>.jar.new` and `<name>.jad.new`, which no list shows, and synced; then the old ones
are renamed to `<name> (2)`, the new ones get their names, the `.jar` last, and the old ones are
deleted. An error undoes the renames. After a power cut between them the next installation gives the
old program its name back first.

Each row leads with the suite's own icon (`sdk/src/jar_icon.c`): the file `MIDlet-Icon` names in the
`.jad`, else in the manifest, else the icon of the first `MIDlet-1` entry of either. A leading `/`
is dropped, and a name without an exact match is looked up ignoring case. The picture is decoded in
memory (up to 256 KiB, any format of `fw89/picture.h`) to the one-line row's picture size, 18 px on
the S75 and 30 on the EL71; one of up to half that size is grown by whole pixels. A jar without a
usable icon shows a cup.

Only the rows on screen ask for their icon (`apps/apps/icon.c`). One that is kept (below) is in the
first frame. A thread below the UI's priority decodes the others, newest request first, and they
replace the cup when they are done. The 96 shown last stay in RAM while the app runs, each until its
jar or `.jad` changes. `fw89 apps icons` prints each jar's time, about 20 ms for a game-sized one, and
`fw89 apps wait` waits for the list and its icons.

### The icons are kept

Decoding is quick, but a cup that turns into the icon is seen each time. The decoded icons are
therefore in one file, `/data/fw89var/cache/java-icons.bin` (`sdk/src/jar_icons.c`), for Apps and for
the main menu, Speed dial and Settings (`ui/theme/java_icons.c`).

- **An icon belongs to** the jar's path, its stamp (size and time of the jar and its `.jad`, which may
  name the icon) and the side of the square it was made for. Another stamp is another icon: a new or
  changed jar shows the cup first. A jar without a usable icon is kept as such, so that it isn't tried
  each time. A passing error (no memory, a read error, the card pulled) isn't kept, nor what was
  decoded within 4 s of the jar's or `.jad`'s time, as they could change again with the same stamp.
- **The pixels** are RGB565 with 8 bits of alpha, 3 bytes each. Apps blends them over the row's
  colour, so another theme needs no decoding.
- **The file** has the pictures, a record of 24 bytes for each, the one shown last first, and a tail
  with the version and a checksum of the records; each picture has a checksum of its own. Sizes are
  checked before use. Nothing of a file that is damaged, cut or of another version is used: it is
  made again from the icons shown from then on.
- **Reading:** the records are read once at the start, with the list. The pictures are read when a row
  or tile first needs them, on the UI thread, one `pread()` each. With 32 programs and eight icons of
  30 px on screen, the first frame of Apps takes about 15 ms longer than with cups on the EL71 (263
  instead of 248 ms), and 4 ms longer on the S75 (seven of 18 px; emulator, with memory timing).
- **Writing:** once for all icons that come within 2 s of each other, by a thread at the list's
  priority, through `lib/safefile`. Nothing is written when nothing changed. With under 512 KiB left
  on `/data`, on a read-only drive or while a PC has the phone as a drive, nothing is written and the
  icons are decoded again when they are next shown.
- **Locks:** the list's and the icons' threads are below a running MIDlet, and the UI takes their locks.
  So whoever holds one runs at 99 until it is released (`sdk/src/jars_lock.h`).
- **At most 96 icons;** the one shown longest ago makes room. What was shown is only written along
  with a new icon. After each check of the folders, the icons of programs that aren't in the list go.
  Those of a card belong to its identity, so they stay while it is out or another one is in.
- **Memory:** 40 bytes per icon, at most 3.8 KB, whether Apps is open or not. Pictures are in this
  cache's memory only from their decoding to their writing. The writer holds a stack of 16 KB and a
  buffer of 12 KB until it is done.

The image prints "apps: 8 icons read from their jars", "ui: 1 Java icons read" and, after a
write, "jars: icons kept: 9, 24512 bytes, 60 ms (0)": how many, the file's size, the time and the
error.

Starting a jar while another runs asks "Stop the program?". Choosing the running jar brings its
screen back. The switcher shows the running suite's `MIDlet-Name`.

### Tests

| Test | What it covers |
|---|---|
| `test/host/java/test_midp.py` | the MIDP classes on the JDK: graphics, PNG, layers, stores, key sets, vendor APIs, files, a whole MIDlet against a golden |
| ctest `java.*` | the C side: key scan, JPEG, natives with arrays that move at every allocation, frame, blending, shapes, spans, heap choice, javad's start and stop with a stub VM |
| ctest `apps.java_uninstall` | finding and naming the jars; what an uninstall deletes, keeps and reports |
| ctest `apps.jarinst` | installing: folders and file names, replacing, jars that can't be installed, several, and every call that changes the disk failing, alone and with all after it |
| ctest `ui.files_install.*` | Install in Files: the place, the questions, replacing a running program, errors, several |
| ctest `apps.jars` | the list: there at once after a start, names from manifests after it and each read once, every kind of change, damaged files, cards that change or go, folders that can't be read |
| ctest `apps.jar_icons` | the kept icons: there after a start without a jar being read, one write for many, changed jars and `.jad`s, every byte of the table damaged, cut files, an old version, no room, a read-only drive, the oldest of 97 going, uninstalled programs, cards |
| ctest `ui.apps.*` | the list with FW89's apps, options, information, uninstalling, the card pulled |
| ctest `ui.j2me_output.*` | the output screen of a CLDC program while it runs and after its end, and the question before another one starts, with javad and a model of the VM |
| ctest `java.test_nano` | the Nano package's port on the PC: record stores and snapshots with cuts and a full drive, what goes to the phone and to the card, long addresses |
| `test/emu/java_test.py` | a CLDC program and MIDlets on the phone, failures and stops, opening from Files, key sets, scaling, a flood of frames that END still leaves, how a form and a menu open; `--nojit` for the interpreter alone |
| `test/emu/java_kill_test.py` | a MIDlet that never yields, closed from the switcher again and again: each stop takes about 1.1 s, the free heap comes back, a stuck run is reported; Uninstall of such a program, cancelled and not |
| `test/emu/files_install_test.py` | Install in Files on the phone: onto the card, a new version with the saved data kept, the card pulled during the copy, several onto the phone |
| `test/emu/java_hidden_test.py` | a minimized MIDlet, running on or paused |
| `test/emu/java_icons_test.py` | the kept icons in Apps and the main menu: no jar is read at the second opening or after a restart, a replaced jar, deleted programs; the list's icons against goldens |
| `test/emu/apps_list_test.py` | Apps' first frame after a start, changes with Apps open, the card out and in, damaged list files; `--bench` times the opening, also the first after a restart |
| `java_bench.py`, `java_m3g.py`, `java_math.py`, `midi_test.py` | "Speed", "M3G", "Doubles", "Sound" |

## Open items

- `Math` has no `asin`, `acos`, `atan`, `atan2`, `exp`, `log` or `pow`, as in CLDC 1.1. The VM has
  fdlibm's inverse functions (`jvm_fplib_*`), without natives for them.
- Networking, WAV playback, GIF and BMP images, MascotCapsule.
- The compiler's CSE and monitor faults ("The dynamic compiler"), and Jazelle on a phone.
- A data abort in the VM stops the phone. One was seen in the emulator during GC marking
  (`JVMOopDesc::klass`, address 0x77f) at the start of AMF Xtreme Bowling, and not again in repeated
  launches. 3D Golden Warrior stopped on its loading bar three times without a logged fault. Neither
  cause is known.
- Full stack traces for the VM's own `NullPointerException`s.
