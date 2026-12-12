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
| phoneME (CLDC VM, CLDC class library, PCSL, preverifier) | `third_party/phoneme` (submodule) | pinned, with thirteen build patches (`third_party/j2me/patches`) |
| FW89's build of it | `tools/java/build_phoneme.py` | cross-builds for ARM against NuttX's headers; the VM interprets and compiles often-run methods to ARM code (its dynamic compiler, "Speed"), its class library is ROMized |
| FW89's MIDP 2.0 | `services/java/midp/src` (193 sources: MIDP 2.0, the Siemens API, JSR-75, the classes of JSR-135 and WMA; [java-siemens-api.md](java-siemens-api.md)), `tools/java/build_midp.py` → `/rom/midp20.jar` (328 KiB, in the image, D68) | runs on the phone |
| The VM's host | `services/java`: `vm.c` (the `JVMSPI_*` contract, the slave-mode loop), `javacall.c`, `midp.c` (the MIDP natives), `javad.c` (the daemon on the bus), `frame.c` | runs programs, again in the same boot |
| The SDK | `fw89/java.h` (SDK 0.8, the stuck state 0.14, a suite's options 0.15, shown or minimized 0.16): run, stop, status, output, key, frame, shown; `FW89_EV_JAVA` | in every image; without the VM (host builds) the calls fail with -ENOENT |
| The app | `apps/j2me` ("Java"): the jars of `/data/java`; a CLDC program's output; a MIDlet's full-screen frame. Files opens a jar anywhere else (the card, any folder) here: it runs with the `.jad` beside it, and Back from its screen returns to Files | in every image, after the browser in the menu |
| Tests | `test/java/*.jar` with `.jad` (`tools/java/build_midlets.py`); `test/host/java` (the host test with a golden); `test/emu/java_test.py`, `test/emu/java_kill_test.py`, `test/emu/java_hidden_test.py` | on the phone and on the host |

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
  decoder (`jpeg.c`) on `test/host/java/data`. ctest `java.test_javad` runs
  javad's stop of a MIDlet on lib/bus with a stub VM: the answer comes once the MIDlet has
  ended, not after `JAVA_MIDLET_STOP_MS`; then `javad_stop()` ends javad, and none of its
  queues are left in `/dev/mqueue` (it refuses while a run exists, whose VM uses them).
- **The kill test**, `test/emu/java_kill_test.py --board B` (about a minute): once the phone
  has registered, `spin.jar`, whose thread and `destroyApp()` compute without end, is closed
  from the switcher six times. Each stop takes 1.06–1.12 s by the phone's clock, and from the
  second on the free heap is the first's (within a few bytes) with telephony up (EL71:
  12 894 208 bytes free, largest block 12.82 MB; S75: 12 740 272 and 12.42 MB; S68:
  13 016 488 and 12.70 MB; the first run of a MIDlet keeps its frame buffer), and the next
  MIDlet would get the heap it got before the runs (`fw89 free`, 6 MiB on all three: the heap
  in one block, the 1.5 MiB reserve free anywhere). `hello.jar` then shows its
  own screen (`goldens/java-hello.png`). A run that does not take its stop (the debug images'
  file `/data/java/hang`) is reported stuck, Java says so instead of starting another, and
  once it has ended `hello.jar` runs again.

