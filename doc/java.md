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
| phoneME (CLDC VM, CLDC class library, PCSL, preverifier) | `third_party/phoneme` (submodule) | pinned, with nine build patches (`third_party/j2me/patches`) |
| FW89's build of it | `tools/java/build_phoneme.py` | cross-builds for ARM against NuttX's headers; the VM is an interpreter (no dynamic compiler), its class library is ROMized |
| FW89's MIDP 2.0 | `services/java/midp/src` (151 sources: MIDP 2.0, the Siemens API, JSR-75, the classes of JSR-135 and WMA; [java-siemens-api.md](java-siemens-api.md)), `tools/java/build_midp.py` → `/rom/midp20.jar` (328 KiB, in the image, D68) | runs on the phone |
| The VM's host | `services/java`: `vm.c` (the `JVMSPI_*` contract, the slave-mode loop), `javacall.c`, `midp.c` (the MIDP natives), `javad.c` (the daemon on the bus), `frame.c` | runs programs, again in the same boot |
| The SDK | `fw89/java.h` (SDK 0.8, the stuck state 0.14): run, stop, status, output, key, frame; `FW89_EV_JAVA` | in every image; without the VM (host builds) the calls fail with -ENOENT |
| The app | `apps/j2me` ("Java"): the jars of `/data/java`; a CLDC program's output; a MIDlet's full-screen frame. Files opens a jar anywhere else (the card, any folder) here: it runs with the `.jad` beside it, and Back from its screen returns to Files | in every image, after the browser in the menu |
| Tests | `test/java/*.jar` with `.jad` (`tools/java/build_midlets.py`); `test/host/java` (the host test with a golden); `test/emu/java_test.py`, `test/emu/java_kill_test.py` | on the phone and on the host |

## What runs (EL71 and S75 in the emulator, debug images)

- **CLDC programs:** `fw89 java run hello-cldc.jar HelloCLDC` prints its lines
  (`HelloCLDC: sum 599994 in 440 ms`, the properties, `free ... after gc`, `exit 0`); it allocates
  about ten heaps' worth of garbage, so the collector runs several times, and it can be started
  again in the same boot.
- **MIDlets** (a jar with `MIDlet-1` in its manifest, started by `fw89 j2me run JAR` or from the
  Java app): `hello.jar` (a Canvas with text that counts its keys), `forms.jar` (a Form with its
  items and a TextBox), `rms.jar` (a record store that survives a restart), `game.jar` (a
  GameCanvas whose square the game actions move). The screen is the MIDlet's pixels, every key
  is the MIDlet's, and the End key leaves it (which ends it).
- **The host test**, `python3 test/host/java/test_midp.py`: fonts, graphics, the PNG decoder,
  transforms, game layers, record stores, the manifest and jar readers, the key map, the MIDP 2.0
  extras, JSR-75 files and the Siemens API, and a whole MIDlet against
  `test/host/java/golden/hello.png` (185 checks). ctest `java.test_javad` runs
  javad's stop of a MIDlet on lib/bus with a stub VM: the answer comes once the MIDlet has
  ended, not after `JAVA_MIDLET_STOP_MS`; then `javad_stop()` ends javad, and none of its
  queues are left in `/dev/mqueue` (it refuses while a run exists, whose VM uses them).
- **The kill test**, `test/emu/java_kill_test.py --board B` (about a minute): once the phone
  has registered, `spin.jar`, whose thread and `destroyApp()` compute without end, is closed
  from the switcher six times. Each stop takes 1.06–1.12 s by the phone's clock, and from the
  second on the free heap is the first's (within a few bytes) with telephony up (EL71:
  13 806 456 bytes free, largest block 13.71 MB; S75: 13 655 720 and 13.61 MB; S68: 13 880 592
  and 6.91 MB, where a MIDlet gets a 5 MiB heap beside the 1.5 MiB reserve; the first run of a
  MIDlet keeps its frame buffer). `hello.jar` then shows its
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
  reaches its "Enable Sound?" question. AMF Xtreme Bowling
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
- **Sound and vibration** (`javax.microedition.media`, `com.siemens.mp.game.Sound`,
  `Display.vibrate`): every Player is silent and vibration does nothing (no tone request in
  audiod, no vibrator driver). The backlight requests (`Light.setLightOn`, Siemens effects)
  reach powerd. [java-siemens-api.md](java-siemens-api.md) lists what else does nothing.
- **Classes of the VM's own packages cannot come from a jar:** the VM lets `java.*`,
  `com.sun.cldc.*` and `javax.microedition.io` come from its ROM only (which is why FW89 decodes
  UTF-8 itself, `fw89.midp.Utf8`: CLDC ships ISO8859-1 alone). FW89's sources of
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
  checks both). On the S68 (stock jar, emulator) the game then asks "Enable Sound?" and its
  softkeys do nothing: it waits for the Siemens key codes (-1 and -4 for the softkeys, -26 for
  the centre key, -59 to -62 for the arrows), and FW89 sends MIDP's usual ones.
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
- **Speed:** everything is interpreted (the VM's dynamic compiler is off: it would write ARM
  code at run time and need the instruction cache flushed, which FW89's userland cannot do).
  `HelloCLDC`'s 200 000 iterations take about 440 ms.
- **Sizes:** the Java heap is 1 MiB for a CLDC program and 6 MiB for a MIDlet suite, the VM's
  thread has a 320 KiB native stack; the VM makes the EL71 debug image about 0.9 MB larger.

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

Every image carries `build/midp20/midp20.jar` as `/rom/midp20.jar` (`JAVA_MIDP_JAR`): a ROMFS
image (`tools/romfs.py`) the board mounts read only (`os/nuttx/boards/pmb887x/src/fw89_rom.c`,
D68), read in place; nothing is copied to `/data`. javad makes `/data/java/rms` when a MIDlet
starts. What the
build needs (JDK 8, `gcc-multilib`, `g++-multilib`) is in [development.md](development.md),
"Java (in every image)"; the host-side facts that
made it work (the natives in ARM code, the interpreter without its compiler, the trace file)
are there too.

In the emulator `fw89 test-cfg hold=1` keeps the screen on for a run of screenshots. If the
automatic keypad lock is set (it is off by default) and the phone sat on the idle screen, hold
`#` to unlock (`emu.py key NAME kp_divide:1300`) after a key woke the screen.

## Next steps

1. Stock jars: networking, M3G (JSR-184), JPEG, tones in audiod and a vibrator driver
   ([java-siemens-api.md](java-siemens-api.md)).
2. The VM's dynamic compiler, once the instruction cache can be flushed from userland.
3. A wrong pointer in the VM: it needs a signal for data aborts in NuttX.
4. The Siemens key codes for the jars that wait for them (Chess Master).
