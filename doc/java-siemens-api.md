# The Siemens Java API and the JSRs beside MIDP (`com.siemens.mp.*`, JSR-75, JSR-82, JSR-135, WMA)

Stock Siemens games and apps call `com.siemens.mp.*` and parts of JSR-75 (files), JSR-135 (media),
JSR-82 (Bluetooth) and WMA (messaging). A class that the VM can't find ends the MIDlet: a missing
interface that its own class implements fails it at `Class.forName`, before anything runs. This page
lists what FW89 has, where its behaviour comes from, and what does nothing.

All of it is FW89's own code in `services/java/midp/src` (MIT). Nothing comes from Siemens' firmware
or SDK: no class, no table, no picture.

## Sources

- **Signatures and constants:** the Siemens Mobility Toolkit (SMTK) javadoc, as mirrored at
  `nikita36078.github.io/J2ME_Docs/docs/Siemens_API` (packages `com.siemens.mp.game`, `.ui`, `.io`,
  `.gsm`, `.media`, `.m55`, `.color_game`, `.lcdui`, `.util`). The constants
  (`MelodyComposer.TONE_*`, `TONELENGTH_*`, `ui.Image.COLOR_BMP_8BIT`, `io.File.*`, `Ledcontrol.*`,
  the media locators) are the documented values.