## What does not run, and why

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
  The S68's Super Stack Attack needs M3G
  (`NoClassDefFoundError: javax/microedition/m3g/Mesh`; "The phones' own MIDlets" below has
  the content sets of the S68, E71, EL71, S75 and SL75). AMF Xtreme Bowling
  has no `MIDlet-1` (and needs M3G). Sound, vibration, networking and messaging do nothing or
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
  The VM runs below every other thread (SCHED_FIFO priority 50, the rest have 100), so a loop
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
  switch of debug images: a file `/data/java/fatal` makes the next run report one.
  **Not covered:** a wrong pointer in the VM or the interpreter (a data abort: NuttX stops
  the phone for every task's, there is no signal for it in this configuration), and what the
  VM's own asserts would catch, which the build has off.
- **Speed:** the VM's dynamic compiler turns often-run methods into ARM code in the Java heap
  (`/data/java/nojit` turns it off); drawing and PNG decoding are native ("Speed" below).
  `HelloCLDC`'s 200 000 iterations took about 440 ms interpreted.
- **Sizes:** the Java heap is 1 MiB for a CLDC program and 6 MiB for a MIDlet suite, the VM's
  thread has a 320 KiB native stack; the VM makes the EL71 debug image about 0.9 MB larger.

## Sound

MIDI is played the way the stock phones play it: by the DSP's synth, with the stock instrument
bank (D75, [audiod.md](audiod.md) "MIDI"). `fw89.midp.MidiSound` is the one engine every API
goes through:

- **MMAPI** (`javax.microedition.media`, and the Siemens copy in `com.siemens.mp.media`):
  `Manager.createPlayer` of a stream, of a resource locator (`"x.mid"`, `"/x.mid"`,
  `"resource:/x.mid"`) or of a file (`file:///0:/x.mid`) gives a playing player when the data
  is an SMF, whatever content type the game names (games write `audio/x-midi`, `audio/mid` or
  nothing); `device://tone` and `audio/x-tone-seq` data play tone sequences (`ToneControl`,
  converted to an SMF by `lib/midi`'s `midi_from_tones`). `setLoopCount`, `VolumeControl`
  (level and mute), `setMediaTime`, `getMediaTime` and `getDuration` work; listeners hear
  `STARTED`, `END_OF_MEDIA` (at the end of each loop, as MMAPI says) and `STOPPED`, on the event
  loop's thread. Other types stay silent players.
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
step above with its events) and checks that the capture sounds.

## Games

Games written for J2ME phones of 2003-2007 (Siemens, Nokia, Sony Ericsson, Samsung, Motorola),
run end to end in the emulator by `test/emu/java_corpus.py`. The jars are not in the tree: they
come from the owner's archives in `/workspace`, deduplicated by SHA-256, and the lists, results
and screenshots stay in `tmp/java-corpus/` (names and hashes only).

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

- **3D**: MascotCapsule micro3D (6 jars, Sony Ericsson's 3D) and M3G (1): no 3D renderer;
  out of scope for now.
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
3. **PNG** (`Native.pngDecode`): the IDAT is inflated by lodepng's zlib (already linked) and
   unfiltered and converted in C; Java's inflater stays the fallback. This fixed three decoder
   bugs, covered by test_midp.py and bench.jar: opaque white in a PNG without tRNS became
   transparent, an RGB tRNS colour was read from the wrong bytes, 16-bit samples were indexed
   wrongly.
4. **The frame flush** (frame.c's ARGB to RGB565) is compiled ARM -O2: frames 940 to 620 ms on
   the EL71, 270 to 180 on the S75.

**JBenchmark 1.0.3**, S75, emulator default mode: 1746-1769 before, **10596** after (Text 3412,
2D Shapes 1047, 3D Shapes 1756, Fill 741, Animation 3640). On the phone, expect less: the
emulator's default mode is faster than the phone's memory.

**Cost:** about 9.8 KiB of ARM code (gfx.c, gfx_kni.c; lodepng was linked already), no RAM
besides the inflated IDAT of the PNG being decoded (freed after).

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
- **`/data/java/nojit`** turns the compiler off for the runs after it (`UseCompiler`), the way
  back for a program it doesn't run right.

Two fixes came out of it. A line far outside the screen is clipped before it is drawn
(`gfx_line`: those garbage lines took minutes in one native call, and the VM's time slice never
ended). The MIDlet heap's probe no longer asks for the reserve next to the heap
(`java_midp_heap_bytes()`): a block another service allocated during a run could split the
free memory, and the next MIDlet got 4 MiB.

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

**A back end, if the probe runs bytecode** (a sketch; not started):

1. phoneME has the switch: `ENABLE_JAZELLE` (BuildFlags.hpp) forces
   `ENABLE_INCREASING_JAVA_STACK`, a dispatch table aligned and padded as the hardware reads
   it, bytecode flushing, no stack tags, no TOS caching, and the compiler's
   `CompilerJavaStackDirection = 1`. Its ARM code (src/vm/cpu/arm/jazelle in Sun's tree) is
   not in the open source. The ARM generator and the compiler already take
   `JavaStackDirection > 0` (CodeGenerator_arm.hpp, Addressing_arm.hpp).
2. The interpreter's register use is Jazelle's already (r5 table, r6 stack, r7 locals, r8
   constant pool, lr bytecode pointer, hw/stock-java.md fact 2). Missing: frames for an
   upward stack (the generator's increasing-stack path, untested on ARM), a dispatch of
   `ldrb r12,[lr]; ldr r12,[r5,r12,lsl #2]; bxj r12` instead of `ldr pc`, the special handlers
   at table + 0x400, c3 = 0x1200 for phoneME's arrays (the stock's value), and the
   configuration answer on every switch to the VM's thread (JOSCR.CV is cleared on a context
   switch).
3. The rest of the VM must not see the change: GC stack walking, exceptions, the compiler's
   frames all read the Java stack; with `ENABLE_INCREASING_JAVA_STACK` they read it upward.
4. Expected gain: the stock's software path in memory timing (2223) against its phone (2500)
   suggests little; the compiler (above) already gains more. A back end is worth it only if
   the phone's results with the compiler fall short.

What the owner runs: tmp/NEXT-java-jazelle.txt (in the task's worktree).

**Tried or studied, not taken:**

- **The VM's product build** (`FW89_PHONEME_BUILD=product`: `-DPRODUCT`, the VM's flags
  become constants): no measurable speed (CPU microbenchmark 8180 against 8210 ms,
  interpreted), 251 KiB less flash and 19 KiB less static RAM in the debug image, but the trace
  file and the VM's internal error messages go. Not taken; the switch stays for experiments.
- **Profiling the interpreter** (`java_bench.py --profile N`): in default mode the time is
  spread over the generated templates and the runtime, nothing to hoist by hand. In memory
  mode the picture is the emulator gap above, not the phone's. With the compiler on, the
  interpreter's speed matters less, so SRAM or TCM placement and EBU timing were not tried.
- **The fplinux phoneME patches** (alpine/aports/fplinux-phoneme): GPL-2.0-only, so no code is
  taken. Ideas noted, not implemented: skip `System.gc()` with no weak references and a
  quarter of the heap free, a jar index by name hash, a faster stack-map search in the
  verifier. The interpretation log stays: the compiler chooses its methods from it.

## Screen size

A canvas (`Canvas`, `GameCanvas`, Nokia's `FullCanvas`, Siemens' `GameCanvas`) is shown in a
window of the screen, centred, the rest black (D74). Forms, lists, alerts and text boxes have
the whole screen. Each suite has a "Centre on screen" option: Options (left softkey) on a
MIDlet in the Java list, or `fw89 j2me centre NAME auto|off|WxH` on the console. It is kept in
`/data/java/options/NAME` (`centre=auto|on|off`, `size=WxH`; `fw89_java_options_get`/`set`,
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

The window is javad's (`java_frame_window`, `services/java/src/frame.c`): the parts of the
frame outside it are black and stay so, and a flush writes inside it only. Keys carry no
position, so a centred game gets them unchanged. FW89's phones have no touch screen
(`hasPointerEvents()` is false), so there are no pointer positions to move. The commands' menu
over a canvas opens in the middle of the game's window.

On the S75 and S68 (132x176) nothing changes for a game of their size: its full frame is the
screen. A 128x128 or 128x160 game is centred there too.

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
| S68 | 23 | 19 | 19 | Super Stack Attack (3 builds): M3G; Survival Dictionary (A31 build, a substitute): `NullPointerException` in `startApp` |
| EL71 | 16 | 12 | 16 | none |
| S75 | 16 | 12 | 14 | Super Stack Attack, Vijay Singh Pro Golf: M3G |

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

- M3G: below.
- Survival Dictionary's A31 build reads an array its loader thread has not made yet; it
  depends on the new thread running before `startApp` goes on. The stock S68's own build was
  not available. The SXG75 builds work, with the Nokia set they ask for (`keyPressed` compares
  with -7).
- Races in the apps that the slower VM widens, seen once each and not reproduced: Download
  Assistant (a soft key before its screen is set up, `bc.a` bci 506), News2Mobile (a thread
  reads an array its splash's skip has cleared; the thread ends, the app goes on) and the
  owner's ChessMaster (a key during loading; two minutes of keys in the emulator did not
  repeat it).

## M3G (JSR-184): not there, the assessment

**Who needs it.** Of the phones' own MIDlets, Super Stack Attack (S68, SL75) and Vijay Singh
Pro Golf (SL75) end at start with `NoClassDefFoundError`; Download Assistant names the classes
but has not reached them in a run. Over the corpus (5,332 distinct suites), 123 name M3G
classes (2.3%; 70 titles: racing and golf games, pinball, JBenchmark 3D, a few viewers). They
name all 30 classes of the API; the `Loader` (`.m3g` files) is in 104 of them, `Graphics3D`
in 122. Eight suites name MascotCapsule instead (another API, not M3G).

**The stock phones have it.** S68v52, S75v40 and EL71v45 each name all 30
`javax/microedition/m3g` classes in their ROMized class lists, with the `M3G_*` object type
names of the file format ([java-siemens-api.md](java-siemens-api.md)). Which engine they
used is not known (no vendor string found).

**What a minimal M3G would take** (estimates, not measured):

- **Java side** (in `midp20.jar`, MIT): the 30 classes as the specification defines them:
  the scene graph (`Object3D`, `Node`, `Group`, `World`, `Mesh`, `Sprite3D`, `Camera`,
  `Light`), the appearance objects, `Transform` (4x4 float matrices; CLDC 1.1 has float),
  animation (`KeyframeSequence`, `AnimationTrack`, `AnimationController`), `RayIntersection`
  and the `Loader` for the `.m3g` format (sections may be zlib-compressed: FW89's inflater
  reads them). Roughly 6,000-8,000 lines; 60-100 KiB of class files in the ROM jar.
- **Native side** (in `services/java`, C, MIT): the per-vertex work (transform, lighting,
  clipping) and the rasteriser: flat and Gouraud triangles, a 16-bit depth buffer,
  perspective-correct textures (`Texture2D`: nearest and bilinear, wrap and clamp, the
  blend modes), `CompositingMode` blending and alpha test, into the MIDP `Graphics` target.
  Roughly 3,000-5,000 lines, 30-50 KiB of ARM code. Interpreting the scene graph walk in
  Java is fine; the vertex and pixel work must be C, since the interpreter runs everything
  else (HelloCLDC's 200,000 iterations take 440 ms).
- **Memory:** a depth buffer of 46 KiB at 132x176 and 150 KiB at 240x320, plus the meshes and
  textures of the game (a few hundred KiB, in the MIDlet's 6 MiB heap).
- **Speed** (ARM926 at 104 MHz, the emulator is not a measure of it): a textured, depth-tested
  pixel costs about 20-40 cycles in C, so filling the screen once takes about 0.5-1 M cycles
  at 132x176 and 1.5-3 M at 240x320; a few hundred triangles at about 1-2 k cycles each add
  0.5 M. That allows about 20-30 frames per second at 132x176 and 10-20 at 240x320 for the
  small scenes these games draw, if the Java side stays out of the per-vertex loop.

**Licences** (checked 2026-12-11; FW89's image is GPL-2.0-only through phoneME, D61):

| Source | What | Licence | Usable |
|---|---|---|---|
| J2ME-Loader (`javax/microedition/m3g`, about 40 Java files) | an M3G in Java, for Android | Apache-2.0 | no: Apache-2.0 does not combine with GPL-2.0-only |
| freej2me-plus | MascotCapsule, no M3G | GPL-3.0 | no |
| KEmulator nnmod | M3G over OpenGL (LWJGL) and Swerve | none stated; partly decompiled code | no |
| TinyGL (F. Bellard) | a software OpenGL 1.x subset: depth buffer, Gouraud, perspective-correct textures, about 40 KB of code | zlib-like | yes, as the rasteriser under FW89's own M3G |
| PortableGL | a software OpenGL 3.x-like rasteriser, one C header | MIT | yes, as the rasteriser (larger than needed) |
| the fplinux MascotME patches | MascotCapsule, not M3G | MIT | not for M3G |

No permissively licensed M3G exists that fits. The choice is FW89's own M3G (MIT), written
from the JSR-184 specification, with either its own rasteriser or TinyGL's. That is the
owner's decision.

## Building and running

```sh
export FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin
python3 tools/fw89.py build --board el71 --debug                         # build/el71-debug/
python3 tools/java/build_midlets.py                                      # test/java/*.jar
mkdir -p tmp/data-java/java && cp test/java/*.jar test/java/*.jad tmp/data-java/java/
python3 tools/fw89.py flash --board el71 --debug --data-dir tmp/data-java
python3 tools/emu/emu.py start phoneme-java --device siemens-el71 --flash build/el71-debug/flash.bin --serial
fw89 java run hello-cldc.jar HelloCLDC          # on the console; fw89 java status, fw89 java output
fw89 j2me run hello                             # the Java app comes to the front with the MIDlet
```

The Java app's list holds the jars in `/data/java` and, as the stock firmware keeps them, those
in `/data/Applications` and `/data/Games` on the phone's FFS: a jar there, or in a folder of its
own there (`/data/Games/Chess/Chess.jar` with its `.jad`), at most 64 in all, in name order.
Those run by their path, as from Files below.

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
read or decoded, keeps the Java icon.

Only the rows on screen ask for their icon. A thread of the app's, below the UI thread's
priority, decodes them one by one, the newest request first, and the list's rows are made again
(`fw89_list_refresh`) when some are ready (polled every 100 ms). The icons stay in RAM while the
app runs (at most 96, 2.5 KiB each on the EL71); a theme with another raised colour decodes
them again. No file cache is kept: on the emulator a game-sized jar (400 classes, 150 KB, a
64x64 icon) takes about 20 ms, test/java's small ones 0-10 ms (`fw89 j2me icons` prints each
jar's time; 29 jars in 240-260 ms on the EL71 and the S75), so writing a cache to the FFS would
cost more than it saves. `fw89 j2me wait` waits for the icons asked for and shows them (the
tests); `test/emu/java_icons_test.py` checks the icons on both boards against goldens.

A jar outside `/data/java` runs from Files: choosing it starts it as the list would, with the
`.jad` of the same name beside it (`.jad` for `.jar`; none: a MIDlet suite). Its record stores
are named after the file, as a listed jar's are. The SDK's `fw89_java_run` takes the absolute
path; a bus message is too short for one, so the SDK stages it in `fw89_java_core` and javad
takes it with the request (`JAVA_REQ_PATH`, `services/java/include/java/java.h`). A jar
whose name or path is too long for that (over 39 bytes of name, 255 of path, or a `;`, the
classpath's separator) is offered for installing: Files copies it and its `.jad` into
`/data/java`, the name cut to fit `FW89_JAVA_NAME_MAX` (39 bytes), and runs it from there.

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
D68), read in place; nothing is copied to `/data`. javad makes `/data/java/rms` when a MIDlet
starts. What the
build needs (JDK 8, `gcc-multilib`, `g++-multilib`) is in [development.md](development.md),
"Java (in every image)"; the host-side facts that
made it work (the natives in ARM code, the compiler and its cache maintenance, the trace file)
are there too.

In the emulator `fw89 test-cfg hold=1` keeps the screen on for a run of screenshots. If the
automatic keypad lock is set (it is off by default) and the phone sat on the idle screen, hold
`#` to unlock (`emu.py key NAME kp_divide:1300`) after a key woke the screen.

## Next steps

1. Stock jars and games: networking, M3G (JSR-184) and MascotCapsule 3D, GIF and BMP in
   `createImage`, MIDI and WAV players and a vibrator driver
   ([java-siemens-api.md](java-siemens-api.md)).
2. The compiler's CSE miscompile ("The dynamic compiler"): find the method, then turn CSE on
   again if it gains anything. Jazelle: the owner's probe results decide the back end.
3. A wrong pointer in the VM: it needs a signal for data aborts in NuttX.
4. Games that ask for the canvas size and still draw a smaller one are left at the top left
   unless their "Centre on screen" option is on ("Screen size" above).
5. Full stack traces for the VM's own NullPointerExceptions on the phone (they stop at the
   outermost frames), for the games that still throw one ("Games" above).
