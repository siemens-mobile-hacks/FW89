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
| phoneME (CLDC VM, CLDC class library, PCSL, preverifier) | `third_party/phoneme` (submodule) | pinned, with seven build patches (`third_party/j2me/patches`) |
| FW89's build of it | `tools/java/build_phoneme.py` | cross-builds for ARM against NuttX's headers; the VM is an interpreter (no dynamic compiler), its class library is ROMized |
| FW89's MIDP 2.0 | `services/java/midp/src` (71 sources), `tools/java/build_midp.py` → `/data/java/lib/midp20.jar` | runs on the phone |
| The VM's host | `services/java`: `vm.c` (the `JVMSPI_*` contract, the slave-mode loop), `javacall.c`, `midp.c` (the MIDP natives), `javad.c` (the daemon on the bus), `frame.c` | runs programs, again in the same boot |
| The SDK | `fw89/java.h` (SDK 0.8): run, stop, status, output, key, frame; `FW89_EV_JAVA` | in every image; without the VM (host builds) the calls fail with -ENOENT |
| The app | `apps/j2me` ("Java"): the jars of `/data/java`; a CLDC program's output; a MIDlet's full-screen frame. Files opens a jar anywhere else (the card, any folder) here: it runs with the `.jad` beside it, and Back from its screen returns to Files | in every image, after the browser in the menu |
| Tests | `test/java/*.jar` with `.jad` (`tools/java/build_midlets.py`); `test/host/java` (the host test with a golden); `test/emu/java_test.py` | on the phone and on the host |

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
  transforms, game layers, record stores, the manifest and jar readers, the key map, and a whole
  MIDlet against `test/host/java/golden/hello.png` (119 checks). ctest `java.test_javad` runs
  javad's stop of a MIDlet on lib/bus with a stub VM: the answer comes once the MIDlet has
  ended, not after `JAVA_MIDLET_STOP_MS`.

## What does not run, and why

- **Stock Siemens jars** (test inputs in `tmp/` only: third-party copyrights, never committed;
  26 from the S75 firmware, EL71 in the emulator, one boot each): six draw their screens, the
  two mobile maps (a metro map), the two dictionaries (a form), Durak (its cards) and Actraiser
  (its menu); Aztec Warrior, Bubble Trouble (at "Loading"), MinesS55 and Solitaire 2 (white
  screens), Real Football and 2005 Real Football (their logos) start and stay up; Opera Mini
  starts and ends in its `destroyApp` with a NullPointerException. Handy Luder (its logo) and
  Solitaire go on after an `IllegalArgumentException`. The rest end at their first missing
  class (`com.siemens.mp.game`, `com.siemens.mp.lcdui`, `javax.wireless.messaging`), at a
  manifest without `MIDlet-1` (AMF Xtreme Bowling), in an `IllegalArgumentException` (Chess
  Master, 3D Pool), an AbstractMethodError (Marble Madness), a ClassFormatError (MobileZip:
  "Inconsistent stackmap") or out of memory in the 3 MiB heap (Anakonda).
  **Three ways a MIDlet had of stopping the phone are closed** (each with a jar of FW89's own
  in the emulator test): a wake-up while the event loop waits unblocked the waiting thread
  twice and corrupted the VM's list of blocked threads (Actraiser, Bubble Trouble, Solitaire);
  a method that is in no class of the jar was read as a NULL pointer in the VM (Handy Luder,
  MinesS55: both call MIDP 1.0's `Graphics.setColor(int, int, int)`, which is there now);
  and a MIDlet that never waits starved powerd, which switched the phone off after ten
  seconds (Real Football). The first was FW89's (`JVMSPI_CheckEvents` walked the list of
  blocked threads again after its wait), the second phoneME's (patch 0006), the third the
  VM's priority (`JAVA_VM_PRIORITY`).
- **Networking** (`javax.microedition.io`, HTTP, sockets): FW89's MIDP has the interfaces only.
  The VM's CLDC socket natives exist as stubs that fail every open; phoneME's own network stack
  is not built.
- **Sound, vibration, backlight** (`javax.microedition.media`, `Display.vibrate`): the natives
  are there and do nothing.
- **Classes of the VM's own packages cannot come from a jar:** the VM lets `java.*`,
  `com.sun.cldc.*` and `javax.microedition.io` come from its ROM only (which is why FW89 decodes
  UTF-8 itself, `fw89.midp.Utf8`: CLDC ships ISO8859-1 alone). `javax.microedition.io` in
  `midp20.jar` is therefore not loadable and is dead weight until the VM is built differently.
- **Stopping a program that never yields:** the VM is cooperative and yields only where
  Java calls a method or allocates. Stop is honoured when every Java thread waits (the
  MIDlets' game loop sleeps, so it is); a loop that only computes runs until the phone
  restarts. It cannot stop the phone, though: the VM runs below every other thread (SCHED_FIFO
  priority 50, the rest have 100; NuttX has no time slicing), so the UI, the console and
  powerd go on. At the same priority as the rest a stock game (Real Football) starved powerd,
  which switched the phone off after ten seconds. `test/java/busy.jar` is the test case.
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
- **Sizes:** the Java heap is 1 MiB for a CLDC program and 3 MiB for a MIDlet suite, the VM's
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

`flash` adds `build/midp20/midp20.jar` as `/data/java/lib/midp20.jar` by itself. What the
build needs (JDK 8, `gcc-multilib`, `g++-multilib`) is in [development.md](development.md),
"Java (in every image)"; the host-side facts that
made it work (the natives in ARM code, the interpreter without its compiler, the trace file)
are there too.

In the emulator `fw89 test-cfg hold=1` keeps the screen on for a run of screenshots. If the
automatic keypad lock is set (it is off by default) and the phone sat on the idle screen, hold
`#` to unlock (`emu.py key NAME kp_divide:1300`) after a key woke the screen.

## Next steps

1. Stock jars: what they need beyond FW89's MIDP (networking first, then `com.siemens.*`).
2. The VM's dynamic compiler, once the instruction cache can be flushed from userland.
3. Stopping a MIDlet whose loop makes no calls, and a wrong pointer in the VM: the first
   needs the VM to yield in such a loop, the second a signal for data aborts in NuttX.
