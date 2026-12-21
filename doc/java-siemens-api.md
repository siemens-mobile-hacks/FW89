# The Siemens Java API and MIDP 2.0 extras (`com.siemens.mp.*`, JSR-75, WMA)

Stock Siemens J2ME games and apps call the Siemens API (`com.siemens.mp.*`) and parts of
MIDP 2.0, JSR-75 (files), JSR-135 (media) and WMA (messaging) that FW89's MIDP lacked. A class
a MIDlet names that the VM cannot find ends it: a missing interface its own class implements
fails it at `Class.forName` before anything runs (SPuzzle: `XListStateListener`). This page
lists what FW89 has, where its behaviour comes from, and what does nothing.

All of it is FW89's own code in `services/java/midp/src` (MIT). Nothing comes from Siemens'
firmware or SDK: no class, no table, no picture.

## Sources

- **Signatures and constants:** the Siemens Mobility Toolkit (SMTK) javadoc, as mirrored at
  `nikita36078.github.io/J2ME_Docs/docs/Siemens_API` (packages `com.siemens.mp.game`, `.ui`,
  `.io`, `.gsm`, `.media`, `.m55`, `.color_game`, `.lcdui`, `.util`). The constants
  (`MelodyComposer.TONE_*`, `TONELENGTH_*`, `ui.Image.COLOR_BMP_8BIT`, `io.File.*`,
  `Ledcontrol.*`, the media locators) are the documented values.
