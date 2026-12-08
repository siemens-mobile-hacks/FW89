# Java on FW89 (J2ME)

FW89 hosts Sun's phoneME CLDC HotSpot VM (CLDC 1.1) through its javacall porting layer, as
D16 asked, and puts a CLDC program's output on the screen. MIDP 2.0 (LCDUI, MIDlets, record
stores) is not ported yet: this document says where the work stands.

## Licence (the facts, checked in the source)

- The source is `third_party/phoneme`: [magicus/phoneME](https://github.com/magicus/phoneME), a
  git conversion of Sun's java.net `phoneme~svn` repository, commit `5a13f65`
  ([PROVENANCE](../third_party/j2me/PROVENANCE)).
- **It is GPL-2.0-only.** `legal/license.txt` is GPLv2 with no "or any later version" and no
  Classpath exception; every file header says "GNU General Public License version 2 only".
- `www/license_mr4.txt` calls it "GPL Version 2 with Assembly Exception". That exception only
  lets phoneME be linked with *Sun's own* "Designated Exception Modules" (binary code Sun could
  not publish under GPL); it says nothing about any other code. "Linking this phoneME Code
  statically or dynamically with other code is making a combined work based on this library.
  Thus, the terms and conditions of GPL2 cover the whole combination."
- **Consequence:** an FW89 image with the VM next to Apache-2.0 NuttX is a GPL-2.0-only work,
  which D6 forbids for a release. So the VM is in **opt-in prototype images only**
  (`tools/fw89.py build --java`), the default images contain none of it, and the question of
  how J2ME may ship (a separately loaded VM module, or the owner's decision) is open ([D61](decisions.md)).

## What is in the tree

| Piece | Where | State |
|---|---|---|
| phoneME (CLDC VM, CLDC class library, PCSL, preverifier) | `third_party/phoneme` (submodule) | pinned, with one build patch |
| FW89's build of it | `tools/java/build_phoneme.py`, `third_party/j2me/` (CMake link, PROVENANCE, patches) | builds the VM and PCSL for ARM against NuttX's headers |
| The VM's host | `services/java` (javad): the `JVMSPI_*` contract, the javacall port (time, tick timer, print, heap), the daemon on the bus | written; runs the main class of a jar in slave mode |
| The SDK | `fw89/java.h` (SDK 0.8): `fw89_java_run`, `fw89_java_stop`, `fw89_java_status`, `fw89_java_output`, `FW89_EV_JAVA` | in every image; without the VM the calls fail with -ENOENT |
| The app | `apps/j2me` ("Java"): the jars of `/data/java` with the main class from their `.jad`; a screen with the output; Stop | in `--java` images, after the browser in the menu |
| Test programs | `test/java/*.jar` with `.jad` (built by `tools/java/build_midlets.py`) | `hello-cldc.jar` runs on the host VM; the four MIDlets need MIDP |
| Console | `fw89 java run JAR MAIN`, `fw89 java stop`, `fw89 java status`, `fw89 java output`; `fw89 j2me list`, `fw89 j2me run JAR` | debug builds |

## What runs

- **On the host:** phoneME's CLDC HotSpot VM builds from the submodule with JDK 8 and a 32-bit
  gcc (`cldc/build/linux_i386`, without ROMizing), preverifies with phoneME's `preverifier`
  (which must be built 32-bit: on a 64-bit host its class-file magic check fails), and runs
  `test/java/hello-cldc.jar`: the arithmetic, the threads, the math and the system properties
  all come out right.
- **For the phone:** the VM, its ROMized class library and PCSL cross-build for ARM against
  NuttX's headers (`tools/java/build_phoneme.py`), but the `--java` image has not been linked
  and run in the emulator yet: nothing has run on the phone. The first `--java` build and the
  emulator run of `hello-cldc.jar` are the next step.

## What does not run, and why

- **MIDlets** (`hello.jar`, `forms.jar`, `rms.jar`, `game.jar`, and every stock Siemens jar):
  they need MIDP 2.0. phoneME's MIDP is 600 000 lines of Java over about 40 native libraries
  (the AMS, LCDUI's graphics and fonts, the event system, RMS, the MIDlet scheduler) that all go
  through javacall; none of that is ported. A MIDlet started on the phone's VM would stop at
  `NoClassDefFoundError: javax/microedition/midlet/MIDlet`.
- **Stock jars** (`/workspace/pmb887x-emu/.../Games/*.jar`, `.../Java/jam/.../*.jar`): the same.
  They were not committed (third-party copyrights) and could not be tried.
- **MIDP 2.0 security and networking** (`javax.microedition.io`, HTTP over GPRS, sockets):
  with MIDP. The VM itself has PCSL's network module (not built) and the CLDC socket natives.
- **Stopping a busy program:** the VM is cooperative. Stop is honoured when every Java thread
  waits; a program that never waits runs until the phone restarts.
- **Sizes:** the Java heap of a run is 1 MiB (`JAVA_HEAP_BYTES`), the VM's native stack 256 KiB.

## Building a prototype image

```sh
python3 tools/fw89.py build --board el71 --debug --java      # build/el71-debug-java/
python3 tools/fw89.py flash --board el71 --debug --java --data-dir DIR   # DIR/java/*.jar, *.jad
python3 tools/emu/emu.py start phoneme-java --device siemens-el71 --flash build/el71-debug-java/flash.bin --serial
fw89 java run hello-cldc.jar HelloCLDC                       # on the console
fw89 java output
```

`build_phoneme.py` needs JDK 8 (`/usr/lib/jvm/java-8-openjdk-amd64`), `gcc-multilib` and
`g++-multilib` (the ROM generator is a 32-bit host program), `arm-none-eabi-gcc` and GNU make.
It takes a few minutes; the products are in `build/<board>[-debug]-java/phoneme/`.

## Next steps

1. Get the ARM build's ROMizer past its crash on modern hosts (the report says what was tried),
   then the `--java` image on the EL71 emulator running `hello-cldc.jar` from `/data/java`.
2. MIDP 2.0: build phoneME's MIDP classes into the ROM and its natives (PCSL's string and file
   modules first), then javacall's LCD (a pixel buffer flushed to an SDK canvas), keys (the SDK's
   key events with game actions) and RMS (files under `/data`). The SDK needs a full-screen
   canvas screen (no status and softkey bars) for that, as `sdk/README.md` foresaw.
3. Settle D61's licence question before anything with the VM is distributed.
