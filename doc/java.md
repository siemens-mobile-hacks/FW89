# Java on FW89 (J2ME)

FW89 runs Java programs on the phone: phoneME's CLDC HotSpot VM (CLDC 1.1) through its
javacall porting layer, as D16 asked, and on top of it **FW89's own MIDP 2.0**, written in
Java: LCDUI with the game package, record stores and a MIDlet launcher. A CLDC program's
output goes to the screen and the console; a MIDlet draws on the phone's display and takes its
keys.

## Licence (the facts, checked in the source)

- The source is `third_party/phoneme`: [magicus/phoneME](https://github.com/magicus/phoneME), a
  git conversion of Sun's java.net `phoneme~svn` repository, commit `5a13f65`
  ([PROVENANCE](../third_party/j2me/PROVENANCE)).
- **It is GPL-2.0-only.** `legal/license.txt` is GPLv2 with no "or any later version" and no
  Classpath exception. Sun's "Assembly Exception" covers only Sun's own binary modules.
- So an image with the VM is a GPL-2.0 work. **The owner's decisions ([D61](decisions.md)):
  "for now just ship it in the image" (2026-12-09) and "every build should include phoneme"
  (2026-12-10).** Every image has the VM and is GPL-2.0 as a whole; About > Licenses says so.
  FW89's own code stays MIT. There is no build without the VM (D66).

## What is in the tree

| Piece | Where | State |
|---|---|---|
| phoneME (CLDC VM, CLDC class library, PCSL, preverifier) | `third_party/phoneme` (submodule) | pinned, with sixteen build patches (`third_party/j2me/patches`) |
| FW89's build of it | `tools/java/build_phoneme.py` | cross-builds for ARM against NuttX's headers; the VM interprets and compiles often-run methods to ARM code (its dynamic compiler, "Speed"), its class library is ROMized |
| FW89's MIDP 2.0 | `services/java/midp/src` (193 sources: MIDP 2.0, the Siemens API, JSR-75, the classes of JSR-135 and WMA; [java-siemens-api.md](java-siemens-api.md)), `tools/java/build_midp.py` → `/rom/midp20.jar` (578 KiB, M3G's classes 167 KiB of it; in the image, D68) | runs on the phone |
| M3G (JSR-184) | `services/java/midp/src/javax/microedition/m3g` (the 30 classes), `services/java/src/m3g.c` and `m3g_kni.c` (the renderer and its natives), D81 | runs on the phone ("M3G") |
| The VM's host | `services/java`: `vm.c` (the `JVMSPI_*` contract, the slave-mode loop), `javacall.c`, `midp.c` (the MIDP natives), `javad.c` (the daemon on the bus), `frame.c` | runs programs, again in the same boot |
| The SDK | `fw89/java.h` (SDK 0.8, the stuck state 0.14, a suite's options 0.15, shown or minimized 0.16): run, stop, status, output, key, frame, shown; `FW89_EV_JAVA` | in every image; without the VM (host builds) the calls fail with -ENOENT |
| The app | `apps/j2me` ("Java"): the games in the `Java` folders of the phone and the card (a folder per game) and in the stock firmware's folders; a CLDC program's output; a MIDlet's full-screen frame. Files opens a jar anywhere else (the card, any folder) here: it runs with the `.jad` beside it, and Back from its screen returns to Files | in every image, after the browser in the menu |
| Tests | `test/java/*.jar` with `.jad` (`tools/java/build_midlets.py`); `test/host/java` (the host test with a golden); `test/emu/java_test.py`, `test/emu/java_kill_test.py`, `test/emu/java_hidden_test.py`, `test/emu/java_math.py` (math.jar: doubles and floats against the JDK); M3G: `test_m3g`, `test_m3g_java.py`, `test/emu/java_m3g.py` | on the phone and on the host |

## What runs (EL71 and S75 in the emulator, debug images)

- **CLDC programs:** `fw89 java run hello-cldc.jar HelloCLDC` prints its lines
  (`HelloCLDC: sum 599994 in 440 ms`, the properties, `free ... after gc`, `exit 0`); it allocates
  about ten heaps' worth of garbage, so the collector runs several times, and it can be started
  again in the same boot.
- **MIDlets** (a jar with `MIDlet-1` in its manifest, started by `fw89 j2me run JAR` or from the
  Java app): `hello.jar` (a Canvas with text that counts its keys), `forms.jar` (a Form with its
  items and a TextBox), `rms.jar` (a record store that survives a restart), `game.jar` (a
  GameCanvas whose square the game actions move), `keys.jar` (a game written for the Siemens
  key codes, which gets them), `nokia.jar` (a FullCanvas drawn through Nokia's
  DirectGraphics, which gets Nokia's codes), `suppress.jar` (a GameCanvas that suppresses key
  events and answers its "Enable sound?" with the soft keys) and `serial.jar` (frames driven by
  `repaint()` and `callSerially()`, as JBenchmark). The screen is the MIDlet's pixels, every key is the
  MIDlet's, and the End key leaves it (which ends it).
- **Games written for other phones:** see "Games" below.
- **The host test**, `python3 test/host/java/test_midp.py`: fonts, graphics, the PNG decoder,
  transforms, game layers, record stores, the manifest and jar readers, the key map, the MIDP 2.0
  extras, JSR-75 files, the Siemens API, the key sets and their choice, Nokia's DirectGraphics
  and the other vendor classes, and a whole MIDlet against
  `test/host/java/golden/hello.png` (211 checks). ctest `java.test_keyscan` runs javad's
  scan of a suite's classes (`keyscan.c`) on jars it makes; ctest `java.test_jpeg` its JPEG
  decoder (`jpeg.c`) on `test/host/java/data`. ctest `java.test_natives` runs the natives'
  sources (`midp.c`, `gfx_kni.c`, `m3g_kni.c`) on a KNI (`test/host/java/kni`) whose arrays move
  at every allocation on the Java heap. ctest `java.test_javad` runs
  javad's startup, immediate relaunch and stop of a MIDlet on lib/bus with a stub VM.
  Startup returns after opening the endpoint and reports an occupied queue immediately.
  On stop, the answer comes once the MIDlet has
  ended, not after `JAVA_MIDLET_STOP_MS`; then `javad_stop()` ends javad, and none of its
  queues are left in `/dev/mqueue` (it refuses while a run exists, whose VM uses them).
- **The kill test**, `test/emu/java_kill_test.py --board B` (about a minute): once the phone
  has registered, `spin.jar`, whose thread and `destroyApp()` compute without end, is closed
  from the switcher six times. Each stop takes 1.06–1.12 s by the phone's clock, and from the
  second on the free heap is the first's (within a few bytes) with telephony up (EL71:
  12 894 208 bytes free, largest block 12.82 MB; S75: 12 740 272 and 12.42 MB; S68:
  13 016 488 and 12.70 MB; these historical figures predate D88, which frees the frame after close), and the next
  MIDlet would get the heap it got before the runs (`fw89 free`, 6 MiB on all three: the heap
  in one block, the 1.5 MiB reserve free anywhere). `hello.jar` then shows its
  own screen (`goldens/java-hello.png`). A run that does not take its stop (the debug images'
  file `/data/fw89var/java/hang`) is reported stuck, Java says so instead of starting another, and
  once it has ended `hello.jar` runs again.

## What does not run, and why

The [EL71 class inventory](java-missing-classes.md) lists missing names by
package, explains which services they depend on and distinguishes classes
supplied by a suite from those it expects the firmware to provide.

- **Stock Siemens jars** (test inputs in `tmp/` only: third-party copyrights, never committed;
  the EL71's six in `/Applications` and 26 from the S75 firmware, EL71 debug image in the
  emulator, 15 s each, after the Siemens API and JSR-75: [java-siemens-api.md](java-siemens-api.md)).
  The EL71's draw their screens: Blog2Go (its welcome), Brick Challenge (its splash), Download
  Assistant (its home screen), Mobipocket Reader (its "Getting started"), NY Nights (its logo),
  PhotoEditor (its menu, an `XList`). Of the S75's, both dictionaries, DocViewer and MobileZip
  (the files of `0:/`), PDFViewer, both mobile maps, Opera Mini (its start page), MicroReader
  (its message for a missing readme), Actraiser, Bubble Trouble, Durak and Solitaire (their
  menus or titles), Anakonda, Aztec Warrior, Handy Luder, MinesS55 and Marble Madness (their
  logos or loading screens) draw and are stopped by `fw89 java stop`. Real Football, 2005 Real
  Football, Chess Master, 3D Pool and Solitaire 2, which never answered a stop (a loop that
  never waits), now stop in 1.05–1.13 s each (below), the free heap back where it was. Chess
  Master (the S75's and the S68's) hung at its start in FW89's record stores (below); it now
  reaches its "Enable Sound?" question, and since FW89 stopped suppressing its keys it
  answers it and plays (it makes a `GameCanvas(true)` and reads every key, the joystick too,
  in `keyPressed`, as the stock S68 delivers them: [java-siemens-keys.md](java-siemens-keys.md)).
  Super Stack Attack and Vijay Singh Pro Golf play with FW89's M3G ("M3G" below; "The
  phones' own MIDlets" below has the content sets of the S68, E71, EL71, S75 and SL75).
  AMF Xtreme Bowling has no `MIDlet-1`. Sound, vibration, networking and messaging do nothing or
  fail cleanly (below).
  **Three ways a MIDlet had of stopping the phone are closed** (each with a jar of FW89's own
  in the emulator test): a wake-up while the event loop waits unblocked the waiting thread
  twice and corrupted the VM's list of blocked threads (Actraiser, Bubble Trouble, Solitaire);
  a method that is in no class of the jar was read as a NULL pointer in the VM (Handy Luder,
  MinesS55: both call MIDP 1.0's `Graphics.setColor(int, int, int)`, which is there now);
  and a MIDlet that never waits starved powerd, which switched the phone off after ten
  seconds (Real Football). The first was FW89's (`JVMSPI_CheckEvents` walked the list of
  blocked threads again after its wait), the second phoneME's (patch 0006), the third the
  VM's priority (`JAVA_VM_PRIORITY`).
- **Networking** (`javax.microedition.io`, HTTP, sockets): the ROM has MIDP 2.0's interfaces
  (phoneME patch 0009: most stock jars name `HttpConnection`); opening `http:` fails with
  `ConnectionNotFoundException`, and `socket:` with the IOException of the VM's CLDC socket
  natives, stubs that fail every open. phoneME's own network stack is not built.