- **JSR-75, JSR-135, JSR-120/205, MIDP 2.0:** the public specifications.
- **What the javadoc lacks** (`com.siemens.mp.lcdui.XList`, `XListConfig`, `XListStateListener`,
  `KeyDispatcher`, `Form`, `Menu`, `PleaseWait`, `Graphics.setAreaColor`,
  `lcdui.Image.clipAndScaleImage`, `writeImageToFile`, `resource.Resource`,
  `util.HelpSystem`, `util.zip`, `effect.*`): inferred from the call sites in stock jars (the
  descriptor of each `invoke*`, the subclasses' overriding methods, the arguments pushed), see
  the table below. The stock firmware was used only to confirm that a class or member name
  exists (its ROMized symbol table); none of its code was read for behaviour.

| Member | Inferred from |
|---|---|
| `XListStateListener.highlightStateChanged(XList, int)` | PhotoEditor's class implementing it |
| `KeyDispatcher.keyEvent(int)` → boolean | PhotoEditor's implementation; true = key used |
| `lcdui.Form()`, `(String)`, `getKeyAction(int)`, `setKeyDispatcher` | PhotoEditor's subclass |
| `XList(String, int, XListConfig)` a `List`; `XListConfig.setFlag(int, boolean)` | PhotoEditor |
| `Graphics.setAreaColor(Graphics, color, x, y, w, h)` | PhotoEditor: white over an image's whole size |
| `Image.clipAndScaleImage(img, x, y, w, h, scaledW, scaledH)` | PhotoEditor's crop |
| `Image.writeImageToFile(img, name, type)` type 1 BMP, 2 JPEG | PhotoEditor: `pallet.bmp` with 1, `tempMMS.jpg` with 2 |
| `Resource.getColor(0/1/2)`, `getCenterKeyIcon(int)` → char | PhotoEditor's dialogs (background, text, highlight) |
| `EffectManager.createPlayer(int)` → `EffectPlayer`, a `Player` with `setMaxPlayTime(int)` | Brick Challenge starts it through `Player.start` |
| `lcdui.Command` constructors with a centre-key `char` | PhotoEditor |
| `util.zip.ZipFile(String)`, `entries`, `getEntry`, `getInputStream`; `ZipEntry` | Download Assistant |
| `OptionsMenu(String)`, an `XList` of type `IMPLICIT` | Emergency Phone Book (SL75, Softex Digital): `XList.append`, `setSelectedIndex`, `getSelectedIndex`, and its listener compares the command with `List.SELECT_COMMAND`, which MIDP sends only for an implicit list. The stock S68v52's ROM names `com/siemens/mp/lcdui/OptionsMenu` (file offset 0x698F46) |

## What FW89 does

| Package | Classes | Behaviour on FW89 |
|---|---|---|
| `com.siemens.mp` | `MIDlet`, `NotAllowedException` | statics delegate to the running MIDlet; `platformRequest` fails (`ConnectionNotFoundException`), `getCommandLine` is empty |
| `.game` | `Light`, `Vibrator`, `Sound`, `Melody`, `MelodyComposer`, `ExtendedImage`, `GraphicObject`, `GraphicObjectManager`, `Sprite`, `TiledBackground` | the graphics are complete (1- and 2-bit images, sprites with frames and collision, the tiled background, the manager painting into an image); `Light.setLightOn` asks powerd to light the screen; vibration and sound do nothing (below) |
| `.color_game` | `Layer`, `Sprite`, `TiledLayer`, `LayerManager`, `GameCanvas` | on MIDP 2.0's `javax.microedition.lcdui.game` |
| `.ui` | `Image` | bitmaps (1-bit, transparent, 8-bit RRRGGGBB) and mirroring; no scaling (`createImageWithScaling` returns the image as it is) |
| `.lcdui` | `Canvas`, `Command`, `Displayable`, `Form`, `Graphics`, `Image`, `KeyDispatcher`, `Menu`, `OptionsMenu`, `PleaseWait`, `XList`, `XListConfig`, `XListStateListener` | MIDP's screens with the Siemens extras: an `XList` tells its listener where the highlight moved, a `Form`'s dispatcher sees its keys first, `PleaseWait` draws its text; images from files (PNG only), pixels, crop and scale, BMP writing. Title-bar icons and texts, pop-up flags and centre-key icons are kept or ignored: FW89's screens have no place for them; `Menu.getMenuBackgroundImage` is null |
| `.resource` | `Resource` | colours white, black, blue for 0, 1, 2; icons and special characters are 0 |
| `.util` | `HelpSystem`, `zip.ZipFile`, `zip.ZipEntry`, `zip.ZipException` | no help dialog; zip files read whole through FW89's jar reader (stored and deflated) |
| `.io` | `File`, `Connection`, `ConnectionListener`, `file.FileConnection`, `file.FileSystemRegistry` | `File` works (below); `Connection` (SMS/IrDA data) sends nothing: `NotAllowedException` |
| `.gsm` | `Call`, `SMS`, `PhoneBook` | no call or SMS from Java: `NotAllowedException`; no missed-call list (null) |
| `.media` | the pre-MMAPI copy: `Manager`, `Player`, `PlayerListener`, `Control`, `Controllable`, `TimeBase`, `MediaException`, `control.ToneControl`, `control.VolumeControl` | as `javax.microedition.media`: MIDI and tone sequences play ([java.md](java.md), "Sound"), other types are silent; a player's volume and tone controls are MMAPI's `VolumeControl` and `ToneControl` too (Wappo 2 casts the Siemens player's control to MMAPI's) |
| `.pim` | `PIM`, `PIMList`, `PIMItem`, `Contact`, `ContactList`, `PIMException` (JSR-75's shape) | no lists: `listPIMLists` is empty and `openPIMList` throws `PIMException`, as JSR-75 does for a list the phone lacks (Super Bomberman's "send to a friend") |
| `.m55` | `Ledcontrol` | no LEDs on the EL71 and S75: nothing lights |
| `.effect` | `EffectManager`, `EffectPlayer` | each effect lights the screen when started and ends at once (the effect numbers are not documented) |
| `javax.microedition.io.file` (JSR-75 1.0) | `FileConnection`, `FileSystemRegistry`, `FileSystemListener`, `IllegalModeException`, `ConnectionClosedException` | complete on FW89's files (below); listeners are never called (no card events reach Java); hidden and read-only attributes are not kept |
| `javax.microedition.media` (JSR-135) | `Manager`, `Player`, `PlayerListener`, `control.VolumeControl`, `ToneControl`, `GUIControl`, `VideoControl`, `RecordControl` | MIDI and tone sequences play through the DSP's synth ([java.md](java.md), "Sound"); a `Player` of another type is silent: it walks its states and reports `STARTED` and `END_OF_MEDIA` (a looping one stays started until stopped); `getControl` gives the volume and tone controls and null for video and recording, as the specification allows |
| `javax.wireless.messaging` (WMA 1.1/2.0) | `Message`, `TextMessage`, `BinaryMessage`, `MultipartMessage`, `MessagePart`, `MessageConnection`, `MessageListener`, `SizeExceededException` | the classes are there; `Connector.open("sms://…")` (and `cbs:`, `mms:`) throws `ConnectionNotFoundException`, an `IOException`, because FW89 has no such protocol |

Fixes to what FW89's MIDP had, found with the same jars: `Font.SIZE_MEDIUM` and `SIZE_LARGE`
were 16 and 32 (MIDP: 0 and 16; javac copies them into every jar, so a stock jar's medium font
threw `IllegalArgumentException`); `Display.setCurrent(null)` threw (MIDP: a request to go to
the background; FW89 keeps the screen); a thread a screen's `showNotify` starts now runs
before the first paint (NY Nights creates its back buffer there); a MIDlet suite's heap is
6 MiB, was 3 (FW89's images are `int[]` in the Java heap: a 240x320 one is 300 KiB, and Brick
Challenge ran out); `GameCanvas.paint` draws the off-screen buffer (MIDP 2.0; Download Assistant calls
`super.paint`); a record store's directory is made with `/data/fw89var/java/rms` above it when that is
missing (a new /data; Blog2Go's and PhotoEditor's settings stores failed); a suite whose
manifest has no `Siemens-Storage-Path` gets its jar's folder in the stock phones' form
(`0:\java\`), which Download Assistant keeps its files under.

MIDP 2.0 members added for the same jars: `Graphics.drawRegion`, `Image.createRGBImage`,
`CustomItem`, `Item` layouts and preferred sizes, `Display.setCurrentItem`,
`Font.getFont(int)`, `Command(short, long, type, priority)`, `Alert.setType`,
`TextBox`/`TextField.setMaxSize` and `getChars(char[])`, `MIDlet.platformRequest` and
`checkPermission`, `RecordStore.getNextRecordID` and `getLastModified`,
`RecordStoreNotOpenException`, `ConnectionNotFoundException`, and `Player.deallocate` and
`setMediaTime`.

## Files: the stock roots on FW89

The stock phones (SGOLD2) name their roots `0:/` (the phone's file system) and `4:/` (the
memory card). FW89 maps them to its own:

| URL / name | FW89 |
|---|---|
| `file:///0:/…`, `0:/…`; `a:/…` in `com.siemens.mp.io.File` (older phones) | `/data/…` |
| `file:///4:/…`, `4:/…` | `/card/…`, listed by `FileSystemRegistry.listRoots` only when a card is mounted |
| a plain name (`com.siemens.mp.io.File`) | the suite's own `files` directory beside its record stores |

`Connector.open("file:…")` reaches FW89's handler through the VM's own lookup: the ROM's
`Connector` tries `com.sun.cldc.io.j2me.file.Protocol` (not there), then the fallback package
the system property `javax.microedition.io.Connector.protocolpath.fallback` names, `fw89`
(`services/java/src/vm.c`): `fw89.j2me.file.Protocol` in `midp20.jar`, which opens a
`fw89.midp.FileConn`. That one connection class is both JSR-75's and the Siemens API's
`FileConnection`. The natives are `fw89.midp.Native.stat`, `space` and `truncate` besides the
existing file calls (`services/java/src/midp.c`). A path the natives get is at most 127 bytes.

## System properties

`JVMSPI_GetSystemProperty` (`services/java/src/vm.c`) answers besides CLDC's own:
`microedition.profiles` `MIDP-2.0`, `microedition.locale` `en-US` (MIDP allows null, Blog2Go
does not), `microedition.io.file.FileConnection.version` `1.0`, JSR-75's `fileconn.dir.photos`,
`.tones` and `.videos`, `microedition.media.version` `1.1`, JSR-135's `supports.mixing`,
`supports.audio.capture`, `supports.video.capture` and `supports.recording` (all `false`;
Blog2Go compares them without a null check), and the Siemens folders
`com.siemens.mp.systemfolder.pictures` (`.frames`, `.icons`), `.ringingtone`, `.videos`,
`.misc`, `.java.games` and `.java.applications`, root-relative as the stock apps put
`file:///` before them (`0:/Pictures/` and so on: the stock FFS's folders, FW89's /data on a
RAM boot). `com.siemens.IMEI` is 15 digits, as on the stock phones
([java-siemens-keys.md](java-siemens-keys.md)): the phone's own from its flash's OTP
([hw/imei.md](hw/imei.md)), or telephony's test IMEI, 358900000000890, when it is unknown. Stock games parse it without a null check: Wappo 2 binds
its saved settings to it, and with null its settings never loaded and its player list threw
`NullPointerException` (the owner's EL71). Super Stack Attack and Download Assistant read it
too. `com.siemens.MCC` and `MNC` stay null. `com.siemens.OSVersion` is the phone's newest
stock firmware version (`45` on the EL71), `microedition.encoding` is `ISO8859_1`, and
`microedition.platform` is FW89's own string unless the suite asks for the phone's
`SIE-<model>/<version>` ([java.md](java.md), "System properties"; D68).

`Vibrator` and `Display.vibrate` use [powerd](powerd.md). Siemens continuous vibration
lasts until stopped, replaced, or the VM exits.

## What does nothing, and why

- **Sounds that are not MIDI** (a `Player` of WAV, MP3 or AMR): silent. MIDI, tone sequences
  and `Melody` play through the DSP's synth ([java.md](java.md), "Sound"); single tones
  (`Sound.playTone`, `Manager.playTone`) go through `Native.playTone` to audiod's tone
  (`AUDIOD_REQ_TONE`, [audiod.md](audiod.md)).
- **Backlight off** (`Light.setLightOff`): powerd's timeout turns it off; Java cannot force it.
- **SMS, calls, IrDA, WMA:** FW89 gives MIDlets no access to the modem.
- **JPEG out** (`writeImageToFile` type 2): no encoder; IOException. JPEGs decode, baseline,
  progressive and arithmetic-coded (libjpeg-turbo, since 2026-12-11; CMYK JPEGs are refused).
- **Networking** (`HttpConnection` and the rest of `javax.microedition.io`): out of scope; the
  VM's ROM has the CLDC part only, and its package cannot come from a jar.
- **M3G** (`javax.microedition.m3g`, JSR-184): not there. AMF Xtreme Bowling needs it, and
  Download Assistant names it in its constant pool; both end with `NoClassDefFoundError` when
  they reach it. So do two of the phones' own games, Super Stack Attack (S68, SL75) and Vijay
  Singh Pro Golf (SL75). The stock firmwares have it: S68v52, S75v40 and EL71v45 each name all
  30 classes of the API (`javax/microedition/m3g/...` in their ROMized class lists, with the
  `M3G_*` object type names). [java.md](java.md), "M3G", has the assessment.

## Tests

- `python3 test/host/java/test_midp.py`: `drawRegion` against `Image.createImage`'s transforms,
  `createRGBImage`, the silent player's events and controls, `CustomItem`, the class list stock
  jars name, `sms:` failing, JSR-75 on a directory standing for `/data` (create, write at an
  offset, read, truncate, list with a filter, rename, `setFileConnection`, modes, closed
  connections, a root that does not exist), `com.siemens.mp.io.File`, BMP writing, crop and
  scale, `Light` and `EffectManager` reaching the backlight native, `ExtendedImage`,
  `MelodyComposer`, `XList`'s highlight listener, the game and `color_game` sprites, Siemens
  bitmaps and `Resource`.

## EL71 signature audit

See the [missing class inventory](java-missing-classes.md) for the complete
EL71 name comparison, including Java packages outside this member audit.

For an inventory, run [phoneme-class-extractor](https://github.com/siemens-mobile-hacks/phoneme-class-extractor)
on a local EL71 v45 image with `--all --no-recover-bodies -o tmp/api-el71`.
Use `javap -public -classpath tmp/api-el71 javax.bluetooth.DataElement` and
similar queries to compare API declarations. Keep the output local. The 1,102
class files include built-in applications and unnamed implementation details.
They are not all MIDlet APIs.

A class-name scan of the 96 readable JARs from the 231-entry games list found
eight missing javax.bluetooth names and the media StopTimeControl interface.
The scan checks references, not whether a particular branch executes.
FW89 implements JSR-82 UUID normalization, DeviceClass fields, SDP DataElement
values and sequences, and the listener, service record, exception and L2CAP
types. The Java radio backend is unavailable. LocalDevice.getLocalDevice()
throws BluetoothStateException so a game can handle this without a linkage
failure. There is no Java discovery, pairing, service registration or multiplayer
transport through the phone's PAN service.

MMAPI players expose StopTimeControl in microseconds. A stop at the current
position, a seek past the target or the running MIDI/tone track reaching the
target returns the player to PREFETCHED, resets the control and sends
STOPPED_AT_TIME. During playback the existing synth watcher checks position
every 100 ms. This is not sample-accurate. Silent formats have no advancing
media clock.

The unpacked application corpus excludes `bsReader`. In the remaining 57
class trees, a comparison against both the MIDP JAR and the built CLDC
classes found no unresolved EL71 member references in `javax.*` or
`com.siemens.mp.*`. The check covers direct field and method references.
It cannot establish runtime behavior or detect calls made by reflection.

The initial audit also identified calls to
Graphics.copyArea, Choice.getFont and ImageItem.getAppearanceMode.
Graphics.copyArea copies overlapping regions in a mutable image without a
temporary image. The Siemens Canvas extension retains its relative offsets.
List and ChoiceGroup preserve per-item fonts across insertion and deletion.

For MIDI, MetaDataControl reads the sequence name and copyright from leading
zero-time events on the first track. Each text field is capped at 1024 bytes.
The PitchControl, RateControl, TempoControl, FramePositioningControl and
MIDIControl interfaces allow optional queries. No player advertises those
controls. CommConnection is a type for serial clients, without a serial backend.

Siemens ZipFile entries report stored/deflated method, unsigned CRC and both
sizes from the central directory. Entry time, comment and extra fields can be
set in memory and are not imported from the archive. Image byte helpers read
streams and Siemens file paths. Resource.getBitmap looks for suite images.
Menu and localized text fall back to the caller's label. FW89 does not
supply the stock language catalogue, theme art or application internals.

This is a partial compatibility audit. Remaining references include PIM
editing, location, push registration, Siemens widgets and XML RPC. Static
references alone cannot establish support for a complete application.

### Checking the shipped classes

Compare a suite against both the VM's `cldc/build/classes.zip` and
`build/midp20/midp20.jar`. Host javac alone cannot detect a missing ROM
interface. FW89 copies its network and certificate interfaces into the
VM build from the same sources used by the host tests. The MIDP packaging
check rejects a class excluded from the JAR but missing from the VM.
HelloCLDC checks that CommConnection, HttpsConnection, SecurityInfo and
Certificate can be loaded. These are API declarations only. They do not
provide a serial driver, HTTPS client or access to device certificates.

The Siemens image wrappers can crop, transform and read ARGB pixels with
the MIDP implementation. IsJarFileRessource checks the resource stream.
The internal-data helpers look for suite images. A static image supplies
one animation frame. Missing theme backgrounds return null. ZipFile.getName
retains the supplied path even after close.

The same ROM check covers SecureConnection and PushRegistry. No push
launcher is running. Queries return no registrations, and requesting a
connection or alarm raises ConnectionNotFoundException. ServerSocketConnection
exposes getLocalAddress. The Siemens PIM list, item and contact interfaces
include category, attribute, field and typed value methods. FW89 has no
PIM lists or serial formats. Import and export report FEATURE_NOT_SUPPORTED.
RecordStore.setMode accepts private storage and rejects cross-suite sharing.

StringItem keeps its selected font for layout and drawing. Text wrapping
accumulates character advances, then draws ranges without building prefix
strings. A word that only partly fits moves to the next line intact.
Gauge.isInteractive and Alert.getDefaultTimeout expose the existing state
and default. Stock-only bitmap IDs and menu backgrounds return null.