- **JSR-75, JSR-82, JSR-135, JSR-120/205, MIDP 2.0:** the public specifications.
- **Declarations only:** class and member names extracted from the user's own EL71 v45 image with
  [phoneme-class-extractor](https://github.com/siemens-mobile-hacks/phoneme-class-extractor)
  ([java-missing-classes.md](java-missing-classes.md) has the command). `javap -public` on its
  output shows a stock class's signatures. The output stays local.
- **What the javadoc lacks** is inferred from the call sites in stock jars (the descriptor of each
  `invoke*`, the subclasses' overriding methods, the arguments pushed). None of the stock firmware's
  code was read for behaviour.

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
| `com.siemens.mp` | `MIDlet`, `NotAllowedException` | statics delegate to the running MIDlet; `platformRequest` as MIDP's ([java.md](java.md#platformrequest)), `getCommandLine` is empty |
| `.game` | `Light`, `Vibrator`, `Sound`, `Melody`, `MelodyComposer`, `ExtendedImage`, `GraphicObject`, `GraphicObjectManager`, `Sprite`, `TiledBackground` | the graphics are complete (1- and 2-bit images, sprites with frames and collision, the tiled background, the manager painting into an image). The offsets a `Sprite` is made with count bytes, as the other array offsets here; that is an assumption, not checked against the stock. Data or a mask that doesn't reach its end throws `IllegalArgumentException`. `Light.setLightOn` asks powerd to light the screen. `Vibrator` vibrates through [powerd](powerd.md), [in the stock's beat](hw/vibra.md#the-same-midlet-on-both); a continuous vibration lasts until stopped, replaced, or the VM exits. Tones and melodies sound ([java.md](java.md), "Sound") |
| `.color_game` | `Layer`, `Sprite`, `TiledLayer`, `LayerManager`, `GameCanvas` | on MIDP 2.0's `javax.microedition.lcdui.game` |
| `.ui` | `Image` | bitmaps (1-bit, transparent, 8-bit RRRGGGBB) and mirroring; no scaling (`createImageWithScaling` returns the image as it is) |
| `.lcdui` | `Canvas`, `Command`, `Display`, `Displayable`, `Form`, `Graphics`, `Image`, `KeyDispatcher`, `Menu`, `OptionsMenu`, `PleaseWait`, `TextField`, `XList`, `XListConfig`, `XListStateListener`, `CharSearchListener` | MIDP's screens with the Siemens extras: an `XList` tells its listener where the highlight moved, a `Form`'s dispatcher sees its keys first, `PleaseWait` draws its text. Images from files and byte arrays, pixels, crop, scale and transform, BMP writing. Title-bar icons and texts, pop-up flags and centre-key icons are kept or ignored: FW89's screens have no place for them. Menu backgrounds and stock-only bitmap ids are null |
| `.resource` | `Resource` | colours white, black, blue for 0, 1, 2; icons and special characters are 0; `getBitmap` looks for an image of the suite; text falls back to the caller's label |
| `.util` | `HelpSystem`, `zip.ZipFile`, `zip.ZipEntry`, `zip.ZipException` | no help dialog; zip files are read whole (stored and deflated). An entry gives its method, CRC and both sizes from the central directory; time, comment and extra fields can be set in memory but aren't read from the archive |
| `.io` | `File`, `Connection`, `ConnectionListener`, `file.FileConnection`, `file.FileSystemRegistry` | `File` works (below); `Connection` (SMS/IrDA data) sends nothing: `NotAllowedException` |
| `.gsm` | `Call`, `SMS`, `PhoneBook` | no call or SMS from Java: `NotAllowedException`; no missed-call list (null) |
| `.media` | the pre-MMAPI copy: `Manager`, `Player`, `PlayerListener`, `Control`, `Controllable`, `TimeBase`, `MediaException`, `NativePlayer`, `control.ToneControl`, `control.VolumeControl` | as `javax.microedition.media`. A player's volume and tone controls are MMAPI's `VolumeControl` and `ToneControl` too: Wappo 2 casts them |
| `.pim` | `PIM`, `PIMList`, `PIMItem`, `Contact`, `ContactList`, `PIMException` (JSR-75's shape) | no lists: `listPIMLists` is empty and `openPIMList` throws `PIMException`, as JSR-75 does for a list the phone lacks. Import and export report `FEATURE_NOT_SUPPORTED` |
| `.m55` | `Ledcontrol` | no LEDs on the EL71 and S75: nothing lights |
| `.effect` | `EffectManager`, `EffectPlayer` | each effect lights the screen when started and ends after about a second; `setMaxPlayTime` changes nothing (the effect numbers aren't documented) |
| `.misc`, `.wireless.messaging` | | [java-vendor-api.md](java-vendor-api.md#midp-20-and-siemens-members-that-games-name) |
| `javax.microedition.io.file` (JSR-75 1.0) | `FileConnection`, `FileSystemRegistry`, `FileSystemListener`, `IllegalModeException`, `ConnectionClosedException` | complete on FW89's files (below); listeners are never called (no card events reach Java); hidden and read-only attributes aren't kept |
| `javax.microedition.media` (JSR-135) | `Manager`, `Player`, `PlayerListener`, the controls, `protocol.*` | [java.md](java.md), "Sound". Players have volume, tone and `StopTimeControl`; a MIDI player also `MetaDataControl` (the sequence name and copyright from the first track's zero-time events, 1024 bytes each). The pitch, rate, tempo, frame, MIDI, GUI, video and recording controls exist as types and `getControl` gives null for them, as the specification allows |
| `javax.wireless.messaging` (WMA 1.1/2.0) | `Message`, `TextMessage`, `BinaryMessage`, `MultipartMessage`, `MessagePart`, `MessageConnection`, `MessageListener`, `SizeExceededException` | `Connector.open("sms://…")` (and `cbs:`, `mms:`) throws `ConnectionNotFoundException`, an `IOException`: FW89 has no such protocol |
| `javax.bluetooth` (JSR-82) | `UUID`, `DeviceClass`, `DataElement`, `LocalDevice`, the listener, service record, exception and L2CAP types | the value classes work. There is no radio behind them: `LocalDevice.getLocalDevice()` throws `BluetoothStateException`, so a game can go on without multiplayer |
| `javax.microedition.io` | `HttpConnection`, `HttpsConnection`, `SecureConnection`, `SocketConnection`, `ServerSocketConnection`, `UDPDatagramConnection`, `CommConnection`, `SecurityInfo`, `PushRegistry`, and `pki.Certificate` | in the VM's ROM, so that suites load; opening one fails. `PushRegistry` lists no registrations and refuses connections and alarms with `ConnectionNotFoundException` |

### Behaviour stock jars rely on

- `Font.SIZE_MEDIUM` is 0 and `SIZE_LARGE` 16: javac copies the values into every jar.
- `GameCanvas.paint` draws the off-screen buffer; Download Assistant calls `super.paint`.
- A suite whose manifest has no `Siemens-Storage-Path` gets its jar's folder in the stock phones'
  form (`0:\Java\<Name>\`, `4:\…` on the card), under which Download Assistant keeps its files.
- `Graphics.copyArea` copies overlapping regions within a mutable image without a temporary one. The
  Siemens `Canvas` version keeps its relative offsets.
- `List` and `ChoiceGroup` keep fonts per item across insertion and deletion.
- `StringItem` keeps its font for layout and drawing. A word that only partly fits moves to the next
  line whole.

## Files: the stock roots on FW89

The stock phones (SGOLD2) name their roots `0:/` (the phone's file system) and `4:/` (the memory
card). FW89 maps them to its own:

| URL / name | FW89 |
|---|---|
| `file:///0:/…`, `0:/…`; `a:/…` in `com.siemens.mp.io.File` (older phones) | `/data/…` |
| `file:///4:/…`, `4:/…` | `/card/…`, listed by `FileSystemRegistry.listRoots` only when a card is mounted |
| a plain name (`com.siemens.mp.io.File`) | the suite's own `files` directory beside its record stores |

`Connector.open("file:…")` reaches FW89's handler through the VM's own lookup: the ROM's `Connector`
tries `com.sun.cldc.io.j2me.file.Protocol` (not there), then the fallback package that the system
property `javax.microedition.io.Connector.protocolpath.fallback` names, `fw89`
(`services/java/src/vm.c`): `fw89.j2me.file.Protocol` in `midp20.jar`, which opens a
`fw89.midp.FileConn`. That one class is both JSR-75's and the Siemens API's `FileConnection`. A path
the natives get is at most 255 bytes of UTF-8 (`JAVA_PATH_MAX`); a longer one fails with
`-ENAMETOOLONG` and is never cut.

**What a MIDlet may open** is decided in C, by the natives that take a path
(`services/java/src/path_rule.h`), since a program can call `fw89.midp.Native` itself:

- **The two drives,** `/data` and `/card`, to read, change and delete, without a question.
- **Never `fw89var`** at the root of either: FW89's settings, messages, contacts and every other suite's
  record stores. It isn't listed, and opening, looking at, making, renaming or deleting anything in it
  fails with `-EACCES`: `exists()` is false, the rest an `IOException`.
- **Its own suite's record stores** and the `files` beside them, and to read its own options, jar and
  `.jad`.
- **Nothing outside the drives:** no device, no other volume.

The path is made plain first (`.`, `..`, double slashes), and the files get that very path. `fw89var`
is found in any case, with dots or spaces after it, and by a short FAT name (`FW89VA~1`). Neither file
system has links. The stock blocks its internal drives in the same way (Java_FileProtocol_IsPathRestricted
@ A0B26C7C) and also asks the user of an untrusted suite before it reads or writes files; FW89 doesn't
ask.

## System properties

`JVMSPI_GetSystemProperty` (`services/java/src/vm.c`) answers besides CLDC's own:

| Property | Value |
|---|---|
| `microedition.platform` | FW89's own string, or the phone's `SIE-<model>/<version>` when the suite asks ([java.md](java.md#system-properties)) |
| `microedition.profiles` | `MIDP-2.0` |
| `microedition.encoding`, `microedition.locale` | `ISO8859_1`, `en-US` (MIDP allows a null locale, Blog2Go doesn't) |
| `microedition.hostname` | `fw89` |
| `microedition.io.file.FileConnection.version` | `1.0` |
| `fileconn.dir.photos`, `.tones`, `.videos` | `file:///0:/Pictures/`, `Sounds/`, `Videos/` |
| `microedition.media.version` | `1.1` |
| `supports.mixing`, `supports.audio.capture`, `supports.video.capture`, `supports.recording` | `false` (Blog2Go compares them without a null check) |
| `microedition.jtwi.version` | `1.0` |

**Names under `com.siemens.`** (`services/java/src/siemens_property.h`) match in any case, with or without
`mp.` after the prefix, as on the stock phones ([hw/stock-java.md](hw/stock-java.md) fact 17):
`com.siemens.IMEI`, `com.siemens.mp.imei` and `COM.SIEMENS.imei` are one.

| Name after the prefix | Value |
|---|---|
| `IMEI` | 15 digits, as on the stock phones: the phone's own from its flash's OTP ([hw/imei.md](hw/imei.md)), or telephony's test IMEI, 358900000000890, when it is unknown. Stock games parse it without a null check |
| `OSVersion` | the phone's newest stock firmware version (`45` on the EL71) |
| `language` | the phone's language, `en` or `ru` |
| `dateformat.long`, `dateformat.short`, `DateFormat`, `isoyearoffset` | `dd.MM.yyyy`, `dd.MM.yy`, `EU`, `0`: FW89 writes dates in one way |
| `timeformat.short`, `timeformat.long` | `HH:mm`, `HH:mm:ss`, or `hh:mma`, `hh:mm:ssa` with the 12-hour clock |
| `systemfolder.pictures` (`.frames`, `.icons`), `.camera`, `.ringingtone`, `.voicememo`, `.mp3`, `.videos`, `.misc`, `.java`, `.java.games`, `.java.applications` | FW89's folder for each, relative to the root (`0:/Pictures/`), as the stock apps put `file:///` before them |
| `MCC`, `MNC`, `msisdn`, `SATTitle` and any other | null |

## What does nothing, and why

- **Sounds that are neither MIDI nor tones:** silent ([java.md](java.md), "Sound").
- **Backlight off** (`Light.setLightOff`): powerd's timeout turns it off; Java can't force it.
- **SMS, calls, IrDA, WMA:** FW89 gives MIDlets no access to the modem.
- **JPEG out** (`writeImageToFile` type 2): no encoder; `IOException`. JPEGs decode, baseline,
  progressive and arithmetic-coded; CMYK ones are refused.
- **Networking, serial, push, Bluetooth, PIM:** types without a provider, as the table says.
- **Not there at all:** location, Siemens' own widget toolkit, XML RPC, the stock's language
  catalogue and theme art ([java-missing-classes.md](java-missing-classes.md)).

In 57 unpacked applications no direct field or method reference to `javax.*` or `com.siemens.mp.*`
that the EL71 resolves is missing from FW89. That says nothing about behaviour or reflection.

## Tests

- `python3 test/host/java/test_midp.py` covers these APIs on the JDK: the class list that stock jars
  name, JSR-75 on a directory standing for `/data`, `com.siemens.mp.io.File`, images, BMP writing,
  crop and scale, `ExtendedImage`, sprites, `MelodyComposer`, `XList`'s listener, the silent
  player's events, and `Light` and `EffectManager` reaching the backlight native.
- Host javac doesn't notice an interface that is missing from the VM's ROM. `build_midp.py` refuses
  a class that is left out of the jar and missing from the VM, and `HelloCLDC` loads
  `CommConnection`, `HttpsConnection`, `SecurityInfo` and `Certificate`. To check a suite, compare
  it with both the VM's `cldc/build/classes.zip` and `build/midp20/midp20.jar`.