- **Sound and vibration** (`javax.microedition.media`, `com.siemens.mp.game.Sound`, Nokia's
  `Sound`, Samsung's `AudioClip`, `Display.vibrate`): MIDI and tone sequences play through the
  DSP's synth ("Sound" below); single tones play through audiod's tone request (the Siemens and
  MIDP `playTone`, Nokia's `Sound(freq, ms)`). WAV, MP3, AMR and MMF players are silent and
  vibration does nothing (no vibrator driver). A game never fails for it: a silent player
  reports that it starts and ends as a real one would, and a locator of a resource the jar does
  not have fails as on the phones. The backlight requests (`Light.setLightOn`, Siemens effects)
  reach powerd. [java-siemens-api.md](java-siemens-api.md) lists what else does nothing.
- **Classes of the VM's own packages cannot come from a jar:** the VM lets `java.*`,
  `com.sun.cldc.*` and `javax.microedition.io` come from its ROM only. CLDC ships ISO8859-1
  alone; phoneME patch 0011 adds UTF-8 (`"UTF-8"` and `"UTF8"`) to the ROM's converters for
  `String(byte[], String)`, `getBytes(String)` and the stream readers and writers. FW89's own
  classes decode UTF-8 themselves (`fw89.midp.Utf8`). FW89's sources of
  `javax.microedition.io` and `com.sun.cldc.io` are for javac and the host test only;
  `build_midp.py` leaves them out of `midp20.jar`. Protocols come through the VM's fallback
  package `fw89` (`fw89.j2me.file.Protocol` for JSR-75's `file:`).
- **Stopping a program that never yields** ([decisions.md](decisions.md) D72): the
  interpreter checks the VM's tick at every branch, and on a tick it gives the slave-mode loop
  back, where a stop is taken. The tick's thread (`javacall.c`) used to be made without
  attributes, and NuttX gives such a thread its creator's priority: the VM's 50, with no time
  slicing, so it never ran while a Java thread computed, and such a run never saw a stop. It
  has its own priority now, `JAVA_TICK_PRIORITY` (51, above the VM, below everything else).
  A stop (`JAVA_REQ_STOP`, the switcher's close, Stop in Java, `fw89 java stop`) goes in
  steps, each on javad's clock while javad keeps answering other requests:
  1. a MIDlet gets its `destroyApp()` (the exit event) for `JAVA_MIDLET_STOP_MS` (1 s);
  2. then the VM is stopped at its next time slice (`JVM_Stop()`, below), within
     `JAVA_VM_STOP_MS` (2 s); a CLDC program starts here;
  3. a run still not ended then (only native code that does not return keeps the VM from its
     next slice) is **stuck**: the stop is answered `-ETIMEDOUT`, the status is
     `FW89_JAVA_STUCK`, and every run is refused (`-EBUSY`) until it ends or the phone
     restarts. Java shows "The last program did not stop…" instead of a screen.
- **Exhausted Java heap.** The host lets phoneME throw `OutOfMemoryError` in the requesting
  thread unless the last thread can abort the VM. Requesting a retry without freeing memory
  left Brick Challenge collecting the same objects indefinitely on the EL71's 3 MiB heap.
  The VM never returned to the host to process a stop. The cable test checks its final state
  after the stop reply, including when `destroyApp()` timed out.
- The VM runs below every other thread (SCHED_FIFO priority 50, the rest have 100), so a loop
  that only computes cannot stop the phone either: at the same priority as the rest a stock
  game (Real Football) starved powerd, which switched the phone off after ten seconds.
  `test/java/busy.jar` and `spin.jar` are the test cases. The files a MIDlet left open are
  closed when its run ends (`midp_files_close()`), and a run's frame buffer is made before
  its VM starts, where the heap still has room for it.
- **A killed MIDlet's screen stayed** (S68, the owner's report: Chess Master hung, was killed
  from the task manager, and every MIDlet started afterwards showed its screen). The kill's
  stop timed out after 2 s while the VM still ran, so the next start was refused (`-EBUSY`),
  and Java pushed the MIDlet screen anyway, which showed the frame buffer: the last run's
  picture. Java now shows a MIDlet's screen only for a run it started, waits for a stop in
  progress before it starts the next one ("Asking the program to stop"), and the console's
  `fw89 j2me run` no longer touches Java's state when a run is going on.
- **Chess Master's start hung in FW89's record stores:** its saved-game loop walks a
  `RecordEnumeration` with `nextRecordId()` and waits for `InvalidRecordIDException` at the
  end. FW89's `nextRecordId()` and `previousRecordId()` returned the current record without
  moving on, so the loop never ended. They move and throw as MIDP 2.0 says now (the host test
  checks both). On the S68 (stock jar, emulator) the game then asks "Enable Sound?". Its
  softkeys did nothing then: it waits for the Siemens key codes (-1 and -4 for the softkeys,
  -26 for the centre key, -59 to -62 for the arrows). A suite like it now gets them (D73,
  "Key codes" in [java-vendor-api.md](java-vendor-api.md)).
- **A forced stop no longer stops the phone.** A stop the program does not answer itself (a
  CLDC program, a MIDlet whose `destroyApp()` does not end it) is the VM's `JVM_Stop()`, which
  phoneME means for native code: inside a time slice, where it switches back to the C stack
  frame the slice saved. FW89 runs the VM in slave mode and asked for it between slices, from
  its own loop, after that frame was gone: the next return jumped to whatever the stack held
  there, a mutex's address or 0, and NuttX stopped the phone ("Syscall from 0xa8000634", the
  mutex's "no holder" word read as an instruction). `stop_vm()` in `services/java/src/vm.c`
  clears the saved stack pointer first, which is the VM's own stop for "no thread has run":
  the threads end, `JVM_Stop()` returns, and the loop goes on to `JVM_CleanUp()`. The run
  reports "failed -4" (`-EINTR`), as stopped runs did. Back from a CLDC program's output
  while it runs, or a MIDlet replaced through the stop question, reached it.
- **A fatal VM error ends the MIDlet, the phone goes on.** The VM reports what it cannot
  recover from ("Internal Error", `ShouldNotReachHere()`) and hits its `BREAKPOINT`, a
  supervisor call NuttX has no rule for: that stopped the phone. The build now sends every
  `BREAKPOINT` to FW89 (`jvm_fw89_fatal()` in `services/java/src/vm.c`, phoneME patch 0007),
  which ends the thread the VM runs on: the run is "failed -5", its output ends with
  `VM fatal error: breakpoint`, and the heap and the classes are freed afterwards (if that
  fails too, they stay until the phone restarts). No jar is known to reach this report (the
  VM turns a damaged jar or class into a Java error); the emulator test reaches it through a
  switch of debug images: a file `/data/fw89var/java/fatal` makes the next run report one.
  **Not covered:** a wrong pointer in the VM or the interpreter (a data abort: NuttX stops
  the phone for every task's, there is no signal for it in this configuration), and what the
  VM's own asserts would catch, which the build has off.
- **Speed:** the VM's dynamic compiler turns often-run methods into ARM code in the Java heap
  (`/data/fw89var/java/nojit` turns it off); drawing and PNG decoding are native ("Speed" below).
  `HelloCLDC`'s 200 000 iterations took about 440 ms interpreted.
- **Sizes:** the Java heap is 1 MiB for a CLDC program and normally 3–6 MiB for a MIDlet suite,
  with a 2 MiB fallback (1.5 MiB on the 8 MiB SGOLD phones, "MIDlet heap on the S66"). The VM's
  thread has a 320 KiB native stack; the VM makes the EL71 debug image about 0.9 MB larger.

### MIDlet heap on the S66

The S66 has 8 MiB of SDRAM. Its RAM-boot image (3.3 MiB) is loaded into it, so 3.1 MiB was free
when Java started (`javad: no MIDlet heap: free 3222552 largest 3202792`): less than the 2 MiB
floor plus the 1.5 MiB native reserve, and every MIDlet failed with "Not enough memory to start
Java". On the SGOLD phones (`FW89_SGOLD_FULL`) the native reserve is 1 MiB and the floor 1.5 MiB,
tried after 2 MiB (D68: proposed, then the owner's decision once measured, below). The stock
S66's VM, the same phoneME family, has a 1500 KiB heap: its `HeapCapacity` variable (0xA8725668
in the S66 firmware, named in the VM's option table) holds 0x177000 after boot, read in the
emulator.

Every build logs the choice when a MIDlet starts, `javad: MIDlet heap N bytes, native free F
largest L`, and at its end `javad: native free low N`, the least native memory free seen during
the run: sampled every 250 ms and whenever javad holds a large buffer of the run's (a PNG's or a
jar entry's inflate buffer, a JPEG decoder, a MIDI copy), which the samples alone miss.

**Measured (2026-12-17, S66 emulator, the Cingular control's copy with three corpus games added
to its FFS, the branch with the S66's ARM synth merged).** Each game played about a minute
with keys, its commands' menu opened once:

| | heap chosen | native free after the VM starts | lowest native free, peak use |
|---|---:|---:|---|
| RAM boot | 2 MiB | 1,010,456-1,017,624 | |
| flash image | 3 MiB | 1,184,528-1,187,368 | |
| Rayman Raving Rabbits (corpus), RAM / flash | | | 833,776 / 1,004,608: 180 KB |
| PhotoEditor (stock), RAM | | | 890,064: 125 KB |
| Age of Empires 3 (corpus), RAM / flash | | | 899,664 / 1,070,504: 117 KB |
| Worms (stock), RAM | | | 951,856: 58 KB |
| OceanBattle (stock), RAM | | | 965,320: 50 KB |
| Siemens 3D Rally (stock), RAM | | | 1,010,856: 3 KB |
| test/java's midi.jar, Fit-scaled 96x65 canvas, RAM / flash | | | 1,002,552 / 1,167,240: 20 KB |

The peak is the PNG decode's buffer (a 132x176 RGBA image is about 93 KB). 180 KB is 18 % of
the reserve, far from the 75 % at which the heap was to be capped at the stock's 1500 KiB: the
sizing stays. Not measured: the card (the emulated S66 has no card controller); sound, since
Java's MIDI goes to audiod's DSP synth, which the S66 lacks (`javad: MIDI refused (-138)`,
`-ENOTSUP`; the S66 branch's ARM synth plays MIDI files in the media player only; its state is
2.2 KB and a game's tune tens of KB, which would not change the outcome); the other SGOLD
phones (the same code and 8 MiB; not set up in the emulator here).

**Out of native memory during a game (EL71 debug, `fw89 heap leave KIB` holds native memory
until about KIB are free):** with 26 KB free Rayman went on for a minute of keys and the commands'
menu; with 34 KB free the MIDI MIDlet's first play was refused (`javad: MIDI refused (-12)`,
silent) and every later step ran, the MIDlet ending normally; a PNG the native decoder can't
take is decoded in Java instead (`fw89.midp.Png`). With telephony on, the same exhaustion stopped
the phone in the GPRS stack (an allocation of osmocom's `gprs_llc_prim_alloc` not checked, on
fw89_main), outside Java: the reserve is what keeps the other services' memory.

### MIDlet heap after video playback

A RAM boot shares memory with the firmware. Video may leave enough free bytes in
total but split the largest hole. Use `fw89 free` for an estimate before launch.
The log reports the chosen capacity after the VM starts.

The final check runs on the VM thread, after its 320 KiB native stack and the
MIDlet frame have been allocated. Try whole MiB from 6 down through 3. Only if
none fits, try 2 MiB under the same reserve rules. Larger games can exhaust this
smaller heap.
For each candidate, probe one block with an additional 16 KiB for phoneME's 8 KiB
marking stack, alignment and startup overhead. While holding it, check that a
separate block can fit the mark bitmap and slice table (allow 1/16 of capacity).
The 1.5 MiB native reserve (D68) includes the thread stack and those allocations.
The two chunks follow phoneME's `ObjectHeap::adjust_heap_size` and PCSL's
`pcsl_mem_allocate_chunk` in `pcsl/memory/heap/pcsl_chunkheap.c`.

If even 2 MiB fails, javad reports the free bytes and largest hole, returns
`-ENOMEM` and tells the user to close other apps. The next launch probes again.
The probe is an estimate. A concurrent allocation can still change the layout
before PCSL allocates the real chunks.

On an emulated EL71 cable boot with the firmware resident in RAM, the original
build (ce611d92) had 5.40 MB free after Back but only 2.37 MB in its largest
block. End kept the decoder open. Both Wappo2 and JBenchmark failed to start.
With the decoder released on hide, the retained picture allocated first and
the fallback enabled, both suites ran after either key in four separate boots.
The largest free block just before launch was 4.11 MB after Back. These are
emulator measurements. A different card or running services can change them.

## System properties

The values a MIDlet reads with `System.getProperty` come from `JVMSPI_GetSystemProperty`
(`services/java/src/vm.c`); [java-siemens-api.md](java-siemens-api.md) lists them all. Four of
them follow an owner decision of 2026-12-17 (D68), made on a static scan of 5,776 MIDlets:

- **`microedition.platform` stays `FW89 (phoneME CLDC HotSpot)`,** and never changes once
  shipped: Mobipocket Reader derives the DRM device id its books are bound to from it. The
  string has no `SIE`, `-`, `/` or `j2me` in it, so every vendor check takes its generic branch,
  which agrees with the key set FW89's scan chose. No game in the scan breaks with it.
- **A suite can have the phone's own string,** `SIE-<model>/<version>` (`SIE-EL71/45`,
  `SIE-S75/52`, `SIE-S66/54`…), as the stock phones give it: its "Phone name" option set to
  Siemens (the MIDlet's options in the Java list; `fw89 j2me platform NAME siemens`;
  `platform=` in its options file), or, with the option on "As the game asks", a
  `FW89-Platform: siemens` property in its manifest or `.jad`, as `FW89-Keys` names a key set.
  `fw89.midp.Midp` asks for it (`Native.siemensPlatform`) before the MIDlet's class loads and
  prints the string the run got (`MIDP: platform …`). For MobileRadio, which takes a debug key
  mapping without a Siemens string, and the book readers that start in `a:\` on x65/x75.
- **`com.siemens.OSVersion` is the phone's stock version for every suite** (`45` on the EL71),
  from the newest stock firmware of each of the 20 phones (`services/java/src/stock_version.h`,
  `0` on a phone that matches no board). Null made 11 jars stop at start: MicroReader (9 builds)
  and Slovarik (2) call `Integer.parseInt` on it unguarded. MicroReader 1.4 failed with
  `NumberFormatException` on the S75 image without it and starts on the EL71 with it
  (emulator, 2026-12-17).
- **Bombus and its mods get the Siemens key set** (`Keys.knownSiemens`: MIDlet-1 class
  `midlet.Bombus` or `midlet.BombusMod`, vendor `Evgs…`): with OSVersion set they build
  `SIE-<platform>/<OSVersion>` and take their Siemens key profile, whose back key is -4, the
  right soft key of the Siemens set but RIGHT of the Nokia set that seven of their 15 builds
  are scanned to. A `FW89-Keys` property still wins.
- **`microedition.encoding` is `ISO8859_1`,** the stock's spelling (was `ISO8859-1`). Both
  spellings reach the same converter, and no MIDlet compares the value; phoneME's ISO 8859-1
  fast path takes only `ISO8859_1`. Measured with `bench.jar`'s `bytes-*` lines (2,000
  `new String(byte[])` and `getBytes()` round trips of 64 bytes, EL71, default timing, two runs
  each): the default encoding 320-330 ms before and 310 ms after (no real change: the default
  conversion already took the fast path), but a suite that passes the property's value, as
  Pioo does (`new String(b, System.getProperty("microedition.encoding"))`), 710 ms with
  `ISO8859-1` and 310 ms with `ISO8859_1`.
- **`microedition.locale` stays `en-US`** (stock: `en`). Every reader in the scan falls back to
  English for either; the longer value is the safer one for `substring(3,5)`.

`java_test.py` checks the CLDC program's `encoding ISO8859_1 locale en-US OSVersion NN` and the
platform string with the option on Siemens and on automatic.

## Sound

MIDI is played the way the stock phones play it: by the DSP's synth, with the stock instrument
bank (D75, [audiod.md](audiod.md) "MIDI"); on the SGOLD phones (S65, S66) by the 0602's synth
with the Siemens bank bundled at build time (every S65/S66 image has it, D118), with the same
API behaviour ([audiod.md](audiod.md) "SGOLD (S65/S66)").
`fw89.midp.MidiSound` is the one engine every API
goes through:

- **MMAPI** (`javax.microedition.media`, and the Siemens copy in `com.siemens.mp.media`):
  `Manager.createPlayer` of a stream, of a resource locator (`"x.mid"`, `"/x.mid"`,
  `"resource:/x.mid"`) or of a file (`file:///0:/x.mid`) gives a playing player when the data
  is an SMF, whatever content type the game names (games write `audio/x-midi`, `audio/mid` or
  nothing); `device://tone` and `audio/x-tone-seq` data play tone sequences (`ToneControl`,
  converted to an SMF by `lib/midi`'s `midi_from_tones`). `setLoopCount`, `VolumeControl`
  (level and mute), `setMediaTime`, `getMediaTime` and `getDuration` work; listeners hear
  `STARTED`, `END_OF_MEDIA` (at the end of each loop, as MMAPI says) and `STOPPED`, on the event
  loop's thread. Other types stay silent players: their `END_OF_MEDIA` comes after about a second
  (after the sound's length for a MIDI sound that could not start), so that a game which repeats
  its music from the listener does not keep the CPU busy.
- The standard MMAPI `Manager.createPlayer(DataSource)` connects the source
  and takes its first `SourceStream`. An empty source type falls back to the
  stream's `ContentDescriptor`. The existing stream reader buffers MIDI or
  tone data while the source is started. The manager stops the source and
  disconnects before returning the player, including cleanup on read errors.
  There is no live streaming or track selection.
- Standard players share `Manager.getSystemTimeBase()`, in microseconds at
  millisecond resolution. Once realized and stopped, players accept this clock
  or `null` to restore the default. A custom clock raises `MediaException`
  because the synth cannot follow an external time base.
- **Siemens** `Melody` (from `MelodyComposer`) is converted to a tone sequence, its repeats
  unrolled (up to 2000 notes; one that repeats for ever from its start loops).
- **Samsung** `AudioClip` and **Nokia** `Sound(byte[], type)` play data that is an SMF, whatever
  type they are given; `play(0)` of a Nokia sound loops for ever, and its listener hears
  `SOUND_STOPPED` at the end.

**One sound at a time.** javad sends the SMF to audiod (`AUDIOD_REQ_MIDI`), which copies it and
plays it as its current track, in place of the music. A sound that starts takes the synth from
the one playing; that player hears `STOPPED` (a `Sound`, `SOUND_STOPPED`). A watcher thread
polls audiod every 100 ms while a sound plays, for the end, the loops and a take-over. Playing a
sound again restarts it. The track a MIDlet left playing stops when its run ends.

**Natives** (`Native.midiPlay`, `midiStatus`, `midiStop`, `midiLevel`, `midiDuration`) are a
block of their own at the end of `services/java/src/midp.c`. javad logs a run's first MIDI play
("javad: MIDI played, N bytes") and first refusal ("javad: MIDI refused (-E)"), which
`test/emu/java_corpus.py`'s logs are counted by.

**Corpus** (base sample, 231 jars, EL71 with the stock bank, 2026-12-11): 45 jars played MIDI
(none was refused). Against the run before (D74's), two jars work that didn't and nine that worked
don't: seven end "failed -4" and one stays black because the DSP wedged at a MIDI start
([hw/dsp-midi.md](hw/dsp-midi.md), open questions; 5 runs wedged, the rest are later jars of the
same batch). Backgammon's `NullPointerException`, thrown in the game's own class, was in the run
before too; only the classification changed, because the game ended just under the 19 s it
needs to count as working.

**Tests:** `test/emu/midi_test.py` runs `test/java/midi.jar` (`test/java/midlets/midi`: every
step above with its events) and checks that the capture sounds; `test/emu/sgold_java_midi.py`
does the same on the S66 or S65 (through the DSP synth),
started from the UI.

## Record stores

A suite's stores (`javax.microedition.rms`) are files in `/data/fw89var/java/rms/<suite>/`, one per
store: a 12-byte header (the magic `RSDB`, format 1, the lowest next id), then entries of an id, a
length and the record's bytes, all big-endian.

- **The file is a log.** `addRecord`, `setRecord` and `deleteRecord` each append one entry; the last
  entry of an id counts, and one with a negative id deletes it. A power cut or a full flash at any
  byte leaves the store as it was before the change or after it: opening it drops an entry cut
  short. sieffs writes a file's size at a flush or its close, so changes to a store that is still
  open when the power goes are lost whole. FW89's versions before 2026-12-22 negated a deleted
  entry's id in place; their files read the same way.
- **Compaction** writes the live entries to `<file>.tmp`, renames the store to `<file>.bak`, the new
  file into its place and removes the backup. It runs when a store closes with at least as many
  replaced bytes as live ones, and while it is open once the replaced ones exceed the live ones by
  32 KiB. When it fails, the old file stays in use. The next run finishes what a power cut left.
- **File names.** `/data` folds case and refuses some characters. A store name in small letters is
  its file's: `scores.db`. Others end in `.dbe`: small letters, `#xx` for a character no file name
  takes, and `%` with a hexadecimal mask of the capitals' places (`Save/1` is `save#2f1%1.dbe`).
  Files the older versions named (`Save.db`) are renamed at a run's first use of the stores; one
  that cannot be renamed stays in use under its old name.
- A store closes with as many `closeRecordStore()` calls as it had openers. `getSizeAvailable()` is
  what `/data` has free, at most 1 MiB.

`test/host/java/javax/microedition/rms/StoreTest.java` cuts each change and a compaction at every
byte, and fills the flash at every byte.

## Games

Games written for J2ME phones of 2003-2007 (Siemens, Nokia, Sony Ericsson, Samsung, Motorola),
run end to end in the emulator by `test/emu/java_corpus.py`. The jars are not in the tree: they
come from the owner's archives in `/workspace`, deduplicated by SHA-256, and the lists, results
and screenshots stay in `tmp/java-corpus/` (names and hashes only).

Exclude `bsReader` from the compatibility corpus and API gap reports.
The indexer skips that MIDlet name and filename. Run lists use the exact
filename, ignoring case. Existing results stay on disk and summaries skip
excluded rows.

**Method.** Each jar goes onto a card image, `fw89 j2me open` starts it on a debug image, and
the harness takes screenshots at 3, 3.7, 10 and 20 s: after the first it presses the left
soft key, the centre key and 5, after the third the four arrows, 2, 8, 5, the centre key, the
left soft key and 1. A screen is drawn when under 97% of it is one colour. A run is one of:
**draws+animates** (the 3 and 3.7 s screens differ), **draws+responds** (a later screen
differs), **draws only** (one still picture), **black** (no drawn screen in 20 s) or
**exception** (the MIDlet ended early with one, or printed one and drew nothing). The first
two count as working. The console's first exceptions are kept as the run's detail. Six
emulators run shards of a list in parallel (`java_corpus.py run LIST --board B --shard
K/N`).

**Samples.** *base*: 231 jars, a stratified sample of the corpus (game folders of the Samsung
X100 disc, Siemens collections, Nokia/SE/Motorola jars, firmware dumps' preinstalled apps).
*fresh*: 230 other jars, drawn later with another seed and never looked at while fixing: run
on the round 3 build, its failures rerun on the final one, to check that the fixes were not
tuned to the first sample. *S75*: the 50 jars of *base* written
for 132x176 Siemens phones, on the S75 (whose screen is theirs).

| EL71, base sample | baseline | key sets, vendor APIs | callbacks, .jad, MIDP gaps | old switches, UTF-8 |
|---|---|---|---|---|
| draws+responds | 88 | 130 | 138 | 139 |
| draws+animates | 23 | 46 | 47 | 50 |
| draws only | 10 | 5 | 3 | 4 |
| black | 6 | 9 | 11 | 11 |
| exception | 104 | 41 | 32 | 27 |
| **working** | **111 (48%)** | **176 (76%)** | **185 (80%)** | **189 (82%)** |

JPEG and Siemens PIM came after the last base run; rerun on the jars they concern, they moved
three more to working (MinigolfBT, stripblackjack, a Super Bomberman): **192 of 231 (83%)** on
the final build.

| EL71, fresh sample (230) | round 3 build | final build |
|---|---|---|
| draws+responds | 121 | 124 |
| draws+animates | 58 | 60 |
| draws only | 9 | 9 |
| black | 21 | 20 |
| exception | 21 | 17 |
| **working** | **179 (78%)** | **184 (80%)** |

The fresh sample works about as often as the base one, so the fixes were not tuned to it. The final build (its failures rerun) adds arkanoid and CardGame (a
class named as a path), Super Bomberman (Siemens PIM), David Ginola Football (JPEG) and
HighwayRacer (a slow start, now under 20 s). Its remaining exceptions: M3G (5),
NullPointerExceptions with no known cause (4), the network (2), two jars that were never
preverified (no StackMap: CLDC 1.1 refuses them, "Inconsistent or missing stackmap"), a
Siemens SX1 (Symbian) game, a jar with no `MIDlet-1` anywhere, a text editor's
`AbstractMethodError` and a download tool's file path. 20 jars stay black, more than in the
base sample, and 9 draw one still picture.

**S75** (the 50 jars of *base* for 132x176 Siemens phones, final build with JPEG and PIM): 30
draws+responds, 13 draws+animates, 2 black, 5 exceptions: **43 working (86%)**. On the EL71
(round 3, before JPEG and PIM) 40 of them worked; the three others are MinigolfBT (JPEG),
Super Bomberman (PIM) and underworld (a near-black screen, below). No game works on one phone
and fails on the other for its screen size; on the EL71 a 132x176 game is centred ("Screen
size" below).

**What each fix brought** (base sample, failing to working):

- **Round 1, 69 jars:** the **Nokia UI API** (`FullCanvas`, `DirectGraphics`,
  `DeviceControl`, `Sound`): 46, the biggest single cause (Sony Ericsson's and many other
  vendors' games were built against Nokia's classes); the **Samsung API** (`AudioClip`,
  `LCDLight`, `Vibration`): 14; **Siemens API gaps** (`NativePlayer`, `TextField`, wireless
  messaging): 3; the **key sets** (D73, [java-vendor-api.md](java-vendor-api.md)): AirStorm,
  Clock and bubu2powerpants waited for their phone's key codes (draws only before); and 3
  others (a missing sound resource fails as on the phones instead of ending the game,
  `createImage(w, h)` white as MIDP says, an array bound). Four changed the other way: SpruceDraw (a drawing program) now opens on a black canvas, and
  Bombus (twice) and map_omsk threw in callbacks once they got further, which round 2 fixed.
  Round 2 lost two to the classifier (Backgammon, underworld; below).
- **Round 2, 11 jars:** **a callback's exception ends that event, not the run**, as on the
  stock VMs (Bombus twice, periodic, bounce, Prince of Persia, StrategyWar, spiderman,
  map_omsk, vivendi Crash Racing, JumpingJack), and **the .jad's attributes** (BzMan,
  whose `MIDlet-1` is in its .jad only).
- **Round 3, 4 jars:** **old javac switches**: non-zero padding in `tableswitch` and
  `lookupswitch`, which the VM refused as "Illegal code" and the stock VMs run; phoneME patch
  0010 clears it (MotoGP, MineSweeper, BooZoo's Waterworld, shooter). UTF-8 (phoneME patch
  0011) came in the same round; its games need JPEG too.
- **JPEG, 2 jars** (MinigolfBT, stripblackjack): baseline JPEG through tjpgd. Progressive
  JPEGs stayed refused (MusicMate) until libjpeg-turbo replaced tjpgd (2026-12-11, D76's
  amendment); MusicMate is not re-run since.
- **Tones** (audiod's tone request) make no game work that failed, but the games that play
  `Sound.playTone`, Nokia tones or Siemens melodies are no longer silent.

**What remains** (base, final build), and why:

- **3D**: MascotCapsule micro3D (6 jars, Sony Ericsson's 3D): no renderer, out of scope for
  now. M3G is there since D81 ("M3G").
- **Motorola iDEN and Motorola file API** (5 jars, mostly the i90/i95 firmware's own apps):
  `com.mot.iden.*` is a phone's system API; Motorola's `FileConnection` clashes with JSR-75's
  (same name, other return types), so it cannot be added beside it.
- **NullPointerException with no known FW89 cause** (7): the phone's stack traces of the VM's
  own NullPointerExceptions show only the outermost frames, which makes these slow to study;
  on the host (FW89's MIDP on a JDK) three of them run (BabeRally, CannonBalls, OilRig).
- **Black within 20 s** (11): slow starts and drawing demos whose first screen is black
  (SpruceDraw, CircleAnimator, Fractal). Everything is interpreted, and PNGs are decoded in
  Java (about 0.66 s for a 132x176 picture): an Eidos game showed its splash after about 2
  minutes. Two of them (Backgammon, underworld) were counted working in one round and black
  in the next with the same console: the screen is near-black and the classifier is at its
  edge.
- **One each**: a suite whose MIDlet class is not public (`IllegalAccessException`, as CLDC
  requires), a jar that misses its own picture, a game that needs a record store a previous
  version made, the network (`stack`), a progressive JPEG (MusicMate), a firmware tool that
  pokes memory through `ExtendedImage` (AbkRepair).

**Not measured here:** whether a game is playable to the end, its sound, its speed: the
screenshots show its first screens and its first answers to keys.

`test/emu/java_games_test.py` reruns a list and fails when a jar that worked in a reference
results file no longer does (exit 77 without the corpus; never part of `check.sh`).

**JBenchmark** (1.0.3, a MIDP 1.0 benchmark: five 10 s tests, then a score) froze on its
first screen, a frozen "Fps" box over the first frame (the owner's S75, 2026-12-11). Its
frame is `repaint()` and then `Display.callSerially()` of itself, and it reads the clock in
`paint()`. The event loop ran serial calls until none was left, so that runnable ran again
and again and the repaint asked before it was never painted: no frame, no time, no next test
(each test starts by filling the screen white). Now a pass of the loop runs only the serial
calls queued before it, each after the repaints asked before it (MIDP), and the loop reads
keys and the exit between passes. In the emulator it now reaches its results: S75 1746-1769
(Text 902, 2D 100, 3D 187, Fill 250, Animation 321), EL71 785. These are emulator numbers, for
comparing FW89 builds only. `serial.jar` is the regression test.

## Speed

The owner's S75 scores 999 on JBenchmark with FW89 and 2500 with the stock firmware. What the
stock does is in [hw/stock-java.md](hw/stock-java.md): the same family of VM, interpreted, with
Jazelle on, at 104 MHz, and native drawing; in the emulator (no Jazelle,
[emu-gaps/2026-12-11-no-jazelle.md](emu-gaps/2026-12-11-no-jazelle.md)) its software path
scores 3450 to FW89's 1746-1769, and most of that gap is drawing (2D Shapes 758 to 100).

**Measuring:** `test/emu/java_bench.py --board B` runs `test/java/bench.jar`
(test/java/midlets/bench): CPU tests (sieve, calls, objects, arrays, longs, floats, strings),
each drawing primitive, PNG decoding and full frames, timed by the phone's clock, then
"Bench: total". It also draws a scene with every primitive (clip, translation, all eight
`drawRegion` transforms, alpha, dotted lines, bold italic underlined text) and passes only
when its pixels hash to the JDK's result for the same Java code (`SCENE`), and when the PNG
decoder's checks pass; `check.sh` runs it on the EL71 and S75. `--timing memory` uses the
emulator's memory-timing mode, `--profile N` samples the PC N times and names the functions,
`--jar J --shot-after S` runs another jar (JBenchmark) and takes a screenshot every 10 s. The
numbers are emulator numbers: they compare FW89 builds, not phones.

**What changed** (debug images, emulator default mode, bench.jar, ms; columns are cumulative:
the start, after change 1, after changes 2-4):

| Test | S75 | S75 1 | S75 2-4 | EL71 | EL71 1 | EL71 2-4 |
|---|---|---|---|---|---|---|
| sieve | 830 | 640-650 | 560-680 | 800 | 670 | 680 |
| calls | 180 | 140-150 | 120-130 | 190 | 150 | 140 |
| fill-screen | 540 | 500 | 0-10 | 1800 | 1400 | 20 |
| lines | 500 | 380 | 30 | 880 | 660 | 50 |
| text | 1280 | 950 | 110-130 | 1280 | 960 | 130 |
| image-opaque | 1720 | 1290 | 60-80 | 2150 | 1620 | 100 |
| image-blend | 1430 | 1060 | 50-60 | 1570 | 1180 | 70 |
| triangles | 940 | 700 | 160-200 | 940 | 710 | 210 |
| arcs | 440 | 330 | 80-100 | 440 | 330 | 110 |
| png | 3320 | 2490 | 50-60 | 3320 | 2500 | 50 |
| frames | 2220 | 2180 | 180 | 8600 | 7140 | 620 |
| total | 16790 | 13280 | 1990 | 25610 | 20070 | 2880-2900 |

The S75's last run had every CPU test about 15 % faster than the run before it with the same
code (sieve 560 against 680), not explained; the drawing figures don't depend on it.

1. **No tick sleep between time slices** (`midp_wait()`, services/java/src/midp.c): when the
   VM had another thread ready it still waited for its event semaphore with a deadline already
   past, and NuttX arms the watchdog for that, so every slice slept to the next 10 ms tick.
   About 25 % on every CPU test, both boards.
2. **Drawing natives** (services/java/src/gfx.c, gfx_kni.c; `fw89.midp.Native`): `fillRect`,
   lines (solid and dotted), the glyphs of every font style, `drawImage`/`drawRGB`/`drawRegion`
   with all transforms and alpha, triangles and arcs run as ARM C loops on the MIDlet's ARGB
   buffer. They are the Java loops they replace, kept as the host twin
   (test/host/java/fw89/midp/Native.java), so the scene's hash is the same on the JDK and the
   phone. The KNI wrappers check every array and rectangle and throw as Java did.
3. **PNG** (`Native.pngDecode`): the IDAT is inflated by miniz and
   unfiltered and converted in C; Java's inflater stays the fallback. This fixed three decoder
   bugs, covered by test_midp.py and bench.jar: opaque white in a PNG without tRNS became
   transparent, an RGB tRNS colour was read from the wrong bytes, 16-bit samples were indexed
   wrongly.
4. **The original frame flush** (ARGB to RGB565, superseded by [D88](java-display.md)) used ARM -O2: frames 940 to 620 ms on
   the EL71, 270 to 180 on the S75.

**JBenchmark 1.0.3**, S75, emulator default mode: 1746-1769 before, **10596** after (Text 3412,
2D Shapes 1047, 3D Shapes 1756, Fill 741, Animation 3640). On the phone, expect less: the
emulator's default mode is faster than the phone's memory.

The PNG decoder allocates the exact filtered image size and a temporary tinfl
state on the native heap. Both are freed after each decode.

### EL71 with memory timing, December 2026

The main gains came from copying the MIDlet's ARGB frame and rasterizing shapes.
In a baseline Caveman profile, 272 of 2,000 samples landed in `memcpy` and 146
in `gfx_fill`. The code changes are shared by the other boards.

- `java_frame_write` copies contiguous full rows together. A fixed eight-pixel copy
  from word-aligned buffers lets GCC use ARM multiple-register transfers. Clipped
  windows and padded rows still use their own strides and a scalar tail. The UI
  hold, dirty rectangle and panel transfer are unchanged.
- Triangles with coordinates in [-8192, 8192] find both ends of each scan line
  with integer arithmetic, including exact half-pixel crossings. Full ellipses up
  to 1024 by 1024 use squared distances at doubled pixel centres for the outer
  edge and the one-pixel outline. Partial arcs use integer sweep tests with a
  floating-point fallback near the boundary. Large shapes keep the original path.
- Opaque fills store four pixels with one ARM block transfer. Contiguous opaque
  RGB blits load four pixels at a time. Self-copies keep left-to-right order.

Run `python test/emu/java_bench.py --board el71 --timing memory --settle 10 --profile 1500`.
The extra ten seconds after test setup reduce overlap with startup work.
The table gives median guest milliseconds from three alternating pairs of debug
runs on the merged build at `acdc5f5f` and the same firmware relinked with the
Java graphics and frame changes through `fc9e6d8c`. The timer ticks every 10 ms.
All six runs passed the scene hash (`3781214b`) and PNG checks.

| bench.jar | Before (ms) | After (ms) |
|---|---:|---:|
| strings | 230 | 250 |
| fill-screen | 280 | 110 |
| fill-small | 60 | 30 |
| image-opaque | 130 | 140 |
| rgb | 60 | 50 |
| triangles | 840 | 50 |
| arcs | 110 | 10 |
| png | 130 | 170 |
| frames | 1370 | 860 |
| total | 4110 | 2560 |

Total time fell 37.7%. Strings and PNG were slower in this comparison. See the
[profile notes](spikes/2026-12-16-j2me-memory.md) for individual runs, profiles,
game versions and experiments with limited gains.

| Game | java_write before → after (ms) | Frames/s before → after |
|---|---:|---:|
| Caveman 1.0.3 | 13.850 → 3.441 | 9.5 → 11.0 |
| Underworld Vampires Night 1.8.4 (menu) | 14.615 → 3.623 | 12.6 → 13.7 |
| shooter 1.0 | 14.258 → 3.571 | 4.8 → 4.7 |

`java_write` is the mean time per published rectangle. The UI can combine several
writes into one displayed frame. Window frame rates include the game's own pacing
and the panel transfer. These are single short runs, so small frame-rate differences
are inconclusive. No hardware measurements were taken.

### Game startup and Nokia drawing

The launcher reads the suite manifest through phoneME when available and
falls back to direct JAR access. Key detection inflates class files with
the same bounded miniz helper that handles PNG streams. Single IDAT chunks
are read in place. Indexed images combine palette and transparency once per
pass. The shared ARM inflater reuses fixed Huffman tables within a stream.

On EL71 with memory timing, native PNG decode time during launch fell from
5.69 to 0.30 seconds in Tetris and from 3.07 to 0.13 seconds in Worms Forts.
Nokia pixel draws clip before converting, including flipped and rotated
short arrays. Integer arrays that alias the destination still take a copy.
Solid opaque horizontal and vertical lines use the clipped fill path.
2Fast2Furious showed more idle CPU time at about the same displayed frame rate.
See [measurements and rejected experiments](spikes/2026-12-16-j2me-startup.md)
for the controls, game identifiers, image hashes and limitations.

### Clock reads

Java and the scheduler both read the clock frequently. On EL71, compiling
the Java clock port in ARM mode at -O2 and NuttX's tick conversion at -O2
cut the median time for 500,000 Java clock reads from 2170 to 1070 ms.
See [runtime profiles](spikes/2026-12-16-j2me-runtime.md) for the controls
and Rayman 3 results.

Most of those reads are a game waiting for its next frame, not work. V-Rally's
menu (EL71 emulator, memory timing, 2026-12-17) made about 178,000 reads of the
clock a second while the VM ran 25 time slices a second, every one ending with
a thread still runnable: the game polls `System.currentTimeMillis()` and yields
until its frame is due, at 14.3 frames/s whatever the drawing costs. In such a
profile `nxclock_gettime`, `JVMScheduler::wake_up_timed_out_sleepers` and the
other scheduler functions (about 18 % of the samples of Splinter Cell and
V-Rally) are that wait, and making them cheaper would not raise the frame rate.
Judge a game's real costs by the drawing and scaling functions and the
compiled code instead.

### Canvas, tile maps and floating point

A full Canvas repaint now limits the screen copy to the furthest changed
row and column. Text and vectors include the current clip. Raw access to
the screen array disables this shortcut. TiledLayer batches visible cells,
including partial edges and animated tiles, and retains the snapshot path
when drawing into the source itself. A compatible replacement sheet
preserves animations. Incompatible smaller tile counts clear the map.

Patch 0019 selects the toolchain's software routines for ARM float
multiplication and division together, since the generated versions share
underflow handling. See the [EL71 tests and game profiles](spikes/2026-12-16-j2me-runtime.md)
for output hashes, timings, and the limits of the frame rate comparison.

### The dynamic compiler (D80)

phoneME's compiler turns often-run methods into ARM code inside the Java heap (its compiler
area, at most `CompilerAreaPercentage`, 20 %, of the heap). What it took:

- **Cache maintenance for services:** `cache_code_sync()` (platform/cache.h, internal) on
  `hal_code_sync()` (hal/os.h): the chip's `pmb887x_code_sync()` cleans the D-cache and
  invalidates the I-cache line by line over the range, then drains the write buffer.
  `javacall_os_flush_icache()` calls it for every piece of code the VM writes, patches or moves.
  It is C on purpose: NuttX's `up_coherent_dcache()` returns with `mov pc, lr`, which lands in
  ARM state when a Thumb caller's tail call hands it its `lr` (the first try's prefetch abort at
  PC 0).
- **`-fno-delete-null-pointer-checks`** for the VM's C++: `CompilerState::oops_do()` tests
  `this` for NULL, GCC drops the test, and a collection between two compilations crashed in
  `ObjectHeap::roots_do_to` (the crash that kept the compiler off before).
- **`-fcheck-new`** for the VM's C++: the JIT's `CompilerObject::operator new` returns NULL when
  compiler scratch space runs out. GCC must check that result before constructing the object.
  Otherwise the store of the `CompilerState` vtable faults at address zero, before the VM's own
  null check can decline compilation (EL71 RAM boot, Brick Challenge).
- **`ENABLE_CSE=false`:** with common subexpression elimination two corpus games
  (Rayman_Bowling, TomClancysRainbowSix3) drew lines with garbage coordinates on every run,
  x from 0xafbceb6d to 0xf95a4c63; without it they play as interpreted, and the benchmarks
  don't change (below). The miscompiled method was not found.
- **Methods with monitors stay interpreted** (patch 0013): with them compiled, under load
  (eight emulators) three of 58 corpus games now and then stopped the phone. The cause was a
  data abort in the interpreter's `monitorenter`, whose search of a frame's monitor block ran
  to the end of SDRAM (FAR 0xA9000000), so a frame's monitor-block pointer was off. The same
  58 games under the same load had no crash interpreted only, nor with this patch. The cause
  in the compiler was not found.
- **`System.arraycopy` at a constant position** (patch 0012): the compiler's
  `compute_data_start()` added the offset as an ARM immediate and stopped the VM when it isn't
  one (Backgammon: position 3558, "Cannot represent imm_32 as rotated imm_8"); `add_imm()`
  splits it.
- **`/data/fw89var/java/nojit`** turns the compiler off for the runs after it (`UseCompiler`), the way
  back for a program it doesn't run right.

Two fixes came out of it. A line far outside the screen is clipped before it is drawn
(`gfx_line`: those garbage lines took minutes in one native call, and the VM's time slice never
ended). The MIDlet heap's probe no longer asks for the reserve next to the heap
(`java_midp_heap_bytes()`): a block another service allocated during a run could split the
free memory, and the next MIDlet got 4 MiB.

The ARM interpreter has a short entry for `StringBuffer.append(String)`
(patch 0018), available to compiled callers too. As in the existing
character append entry, the VM can copy without switching Java threads.
A locked buffer, null or long string, shared backing array or capacity
growth goes through Java. This preserves the compiler's monitor restriction.
On EL71 with memory timing, 51 repetitions of the strings test fell from
4,450 to 1,180 ms with the JIT, 46,740 to 18,030 ms without it.
See [string measurements and stress tests](spikes/2026-12-16-j2me-startup.md#stringbuffer-and-the-vm).

Debug images, emulator, by the phone's clock. "Memory" is `--timing memory`.

| Test | S75 before | S75 now | S75 memory before | S75 memory now | EL71 before | EL71 now | EL71 memory now |
|---|---|---|---|---|---|---|---|
| CPU microbenchmark (ms) | 8210 | 2110 | 21680 | 2900 | | 1960 | 2740 |
| bench.jar total (ms) | 2360 | 1510 | 10160 | 4080 | 2880-2900 | 2170 | 5130 |
| JBenchmark 1.0.3 | 10596 | 14098 | | 3044 | | 4683 | 1174 |

The CPU microbenchmark (a scratch MIDlet, not in the tree) is loops, arithmetic, a sieve,
static, virtual and interface calls, fields, objects, strings, longs, `synchronized` and arrays.
With the compiler, on the S75 in default mode: loop 1290 to 170 ms, arith 1530 to 120, sieve
1620 to 300, virtual calls 430 to 100, strings 400 to 210, `synchronized` 310 to 290. Among
JBenchmark's parts, Text goes 3412 to 4499 and Animation 3640 to 4297; drawing was native
already. The EL71's JBenchmark figures are from before patch 0013 (below), and its scores
are lower for its larger screen (240x320): compare a board only with itself.

Patch 0013 cost some speed. Before it (all methods compiled), the microbenchmark took
1740/2440 ms on the S75, with `synchronized` at 160 ms and strings at 150 (CLDC's
`StringBuffer` methods are synchronized), and JBenchmark scored 14895/3712. Without CSE
against with it: the same within noise (1740/2440 against 1740/2430 ms; JBenchmark 14895/3712
against 14887/3748).

In memory-timing mode the S75's JBenchmark (3044) is above the stock's software path there
(2223) and the owner's phone with the stock (2500). That mode overcharges the interpreter's
indirect jumps, so the gain there is inflated
([emu-gaps/2026-12-11-fetch-span-indirect-jumps.md](emu-gaps/2026-12-11-fetch-span-indirect-jumps.md)).
The default mode's 1.3-3.9 times is the safer guess for the phone.

**The corpus** (test/emu/java_games_test.py, EL71, all 231 games of the reference list, eight
emulators at once): none worse than the interpreted reference, 15 better (games that drew
black or did not answer in the harness's 20 s now do).

**Cost** (S75 release image): 198 KiB of flash (.text 6 114 262 to 6 316 886 bytes) and
2.5 KiB of static RAM. The compiled code takes no RAM of its own: it lives in the MIDlet's Java
heap, at most a fifth of it.

In the emulator a run gets less phone time than host time with the compiler (about 11 s in
20): the emulator's price for code written into memory it has translated. java_corpus.py
counted those runs, stopped by its own switcher close (-4), as early ends; it no longer does.

### Jazelle

The stock's VM runs bytecode in Jazelle DBX hardware ([hw/stock-java.md](hw/stock-java.md)
facts 1-6). The emulator has none, so only the phone can say whether FW89 can use it.

**The probe** (debug console, D80): `fw89 java jazelle probe` prints JIDR, JOSCR and JMCR.
`fw89 java jazelle run [HEX...]` runs bytecodes (default `1a 06 60 fe`: iload_0, iconst_3,
iadd, impdep1) through `BXJ` with the stock's conventions. r5 is a 1 KiB-aligned table of 256
software handlers and 8 special ones, r6 an upward stack, r7 locals 0x10, 0x20, 0x30, 0x40,
r8 a constant pool, lr the bytecodes; JMCR is the stock's 0x38000001 and interrupts are
masked. Every exit returns to the console with r0-r8, lr, the CPSR and the stack. The exits
are the `BXJ` fallback, a software handler, and a special handler. A configuration-invalid
call gets the stock's answer (JMCR, c3 = 0x1200, c0 = 0) and `BXJ` again, at most three times.
JMCR is restored afterwards. In the emulator: JIDR 0, writes ignored, "BXJ fell back to ARM".
Code: hal/src/jazelle (CP14 and `BXJ`, hal/jazelle.h), platform/cpu/jazelle_probe.c
(platform/jazelle.h, not in the SDK), services/init/src/java_cmd.c.

**The probe on the S75** (owner, FW89 2e4b099b, 2026-12-11): JIDR 0x64100004; JMCR written and
read back 0x38000001; `1a 06 60 fe` ran in hardware: exit at the software handler of offset 3
(impdep1) with r0 = 0x13 and 0x13 flushed to the stack (one word, r6 = base + 4), one
configuration call (hw/stock-java.md fact 15).
The second run found JOSCR 0x00000002 (CV kept since the first) and needed no configuration
call; the other runs were right too. Jazelle runs FW89's bytecodes.

**The back end** (D82; off by default until the owner has run it on the phone). The
interpreter becomes one Jazelle can run: every bytecode template ends in
`ldr r12, [r5, r12, lsl #2]; bxj r12` instead of `ldr pc, ...`. With JMCR.JE set `BXJ` runs
the bytecodes at `lr` in hardware until one it hands back through the same table; with JE
clear, or without Jazelle (the emulator), it is the old dispatch. Hot methods stay with the
compiler, which runs as before. Pieces:

1. **phoneME, patch 0014** (`ENABLE_FW89_JAZELLE`, set by tools/java/build_phoneme.py): the
   settings of Sun's `ENABLE_JAZELLE` without its closed `ENABLE_CPU_VARIANT` code: an
   upward Java stack (`ENABLE_INCREASING_JAVA_STACK`, which the ARM generator and the
   compiler already support), the dispatch table 1 KiB-aligned and padded with entries up to
   table + 0x414, no TOS caching, full stack off, no stack tags, operands in Java order
   (`ENABLE_NATIVE_ORDER_REWRITING` 0: the hardware reads them; the ROM image takes the same
   setting, ROMImage.hpp, as `ENABLE_JAZELLE` did), bytecode flushing. The table's entries
   0xFE, 0xFF and + 0x400 to + 0x414 name hal's handlers; two throw stubs
   (`interpreter_jazelle_throw_NullPointerException`, `..._ArrayIndexOutOfBoundsException`)
   enter the interpreter's throwers with the stack in memory; the two I-cache flushes of
   bytecode rewriting call `OsMisc_flush_icache` (javacall, `hal_code_sync`), and heap
   compaction flushes moved methods when `jvm_fw89_jazelle` is set, since Jazelle reads
   bytecodes through the instruction side (hw/stock-java.md fact 9). The cross ROM
   generator's C interpreter keeps a downward stack (it cannot run an upward one); the ROM
   holds no compiled code, and it records the target's frame layout
   (`CompilerJavaStackDirection = 1`, as Sun's).
2. **Frames and stack:** none of FW89's. A frame is the interpreter's whatever runs it:
   Jazelle never creates a frame, never invokes (invokes, returns, `new`, field accesses and
   anything else that can run the VM's C++ are software handlers), so the GC, exceptions, the
   compiler and the debugger walk the same upward stack as without Jazelle. There are no
   frame conversions; the GC never runs while the hardware holds stack words in r0-r3,
   because every software handler is entered with the stack flushed (`r6` past its top), as
   the probe showed (fact 15); the handlers clear r5's count bits all the same.
3. **hal/src/jazelle/jazelle_handlers.S** (hal/jazelle_vm.h): + 0x400 null and + 0x404
   bounds go to the throw stubs at the bytecode in `lr`; + 0x410 (configuration invalid)
   writes the stock's configuration (JMCR, c3 = 0x1200, c0 = 0; hw/stock-java.md fact 5) and
   `BXJ` again; + 0x40C (Jazelle state resumed with JE clear) continues in software at `lr`;
   0xFE outside the spill, 0xFF, + 0x408 and + 0x414 are the VM's fatal error ("Jazelle ...
   at <address>", the run ends, the phone goes on). Before going on in software each handler
   puts any stack words the hardware still holds into memory the stock's way (fact 6:
   `BXJ` to a lone impdep1 with JE set, interrupts masked for those few instructions), then
   clears r5's low bits.
4. **Interrupts, thread switches, time slices:** nothing is masked while `BXJ` runs. NuttX's
   ARMv5 exception return (`msr spsr_cxsf` + `ldmia {..., pc}^`) restores the J bit and
   `lr`, so an interrupt or a thread switch resumes the bytecode in hardware. The VM's own
   threads are green threads on one NuttX thread; its time slices end at a branch bytecode
   that sees the timer tick, which Jazelle never checks. So the tick (javacall.c, the
   VM's timer thread) also clears JE (`jazelle_vm_preempt()`): the VM thread resumes in
   Jazelle state with JE clear, enters + 0x40C and runs in software until it sees the tick;
   the VM's slice loop (vm.c) sets JE again (`jazelle_vm_resume()`). JOSCR.CV: NuttX does not
   touch CP14, and FW89 has one Jazelle user, so the configuration stays valid across thread
   switches (the probe's second run kept CV); should the hardware clear it, + 0x410 answers.
   A run starts with JOSCR = 0 (the configuration is asked for again) and ends with JMCR = 0.
5. **The switch** (platform/jazelle.h, services/java/src/vm.c): a run uses Jazelle when
   `/data/fw89var/java/jazelle` exists, `/data/fw89var/java/nojazelle` does not, and the CPU has Jazelle (a
   debug image also without, to exercise the switch's code in the emulator). The console's
   `fw89 java jazelle on|off|status` sets the file and shows the last run's counts; the
   run prints "javad: Jazelle on" and at its end "javad: Jazelle off: N preempts, N
   configurations, N spills, N null, N bounds". Off by default.
6. **Tests without Jazelle:** `fw89 java jazelle selftest` enters every handler directly
   with a table of its own and checks where it goes (the configuration needs the hardware:
   skipped here; the spill must fail here, and must succeed on the phone); java_test runs it,
   the scan (every opcode falls back here) and a CLDC run with the switch on.
   check.sh runs java_test a second time with `/data/fw89var/java/nojit` (`--nojit`, test
   `java-nojit`): the back end's first tests ran with the compiler on only, which hid the bug
   below.

**A bug of the empty stack, found after the back end landed** (patch 0017). Interpreted alone
(`/data/fw89var/java/nojit`), HelloCLDC stopped the phone with a data abort in
`JavaFrame::gc_prologue`, and math.jar did in both modes (also seen in
`bc_impl_fast_aputfield`). Without `ENABLE_FULL_STACK`, jsp points past the top of the Java
stack while bytecodes run, and one word lower, at the top (the full stack's convention), at
every call into the VM. `newarray`'s slow case turns jsp into the call convention and then
pushed the length for the allocation redo with the empty stack's store, one word too low: on
the frame's stack bottom pointer whenever the stack held only the length (`new int[2048]` in
a loop: the pointer became 2048). A collection inside `_newarray` then took the words above
the frame for stack locks and wrote through one of their words into the flash; an exception
caught in such a frame would have rebuilt its stack from the bad pointer. The push and its
pop now use the full stack's store, as jsp is there. Sun's Jazelle build has the same flags;
its closed CPU variant code may have covered this. Every other place that changes between the
two conventions (the method entries, calls and returns, `new`, the timer tick, deoptimization,
`dup2_x2`, the throwers) was checked in the generator and its Interpreter_arm.s. Not a speed
question: the change is one addressing mode on the slow path.
7. **Step 1 on the phone** (the open hardware questions): `fw89 java jazelle tests` (r4 as
   local 0's copy: the back end assumes the hardware loads local 0 from memory, as the stock's
   software `iload_0`/`istore_0` handlers read and write only memory, hw/stock-java.md fact
   14; the word order of longs; array loads and stores with c3 = 0x1200; where the stack is
   when the null and bounds handlers run), `scan` (every opcode once: hardware, software or
   special handler) and `preempt` (a loop through `BXJ` with interrupts on, ended by clearing
   JE from another thread: the time-slice exit above). tmp/NEXT-java-jazelle2.txt (in the
   task's worktree) has the owner's steps.

**Costs** (S75 debug image, emulator, `java_bench.py --timing icount --flag-file nojit`,
the interpreter alone; ms per section of bench.jar's CPU part):

| interpreter | sieve | calls | objects | arrays | longs | floats | sum |
|---|---|---|---|---|---|---|---|
| before (downward stack, TOS caching) | 570 | 150 | 60 | 160 | 40 | 80 | 1060 |
| for Jazelle, switch off | 500 | 120 | 60 | 140 | 40 | 70 | 930 |
| for Jazelle, switch on (no Jazelle: `BXJ` is `BX`) | 500 | 140 | 50 | 170 | 40 | 90 | 990 |

The interpreter for Jazelle is not slower without it (here faster). With the switch on and no
Jazelle the difference is the I-cache flushes after heap compaction and the tick's JMCR
writes, which the phone pays as well. The image is 14.6 KiB smaller (no TOS-caching
templates). The host was loaded (other agents) and the drawing part of bench.jar did not
finish within the 5-minute limit, so there are no totals; the CPU part is what the
interpreter changes.

**What the phone must still show:** that the r4, long and spill assumptions hold (step 1),
that thread switches and the tick's JE clear behave as in point 4, and what Jazelle gains on
JBenchmark and bench.jar with the compiler on and off. The expected gain is modest: the
stock's software path in memory timing (2223) against its phone (2500), and the compiler
already runs the hot code.

What the owner ran for the probe: tmp/NEXT-java-jazelle.txt; for the back end:
tmp/NEXT-java-jazelle2.txt.

**Tried or studied, not taken:**

- **The VM's product build** (`FW89_PHONEME_BUILD=product`: `-DPRODUCT`, the VM's flags
  become constants): no measurable speed (CPU microbenchmark 8180 against 8210 ms,
  interpreted), 251 KiB less flash and 19 KiB less static RAM in the debug image, but the trace
  file and the VM's internal error messages go. Not taken; the switch stays for experiments.
- **Profiling the interpreter** (`java_bench.py --profile N`): in default mode the time is
  spread over the generated templates and the runtime, nothing to hoist by hand. In memory
  mode the picture is the emulator gap above, not the phone's. With the compiler on, the
  interpreter's speed matters less, so SRAM or TCM placement and EBU timing were not tried.
  On flash images the interpreter's loop (`Interpreter_arm.o`, `HotRoutines1.o`) and javad run
  from SDRAM (D83; the VM's code is unchanged, only placed): memory mode, `java_bench.py`'s
  total 3330 to 2970 ms on the S75 and 4800-5550 to 4520 ms on the EL71; JBenchmark on the
  S75 3171 to 3066, the same within its noise (Text 910/848, 2D 558/531, 3D 672/670, Fill
  238/227, Animation 793/790).
- **The fplinux phoneME patches** (alpine/aports/fplinux-phoneme): GPL-2.0-only, so no code is
  taken. Other ideas still to try include a jar index by name hash and a faster stack-map search in the
  verifier. The interpretation log stays: the compiler chooses its methods from it.

### Repeated garbage collection requests

On ARM, phoneME patch 0025 combines bursts of explicit `System.gc()` and
`Runtime.gc()` calls. The first request runs a full collection. A repeat
can return early only within 250 ms of completion, with at least 1 MiB
free, heap growth below 128 KiB and no pending finalizers. A skipped
request does not extend the interval. Allocation failures and ordinary
VM collections keep their existing behavior. Free memory may reflect
uncollected garbage for longer during a burst.

The VM's JAR parser uses internal weak handles even without a Java
`WeakReference`. Creating a Java weak reference disables the shortcut
for the rest of this VM session. The Hello MIDlet tests this by requesting
two collections with a weak reference to a temporary object in between.

On the memory-timed EL71 emulator, the Siemens S75 Marble Madness JAR
(SHA-256 prefix `2c59859518e8`) made 20 explicit requests while loading.
Temporary STM probes measured each request and sampled the progress
bar at x=10 and x=230 on row 315 of the 240×320 game buffer. Three fresh
flash copies per version, no keys, no PC sampling. Times are milliseconds
from the first sample turning blue until the second turned blue.

| VM | Bar times | Median time in GC requests | Full passes |
|---|---|---:|---:|
| Original | 5342, 5304, 5263 | 1695 | 20 |
| Combined requests | 3864, 3893, 3791 | 337 | 2 |

The median from the first white splash frame to the bar disappearing
fell from 10,349 to 8,988 ms. These measurements isolate collection
policy with the same frame copy path. They exclude launch before the
first splash, input at the title screen and loading the selected level.
See also [GameCanvas timing](spikes/2026-12-16-j2me-rasterizer.md).

## Screen size

A canvas (`Canvas`, `GameCanvas`, Nokia's `FullCanvas`, Siemens' `GameCanvas`) is shown in a
window of the screen, centred, the rest black (D74), and a window smaller than the screen is
scaled up ("Scaling" below). Forms, lists, alerts and text boxes have
the whole screen. Each suite has a "Centre on screen" option: Options (left softkey) on a
MIDlet in the Java list, or `fw89 j2me centre NAME auto|off|WxH` on the console. It is kept in
`/data/fw89var/java/options/NAME` (`centre=auto|on|off`, `size=WxH`; `fw89_java_options_get`/`set`,
SDK 0.15). A CLDC program has none.

- **Automatic** (the default). javad's jar scan (`services/java/src/keyscan.c`, the same pass
  that picks the key codes, D73) looks in every class for a method reference to `getWidth()I`
  or `getHeight()I` on `javax.microedition.lcdui.Displayable`, `Canvas`, `game.GameCanvas`,
  `com.nokia.mid.ui.FullCanvas`, `com.siemens.mp.color_game.GameCanvas`, or a class of the
  jar that extends one of them through the jar's superclasses (`JAVA_KEYSCAN_SCREEN_SIZE`).
  A suite that has none never learns the size, so it draws for the phone it was written for.
  It gets the whole screen, and `fw89.midp.Centre` watches its drawing: the first **full
  frame**, a `fillRect`, `drawImage`, `drawRegion` or Siemens `ExtendedImage` blit that
  covers the canvas from (0, 0) to one of 96x65, 101x64, 101x80, 128x128, 128x160, 132x176,
  176x208, 176x220 or the screen, give or take 4 pixels (after the clip), is the game's
  size. From then on the game is drawn centred at that size; until then it is drawn from the
  top left. A later full frame of a larger size moves it once more, a smaller one never. The
  console prints `MIDP: screen auto` and `MIDP: game size WxH`.
- **On**: the canvas is the size chosen (128x128, 128x160, 132x176, the default, or 176x220),
  and it says so: `getWidth()`, `getHeight()`, the clip and bounds of `paint`'s `Graphics`,
  `sizeChanged` and a `GameCanvas`' buffer. For games that ask for the size and still draw for
  a smaller phone. A size larger than the screen gives the screen.
- **Off**: the whole screen from the top left (before D74).

Why a full frame and not everything drawn: sprites leave the screen, backgrounds scroll past
it, and the commands' menu over a canvas spans more than the game (a 132x176 game's menu open
on 240x320 measured 150x182). A game's first screen is often a logo smaller than the game.

The [ARGB8888 frame](java-display.md) stays in javad while the UI reads it.
The window is javad's (`java_frame_window`, `services/java/src/frame.c`): the parts of the
frame outside it are black and stay so, and a flush writes inside it only. Keys carry no
position, so a centred game gets them unchanged. FW89's phones have no touch screen
(`hasPointerEvents()` is false), so there are no pointer positions to move. The commands' menu
over a canvas opens in the middle of the game's window.

On the S75 and S68 (132x176) nothing changes for a game of their size: its full frame is the
screen. A 128x128 or 128x160 game is centred there too.

### Scaling

A game's window smaller than the screen is shown larger (D74, amended 2026-12-17). Each suite
has a "Scale to screen" option beside "Centre on screen" (`scale=fit|smooth|integer|fill|off` in
its options file, `fw89_java_options.scale`, SDK 0.44; `fw89 j2me scale NAME
fit|smooth|integer|fill|off` on the console):

- **Fit, keep aspect** (the default): as large as the screen holds with the game's aspect. A
  whole factor is used when it already reaches the screen's edge (120x160 is 240x320), else
  the window grows to the screen's width or height: 132x176 is 240x320, 176x208 is 240x284,
  128x160 is 240x300, 128x128 is 240x240, 101x80 is 240x190. Each screen pixel is the game's
  pixel nearest its centre, so some of the game's pixels are repeated once more than others:
  as cheap as unscaled (the owner's choice for the default, 2026-12-17). Less than a quarter
  larger is not worth the uneven repeats: a 128x128 game on the S75's 132x176 stays at its
  size, centred.
- **Smooth**: Fit's size, with the area filter below: no uneven repeats, softer, dearer.
- **Whole steps only**: the largest whole factor (101x80 is 202x160; 176x208 stays 176x208).
- **Fill the screen**: 240x320 whatever the game's aspect, nearest pixels.
- **Off**: the game at its size, centred (the D74 window).

The canvas keeps its size: `getWidth()`, `getHeight()`, `paint`'s clip and a `GameCanvas`'
buffer are the game's (`fw89.midp.Centre.place`, `Display.flushLocked`), and full-screen mode
changes nothing. Forms, lists and alerts are never scaled; the commands' menu over a scaled
canvas is drawn in the game's coordinates and so is scaled with it. FW89's phones have no touch
screen, so there are no pointer positions to map. The console says `MIDP: scaled WxH to WxH`.

javad scales as it writes a flush into the screen-sized ARGB8888 frame (`java_frame_window`
with the destination size, `put_scaled` in `services/java/src/frame.c`): only the destination
pixels over the flushed region are made again, from the canvas pixels the flush already
passes, so the UI and its direct DIF send (D88) are as before. Per screen column and row a
table (`map_x`, `map_y`) names the game's pixel. Nearest (Fit, Fill, Whole steps): a screen
row is the game row's pixels picked by `map_x`, written straight into the frame, and a row that
takes the same game row as the one above is a copy of it. Smooth: an area filter on each axis,
a screen pixel that lies over one game pixel is a copy of it, one that straddles two is their
blend in quarters (byte averages, no multiplications); a row is scaled across once into one of
two cached rows, and the screen's rows are copies or blends of those.

**Cost (EL71 emulator, V-Rally's menu redrawn whole at 176x208 and scaled to 240x284, 10 s
windows of `gfx-stats`, `java_write` per write):**

| | default timing | memory timing |
|---|---:|---:|
| unscaled ("Off", 176x208 pixels written) | 0.57 ms | 1.9 ms |
| Fit, nearest pixels (240x284 written) | 2.2 ms | 4.6 ms |
| Smooth: first version (8-bit weights, multiplications) | 12.1 ms | |
| Smooth: quarters, single stores | 9.5 ms | 21.4 ms |
| Smooth: quarters, four pixels a store-multiple | 8.2 ms | 17.9 ms |

Fit writes 1.86 times the pixels of Off, each picked through `map_x`; it costs about a quarter
of Smooth.

The screen's rows are written four pixels at a time with one `stm` (`store4`): the ARM926's
D-cache allocates no line for a store, so single stores to the frame each take a bus cycle of
their own, and in the emulator's memory model, fitted to the phone, about 19 CPU cycles each
against 3.6 a word in a burst. Tried and rejected: blending two of the game's rows down first
and then across (24.7 ms: scaling across, the dearer pass, then runs for every screen row
instead of every game row); eight pixels through a block on the stack and `memcpy` (22.3 ms).
The DIF send of the whole screen (13.4 ms) is the bus's and is the same for any full screen.
Hardware is two to three times slower than the emulator, so a full-frame game pays about 5-7 ms
a frame there for Fit and about 20 ms for Smooth, which is why Smooth is not the default.

**Corpus (base sample, EL71, round 3 as the reference):** the scan finds 87 of the 231 jars
that never ask for the size. 54 of them are centred now (53 working): 23 at 176x208, 14 at
132x176, 7 at 128x128, 6 at 128x160, 2 at 101x80, 2 at 96x65. The others draw over the whole
screen, or never draw a full frame and stay at the top left. No game got worse: the 189 that
worked still work, and 5 more work through fixes made since round 3. Black outside the window
in every screenshot after the first full frame, except where the game showed one of its own
forms or lists (whole screen, as designed). Of the 33 others, 7 draw over the whole screen and
26 never draw a full frame. About ten of those are games still at the top left: they build
the frame from tiles, or through Siemens' `TiledBackground`, so no single call covers it
(Crash Nitro Kart, 2 Fast 2 Furious, Spider-Man, the C55 and M50 Prince of Persia). For them
the option is the way: On at the game's size. **S75 (the 50 jars for 132x176):** the 43 that
worked still work. One game is centred (Dougie Lampkins, 101x80). The others fill the screen as
before.

## The phones' own MIDlets

The preinstalled MIDlets of the S68, E71, EL71, S75 and SL75 (the owner's content sets, the
S68v52 fullflash's FFS and two more S68 dumps; never committed), deduplicated by hash, run with
`test/emu/java_corpus.py` on the matching board (SL75 on the S75, E71 on the EL71), keys pressed,
before and after the fixes of 2026-12-11. Damaged copies were replaced by the same title from
the corpus (NY Nights and PDFViewer cut at 256 KiB; the S68 DVD's six jars unreadable).

| Board | Jars | Work before | Work after | Still failing |
|---|---|---|---|---|
| S68 | 23 | 19 | 19 | Survival Dictionary (A31 build, a substitute): `NullPointerException` in `startApp`; Super Stack Attack (3 builds) needed M3G and plays since D81 (the FFS build rerun on the S68) |
| EL71 | 16 | 12 | 16 | none |
| S75 | 16 | 12 | 14 | none since D81: Super Stack Attack and Vijay Singh Pro Golf needed M3G and play (rerun on the S75) |

What changed:

- **Wappo 2** (all four builds; the owner's EL71) stayed on its splash or threw
  `NullPointerException` in `String.<init>`: its settings key is the `com.siemens.IMEI`
  property, which was null. It is now the phone's IMEI ([java-siemens-api.md](java-siemens-api.md)).
  It then cast the Siemens player's volume control to MMAPI's `VolumeControl`; the Siemens
  controls are MMAPI's too now.
- **Emergency Phone Book** (SL75) needs `com.siemens.mp.lcdui.OptionsMenu`, which FW89 now has,
  and got the Motorola key set; SieFM got the Nokia set. A suite of the Siemens API and no other
  maker's now gets the Siemens set (D73, [java-vendor-api.md](java-vendor-api.md)).
- **Brick Challenge** (the owner's EL71) threw on exit: its menu runs its own `destroyApp` and
  then `notifyDestroyed()`, and MIDP ran `destroyApp` again. A MIDlet that called
  `notifyDestroyed()` gets no more `destroyApp`.
- **NY Nights** (EL71) made its back buffer in a thread its `showNotify` started, and its first
  `paint` came before it ("callback threw NullPointerException"). A thread `showNotify` starts
  now gets up to 0.5 s to ask for its first repaint before the first paint.

`test/java/stock.jar` (FW89's own) checks each of these in `java_test.py`.

What still fails and why (not FW89's to fix, or not yet):

- Survival Dictionary's A31 build reads an array its loader thread has not made yet; it
  depends on the new thread running before `startApp` goes on. The stock S68's own build was
  not available. The SXG75 builds work, with the Nokia set they ask for (`keyPressed` compares
  with -7).
- Races in the apps that the slower VM widens, seen once each and not reproduced: Download
  Assistant (a soft key before its screen is set up, `bc.a` bci 506), News2Mobile (a thread
  reads an array its splash's skip has cleared; the thread ends, the app goes on) and the
  owner's ChessMaster (a key during loading; two minutes of keys in the emulator did not
  repeat it).

## M3G (JSR-184)

FW89's own M3G 1.1 (MIT, D81), written from the JSR-184 specification: the 30 classes of
`javax.microedition.m3g` in `midp20.jar` (services/java/midp/src/javax/microedition/m3g), the
vertex and pixel work in C behind the natives of `fw89.m3g.Render` (services/java/src/m3g.c,
m3g_kni.c). No code from another M3G or rasteriser.

**Who needs it.** Of the phones' own MIDlets, Super Stack Attack (S68, SL75) and Vijay Singh
Pro Golf (SL75); Download Assistant names the classes. Over the corpus (5,332 distinct suites),
123 name M3G classes (2.3%; 70 titles: racing and golf games, pinball, JBenchmark 3D, a few
viewers), all 30 classes; the `Loader` is in 104 of them, `Graphics3D` in 122. Eight suites
name MascotCapsule instead (another API, not M3G, still missing). The stock S68v52, S75v40 and
EL71v45 have M3G too ([java-siemens-api.md](java-siemens-api.md)).

**The Java side** (about 6,100 lines, 34 source files, 170,640 bytes of class files):

- The scene graph with the specification's rules: `Transformable` (T R S M, orientation as a
  quaternion), `Node` (alignment, scope, picking and rendering flags, alpha factor,
  `getTransformTo`), `Group`, `World`, `Mesh`, `MorphingMesh`, `SkinnedMesh` (bones by
  `addTransform`, their rest poses when added, weights normalised per vertex), `Sprite3D`
  (scaled and unscaled, crop and mirroring), `Camera` (parallel, perspective, generic),
  `Light` (ambient, directional, omni, spot, attenuation), `Background` (colour, image, crop,
  border and repeat), the appearance objects, `Transform`, `VertexArray`, `VertexBuffer`,
  `IndexBuffer`, `TriangleStripArray`, `Image2D` (kept as ARGB ints), `Texture2D` (its own
  transform, sizes powers of two up to 1024).
- Animation: `KeyframeSequence` (STEP, LINEAR, SLERP, SPLINE, SQUAD; CONSTANT and LOOP; the
  valid range), `AnimationTrack` for every animatable property, `AnimationController` (speed,
  weight, active interval) and `animate()` blending the controllers' weights; `duplicate()`,
  `find()`, `getReferences()`, user objects.
- `Graphics3D`: binds a MIDP `Graphics` (its clip and translation) or a mutable `Image2D`,
  viewport, depth range, eight lights, immediate mode (`render(VertexBuffer, IndexBuffer,
  Appearance, Transform)`) and retained mode (`render(World)`, `render(Node, Transform)`):
  the scene is walked in Java, the submeshes sorted by layer, blended ones after the opaque.
  `getProperties()` says 2 texture units, 8 lights, 1024 for textures and viewports, no
  mipmaps, no antialiasing, no dithering.
- `Loader`: the whole file format (identifier, sections with zlib through the native
  inflater and Adler-32 checked, every object type 0-22 and external references relative to
  the file), PNG files and PNG data through `Image.createImage` (FW89's PNG decoder). `pick()`
  with the ray from the camera through the viewport (Moller-Trumbore, sprites by their
  rectangle).
- Sine, cosine and tangent are computed in float (`Mat`), written when the VM's `Math.sin`,
  `cos` and `tan` returned garbage ("Doubles").

**The C side** (about 2,250 lines, 29.9 KiB of ARM code in the release image: 24.8 KiB
renderer, 5.1 KiB natives; 2,057 bytes of static RAM for the log2 and exp2 tables). Floats come
in once per draw and become fixed point: each matrix with one shift for all its elements (the
largest just under 2^28), products summed in 64 bits; clip coordinates share one scale per
draw.

- Per vertex: transform (positions with their scale and bias), lighting per vertex in fixed
  point (ambient, diffuse, specular with the half vector, local viewer, attenuation, spot cone
  and exponent, vertex colour tracking, two-sided lighting with the back colour kept), linear
  and exponential fog, two texture units with their texture matrices (projective ones too).
  Morphing and skinning per vertex in C before that (`Render.morph`, `Render.skin`).
- Clipping in homogeneous coordinates against near, far and a guard band four viewports wide
  (Sutherland-Hodgman); x and y inside the guard band need no clipping.
- A scanline rasteriser with the top-left rule (each pixel of a mesh drawn once), the
  attributes' gradients from one reciprocal per triangle: a 16-bit depth buffer (`LEQUAL`,
  write mask, polygon offset), Gouraud or flat shading (the last vertex), perspective-correct
  texture coordinates (exact every 16 pixels, linear between, one 32-bit division per step
  for all coordinates; affine for triangles whose depth barely changes), nearest and bilinear
  filtering, wrap and clamp, the five texture functions with M3G's ALPHA and LUMINANCE cases,
  fog, alpha test, the five blendings, colour and alpha write masks (alpha written only into
  targets with alpha), back- and front-face culling with either winding.
- Backgrounds (colour, image with crop, border or repeat), sprites (projected in Java, drawn
  in C with depth, fog and blending), clears.
- The natives check every array's class and length against what will be read, every index
  against the vertex count and every rectangle against the target; a call that does not fit
  draws nothing (the class is public).

**Memory:** the depth buffer is a Java `short[]` of the target's size (46 KiB at 132x176,
150 KiB at 240x320), made at the first `bindTarget` with depth; 80 bytes per vertex of
scratch; textures as ARGB ints (4 bytes a texel). m3g.jar's two scenes take 0.45 MB of the
Java heap on the EL71 with the classes, the depth buffer and the test's 128x128 image.

**Speed** (debug images, emulator default timing, the dynamic compiler on, m3g.jar's scenes
on the whole screen; not a phone's speed):

| Board | Screen | immediate (lit, textured, bilinear, fog, one blended quad) | world (`.m3g`: background image, cube, morphing, skinned, sprite) |
|---|---|---|---|
| EL71 | 240x320 | 10.8 fps | 16.1 fps |
| S75 | 132x176 | 32.6 fps | 42.0 fps |

An empty frame costs 12 ms of that on the EL71 (bench.jar's "frames"). The first measurement
was 8.4 and 4.9 fps on the EL71: a 64-bit division per background pixel and four per 16
texels were the cost.

**Tests:**

- `test_m3g` (C, host, ASan/UBSan): the renderer against a reference in doubles (2D homogeneous
  rasterisation, no clipping, perspective-correct by construction): Gouraud, depth, a textured
  floor to the horizon through the near plane, a triangle far outside the guard band, at most
  2-4% of pixels differing (at edges); every pixel of a split quad drawn once; lighting, both
  fogs, blending, alpha test, culling, sprites, backgrounds, morphing and skinning against
  their formulas.
- `test/java/m3g.jar` (test/java/midlets/m3g): API checks (properties, `Loader`, `find`,
  `duplicate`, animation, `pick`), four frames drawn into a 128x128 image and hashed, the frames
  per second of both scenes. `scene.m3g` is written by tools/java/m3g_scene.py from the file
  format (a zlib section, every object made there).
- `test_m3g_java.py` (host, JDK 8): the class library with the C renderer behind JNI
  (test/host/java/m3g_jni.c) runs m3g.jar through the application manager; `java_m3g.py`
  (`check.sh` on the EL71 and S75) runs it in the emulator. The frames are bit-identical on
  the JDK, the EL71 and the S75.

**The corpus** (`java_corpus.py` on the S75, its 85 M3G titles: one jar per title from the
123 suites, with the phones' own builds; keys pressed, screenshots at 3, 3.7, 10 and 20 s):

| | draws and animates or answers keys | draws only | exception | stuck | out of memory |
|---|---|---|---|---|---|
| before (the S75 image of 2026-12-11 02:42, no M3G) | 8 | 0 | 51 | 25 | 1 |
| after | 76 | 1 | 6 | 1 | 1 |

Of the six exceptions after, FreeFlight computed its camera with the VM's wrong `Math.sin`
(a NaN in the camera's transform, so `render(World)` threw `ArithmeticException` as the
specification says; Rodent Panic, counted as drawing, ended the same way in play). Since the
VM's doubles were fixed ("Doubles" below) both play: FreeFlight takes off and banks over its
3D runway, Rodent Panic plays its first level (S75, by hand, no exception). The other
five are not M3G's: Bluetooth, `CommConnection`, a `GameCanvas` subclass whose `getWidth()`
runs before its constructor, a `NullPointerException` in `startApp`, and Download Assistant's
record store path ("no root"). Super Stack Attack (the S68's build on the S68, the SL75's
and M75's on the S75) and Vijay Singh Pro Golf (SL75) were played further by hand: the crates
fall and stack in 3D, the golf game's shot view draws its 3D course.

The VM's `Math.sin`, `cos` and `tan` were wrong when M3G was written; that is fixed
("Doubles"). M3G keeps its own float sine and cosine (`Mat`): its frames are the same on the
JDK and the phones either way.

**Licences** (checked 2026-12-11; FW89's image is GPL-2.0-only through phoneME, D61):

| Source | What | Licence | Usable |
|---|---|---|---|
| J2ME-Loader (`javax/microedition/m3g`, about 40 Java files) | an M3G in Java, for Android | Apache-2.0 | no: Apache-2.0 does not combine with GPL-2.0-only |
| freej2me-plus | MascotCapsule, no M3G | GPL-3.0 | no |
| KEmulator nnmod | M3G over OpenGL (LWJGL) and Swerve | none stated; partly decompiled code | no |
| TinyGL (F. Bellard) | a software OpenGL 1.x subset: depth buffer, Gouraud, perspective-correct textures, about 40 KB of code | zlib-like | yes, as the rasteriser under FW89's own M3G |
| PortableGL | a software OpenGL 3.x-like rasteriser, one C header | MIT | yes, as the rasteriser (larger than needed) |
| the fplinux MascotME patches | MascotCapsule, not M3G | MIT | not for M3G |
| m3gcore (github.com/toaarnio/m3gcore; Nokia Research Center 2003-2005, released through the Symbian Foundation; checked 2026-12-12) | Nokia's M3G 1.1 engine in C, about 40 files; the Java bindings and the GL module are separate (`m3g_symbian_gl.cpp` points to an OpenGL ES back end) | EPL-1.0 (source headers; no LICENSE file) | no: EPL-1.0 does not combine with GPL-2.0-only |

No permissively licensed M3G existed that fits; FW89's is its own, rasteriser included (D81).

## Doubles

phoneME's ARM configuration (linux_arm.cfg) kept a double's high word first, the layout of the
old FPA floating point, which the GCC of 2007 used for C doubles too. FW89's compiler is EABI,
soft float: a double is low word first, in memory and in r0/r1. The VM's own soft-float
routines (the interpreter's generated `jvm_dadd`, `jvm_dmul`, ...), its Java stack and the ROM
used the VM's order, every double constant of its C++ the compiler's: fdlibm's polynomial
tables in `sine_kernel`, `cosine_kernel`, `tangent_kernel` and `ieee754_rem_pio2`, `one`,
`huge` in ceil and floor. So `Math.sin(0.5)` was 3.4e125, `cos(0)` 5.3e-315 (1.0 word-swapped),
`ceil(-0.5)` -0.5; `sqrt` was right (no constant on its path), and so was every double that
only passed through.

The build now gives phoneME `ALWAYS_LSW_FIRST_FOR_DOUBLE=true` (its own switch, for the ARM
ports whose compiler has the low word first): the loop generator, the ROM generator and the VM
take the low word first, and the generated soft float, the ROM's doubles and the compiler's
code follow (tools/java/build_phoneme.py). Two more bugs came out with the test:

- `(double)Long.MAX_VALUE` was negative and `(float)Long.MIN_VALUE` -0.5: `jvm_l2d` and
  `int64_to_float32` rely on signed overflow wrapping (`hi++` of 0x7fffffff, `-a` of the
  smallest long), which GCC may assume never happens. The VM's C++ is built with `-fwrapv`.
- `ceil(2147483647.5)` was 2147483644: phoneME's ceil and floor test the carry out of the low
  word with a signed compare, fdlibm with an unsigned one (patch 0015).

**Test:** `test/emu/java_math.py` (`check.sh`, EL71) runs `test/java/math.jar` (MathCLDC:
CLDC 1.1's `Math`, `Double` and `Float`, the casts, the arithmetic bytecodes, `ldc2_w` and the
ROM's constants, on edge cases: zeros, subnormals, the limits, NaN, the infinities, large
arguments of the trigonometric functions) with the compiler and with `/data/fw89var/java/nojit`. Each
of the 40 passes must give the first pass's results (the later ones run compiled), and every
value must be the host JDK 8's bit for bit (1235 values, 83 strings), except sine, cosine and
tangent, which may be one unit in the last place off, as Java allows: phoneME's tangent kernel
is fdlibm's before its 2004 fix, and five of the test's tangents are one ulp from `StrictMath`
(the owner, 2026-12-12: left as it is, within what Java allows).
CLDC's parser refuses "NaN" and "Infinity", which the JDK's takes; the test leaves them out.

## Building and running

```sh
export FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin
python3 tools/fw89.py build --board el71 --debug                         # build/el71-debug/
# The VM of another tree instead of building it again (the same NuttX headers, commit, patches):
FW89_PHONEME_PREBUILT=/workspace/FW89/build/sgold2-240x320/phoneme \
  python3 tools/fw89.py build --board el71 --debug
python3 tools/java/build_midlets.py                                      # test/java/*.jar
mkdir -p tmp/data-java/java && cp test/java/*.jar test/java/*.jad tmp/data-java/java/
python3 tools/fw89.py flash --board el71 --debug --data-dir tmp/data-java
python3 tools/emu/emu.py start phoneme-java --device siemens-el71 --flash build/el71-debug/flash.bin --serial
fw89 java run hello-cldc.jar HelloCLDC          # on the console; fw89 java status, fw89 java output
fw89 j2me run hello                             # the Java app comes to the front with the MIDlet
```

The VM is built by `tools/java/build_phoneme.py` (development.md, Java): its generators and the
preverifier are 32-bit x86 host programs, which the host must be able to run
(`scripts/setup-toolchain.sh`); the build's first one to run is the preverifier, and when it
cannot start the build says so. `FW89_PHONEME_PREBUILT=DIR` skips building the VM for a finished
output of another tree whose `BUILD.json` matches (the preverifier is taken from it when
`build/tools/preverify` is missing).

### Where to put games

The user's side is [java-games.md](java-games.md). FW89's folder for games is `Java`
(`FW89_JAVA_FOLDER`; the phone's is `FW89_JAVA_DIR`, `/data/Java`), on the phone and on the card,
a folder per game holding its `.jar` and `.jad` (`/data/Java/Chess/Chess.jar`): the owner's
decision of 2026-12-17 (D68). The Java app's list holds the jars of the phone's and the card's
`Java`, and of the stock firmware's folders: `Games` and `Applications` on the phone's FFS and on
the card, and on the SGOLD phones `/data/Java/jam/Games` and `/data/Java/jam/Applications`. A
suite is a jar in a folder of its own there, or a jar right in it; at most 128 in all, in name
order. A jar right in `/data/Java` runs by its name (`fw89_java_run`, `fw89 java run`), every
other one by its path, as from Files below.

- **FW89's own files** (record stores, each suite's options, the developer switches `nojit`,
  `jazelle`, `nojazelle`, `trace`, `fatal`, `hang`) are in `/data/fw89var/java`
  (`JAVA_OWN_DIR`), under `/data/fw89var`, where every file FW89 writes for itself goes (D113),
  so that `Java` holds only the user's games. They were in `/data/java` before, which on the phone's FFS is the same
  folder as `/data/Java`; as no image of FW89 has been released, nothing is moved from there.
- **The stock layout.** Every EL71 and E71 dump checked (31, read with sieffs's `sieffsimg`) keeps
  its suites in `/Applications/<Name>/<Name>.jar` and `/Games/<Name>/<Name>.jar` at the root of
  FFS_0, beside their `.jad`; `/System/Java/Data/...` holds each suite's own data (its icon,
  its files), not jars, and no dump has a root `Java` folder of suites (one has an empty
  `/java`). No string of the stock EL71 v45 names a Java folder on the card's drive `4:\`.
  The S66's stock FFS has `Java/jam/Games` and `Java/jam/Applications`; there `/data/Java`
  is the stock firmware's own `Java` folder, beside whose `jam` FW89's game folders go.
- **Case.** sieffs folds case as the stock does (`/data/Java` is `/data/java`). NuttX's FAT
  folds only 8.3 names and matches long names exactly (`fat_cmplfnchunk`), so the app finds the
  card's folders by listing its root and comparing names without case (`load_named`), and
  makes the card's `Java` only when no folder of that name in any case is there.
- **Made at boot.** javad's thread makes `/data/Java` when `/data` is mounted and it is
  missing (`javad: made /data/Java 0`), so that it shows in Files on a phone whose drives were
  erased; the boot line `javad: /data/Java` names it. No stock folder (`Games`,
  `Applications`) is made. The card's `Java` is made when the list is built with a card
  mounted.
- **Empty.** With no suite found the list says "No Java games yet" and "Put each game's .jar and
  .jad into a folder of its own in Java, on the phone or the memory card".
- **A `.jad` opened** (Files, or `fw89 j2me open PATH.jad`) runs the jar it names: the last
  path element of `MIDlet-Jar-URL` (query and fragment cut), looked for beside the `.jad`, else
  the `.jad`'s own name with `.jar`; "The .jar of this .jad is not beside it" when neither is
  there. That `.jad` describes the run (a CLDC `Main-Class`); the VM reads the `.jad` of the
  jar's own name for the suite's attributes, as before.

### The list's icons

Each row leads with the suite's own icon (`apps/j2me/icon.c`): the file `MIDlet-Icon` names in the `.jad`, else in the jar's manifest,
else the icon of the first `MIDlet-1` entry (`name, icon, class`) of either; a leading `/` is
left out, and a name that matches no entry exactly is looked up again ignoring case. The jar is
read as a zip: its central directory (up to 256 KiB), then the manifest (lines that start with a
space continue the one before, as `jar` wraps them at 72 bytes) and the icon (up to 256 KiB),
each inflated whole with `fw89_inflate`. The icon is decoded from memory with
`fw89_picture_open_mem` (SDK 0.23; any format of `fw89/picture.h`, PNG in practice) into the
list's picture square, the cover thumb's size (22 px on the S75, 36 px on the EL71), keeping
its aspect, over the theme's raised colour; one of up to half that size is grown by whole
pixels (a 16x16 icon shows at 32x32 on the EL71). A jar without an icon, or whose icon can't be
read or decoded, shows a star.

Only the rows on screen ask for their icon. A thread of the app's, below the UI thread's
priority, decodes them one by one, the newest request first, and the list's rows are made again
(`fw89_list_refresh`) when some are ready (polled every 100 ms). The icons stay in RAM while the
app runs (at most 96, 2.5 KiB each on the EL71); a theme with another raised colour decodes
them again. No file cache is kept: on the emulator a game-sized jar (400 classes, 150 KB, a
64x64 icon) takes about 20 ms, test/java's small ones 0-10 ms (`fw89 j2me icons` prints each
jar's time; 29 jars in 240-260 ms on the EL71 and the S75), so writing a cache to the FFS would
cost more than it saves. `fw89 j2me wait` waits for the icons asked for and shows them (the
tests); `test/emu/java_icons_test.py` checks the icons on both boards against goldens.

A jar anywhere runs from Files: choosing it starts it as the list would, with the
`.jad` of the same name beside it (`.jad` for `.jar`; none: a MIDlet suite). Its record stores
are named after the file, as a listed jar's are. The SDK's `fw89_java_run` takes the absolute
path; a bus message is too short for one, so the SDK stages it in `fw89_java_core` and javad
takes it with the request (`JAVA_REQ_PATH`, `services/java/include/java/java.h`). A jar
whose name or path is too long for that (over 39 bytes of name, 255 of path, or a `;`, the
classpath's separator) is offered for installing: Files copies it and its `.jad` into a folder of
its own in `/data/Java`, named after the `.jad`'s `MIDlet-Name` (else the jar's name; cut to 33
bytes, without the characters a name on the FFS can't hold), the jar's name cut to fit
`FW89_JAVA_NAME_MAX` (39 bytes), and runs it from there. A folder of that name already there is
used, with a free name for the jar in it.

One program runs at a time. Starting another jar while one runs (from the list or from Files)
asks "Stop the program?" with both names; Stop ends the running one and starts the new
one once it has ended, Cancel goes back. Choosing the running jar again brings its screen back.
While a jar runs, the switcher shows its `MIDlet-Name` (or its file name) instead of "Java"
(`fw89_app_set_label`, SDK 0.9). A dialog over a MIDlet's full screen gets the softkey bar for
as long as it is open.

A minimized run (END, or another app chosen in the switcher) goes on as it was: the
MIDlet is not told, its threads, timers and frames go on, and nothing it draws is shown until
Java is back in front. Only the phone's clock changes: Java's pause and resume call
`fw89_java_shown()` (SDK 0.16), and javad drops its 52 MHz idle floor while the run is hidden
(D70). A call screen or the open switcher in front of Java does not count as minimized.

Every image carries `build/midp20/midp20.jar` as `/rom/midp20.jar` (`JAVA_MIDP_JAR`): a ROMFS
image (`tools/romfs.py`) the board mounts read only (`os/nuttx/boards/pmb887x/src/fw89_rom.c`,
D68), read in place; nothing is copied to `/data`. javad makes `/data/fw89var/java/rms` when a MIDlet
starts. What the
build needs (JDK 8, `gcc-multilib`, `g++-multilib`) is in [development.md](development.md),
"Java (in every image)"; the host-side facts that
made it work (the natives in ARM code, the compiler and its cache maintenance, the trace file)
are there too.

In the emulator `fw89 test-cfg hold=1` keeps the screen on for a run of screenshots. If the
automatic keypad lock is set (it is off by default) and the phone sat on the idle screen, hold
`#` to unlock (`emu.py key NAME kp_divide:1300`) after a key woke the screen.

## Next steps

1. CLDC 1.1's `Math` has no `asin`, `acos`, `atan`, `atan2`, `exp`, `log`, `pow`; the VM has
   fdlibm's `asin`, `acos`, `atan` and `atan2` (`jvm_fplib_*`) but no native for them.
   `Double.parseDouble` refuses "NaN" and "Infinity" ("Doubles").
2. Stock jars and games: networking, MascotCapsule 3D, GIF and BMP in
   `createImage`, MIDI and WAV players and a vibrator driver
   ([java-siemens-api.md](java-siemens-api.md)).
3. The compiler's CSE miscompile ("The dynamic compiler"): find the method, then turn CSE on
   again if it gains anything. Jazelle: the owner's probe results decide the back end.
4. A wrong pointer in the VM: it needs a signal for data aborts in NuttX.
5. Games that ask for the canvas size and still draw a smaller one are left at the top left
   unless their "Centre on screen" option is on ("Screen size" above).
6. Full stack traces for the VM's own NullPointerExceptions on the phone (they stop at the
   outermost frames), for the games that still throw one ("Games" above).

### Library fills on SGOLD2

The board enables the NuttX word-at-a-time implementation for lib_memset.o.
With the EL71 emulator's memory timing enabled, alternating otherwise identical
debug links gave Java Bench totals of 3040/3000/3210 ms with byte fills and
2890/2830/2720 ms with word fills. All six runs passed scene 3781214b and
the PNG check. This is a whole-benchmark result, including Java and display
work, and does not predict the speed of a single fill on a phone.
