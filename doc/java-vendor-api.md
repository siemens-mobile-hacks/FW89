# Other phones' Java APIs (Nokia, Samsung, Motorola, LG) and the key codes

Most J2ME games were written for one maker's phones. They name that maker's classes and compare
the key codes with that maker's numbers. A class the VM cannot find ends the MIDlet
(`NoClassDefFoundError`). A game that waits for key codes it never gets cannot be played. This
page lists what FW89's MIDP has for games written for other phones, how it picks the key codes, and
where its behaviour comes from. For the Siemens API, see [java-siemens-api.md](java-siemens-api.md).

All of it is FW89's own code in `services/java/midp/src` (MIT), written from the makers'
published API documentation and the MIDP 2.0 specification. No maker's code or data is in
the tree.

The "Suites" columns say how many of 5,552 distinct MIDlet suites name the class or member
(`test/emu/java_corpus.py index` and `missing`; the jars are never committed).

## Key codes

MIDP leaves the codes of keys other than the digits, `*` and `#` to the phone. Games compare
`keyPressed`'s code with their phone's numbers instead of calling `getGameAction`. No single set
serves them all, because the sets overlap: -1 is the Siemens left soft key and the Nokia up key.
FW89 therefore has three sets (`fw89.midp.Keys`) and picks one per suite before the MIDlet is made
([D73](decisions.md)). Sending several codes per key would make games act twice.

| Key | Siemens | Nokia (and Sony Ericsson, Samsung) | Motorola |
|---|---|---|---|
| left soft key | -1 | -6 | -21 |
| right soft key | -4 | -7 | -22 |
| up, down | -59, -60 | -1, -2 | -1, -6 |
| left, right | -61, -62 | -3, -4 | -2, -5 |
| centre (select) | -26 | -5 | -20 |
| Send | -11 | -10 | -10 |

The Siemens set also has the volume keys' codes (-13, -14), but FW89's UI keeps those keys for the
phone's volume.

`getGameAction` maps the set's arrows and centre key to UP, DOWN, LEFT, RIGHT and FIRE. It also maps
the digits: 2, 4, 6 and 8 are the arrows, 5 is FIRE, and 1, 3, 7 and 9 are GAME_A to GAME_D. In the
Siemens set the soft keys are FIRE too. `getKeyCode` gives the set's code for an action.
`getKeyName` names the set's keys and gives other codes as their number. A canvas with no commands
passes the soft keys to `keyPressed`. A canvas with commands keeps them for its commands.

**The choice** (`services/java/src/keyscan.c`, then `Keys.choose`). javad reads the suite's
classes and looks for two things: the int constants the code pushes or switches on, and the
vendor packages its constant pools name. The rules are applied in order:

1. The code compares with three of the four Siemens arrows (-59 to -62): **Siemens**. So does a
   suite whose `keyPressed`, `keyReleased` or `keyRepeated` compare the key with -1 and -4 and have
   no other low code: those are the Siemens soft keys, and a -6 and -7 elsewhere are something else
   (Tower Bloxx).
2. The suite names the Siemens API and no other maker's: **Siemens**. It was written for
   Siemens phones, which gave it their codes; a -6 and -7 or -20 to -22 in its code are
   something else (error codes in Softex Digital's apps, layout offsets in Emergency Phone Book).
3. It compares with both Nokia soft keys (-6 and -7): **Nokia**.
4. It compares with all three of Motorola's -20, -21 and -22: **Motorola**.
5. Otherwise the API decides. The Siemens API gives Siemens. The Nokia, Sony Ericsson,
   MascotCapsule and Samsung APIs give Nokia. Motorola's gives Motorola.
6. With none of these, or when the classes can't be read, the phone's own set applies: **Siemens**.

The manifest or `.jad` attribute `FW89-Keys: siemens|nokia|motorola` overrides the choice.
Bombus and its mods get the Siemens set ([java.md](java.md#system-properties)).
The console prints the chosen set (`MIDP: keys nokia`).

Over the corpus, 1,272 suites name the Siemens API and 1,278 name Nokia's. Of the generic
MIDP 2.0 suites, 368 compare with Nokia's soft keys. About 1,700 suites compare with no set:
they use `getGameAction` and the digits, and every set serves them.

The Siemens values come from the stock firmware: [java-siemens-keys.md](java-siemens-keys.md)
gives the evidence. The Nokia and Motorola values come from those makers' published
developer documentation.

## Nokia UI API (`com.nokia.mid.ui`, `com.nokia.mid.sound`)

| Class | Suites | FW89 |
|---|---|---|
| `FullCanvas` | 960 | A `Canvas` in full-screen mode. `addCommand` and `setCommandListener` are ignored; Nokia's throw. The `KEY_*` constants are Nokia's codes. |
| `Sound`, `SoundListener` | 790 | Data that is an SMF plays through the DSP's synth, whatever the type ([java.md](java.md), "Sound"): PLAYING, then STOPPED at its end; `play(0)` loops for ever. Tones play once through audiod's tone, 4095 ms at most, and report STOPPED after their length. Other data is silent: `play(n)` with n > 0 reports PLAYING, then STOPPED after a second; `play(0)` stays playing until `stop()`. Listeners hear the changes through `Display.callSerially`. |
| `DeviceControl` | 518 | `setLights` and `flashLights` light the backlight through powerd. `startVibra` vibrates [in the beat of the stock's Java](hw/vibra.md#the-same-midlet-on-both). |
| `DirectUtils` | 421 | `getDirectGraphics(Graphics)`. `createImage(w, h, argb)` is a mutable image filled with the colour, transparency included. `createImage(byte[], …)` gives a mutable copy; bad data is an `IllegalArgumentException`. |
| `DirectGraphics` | 409 | `fw89.midp.NokiaGraphics`, below. |

**DirectGraphics** draws through the MIDP `Graphics` it wraps:

- `drawImage(img, x, y, anchor, manipulation)` maps the rotation and the flips to a MIDP
  transform. Nokia applies the rotation counter-clockwise first and the flips after.
- `fillTriangle`, `drawTriangle`, `fillPolygon` and `drawPolygon` take an ARGB colour. The
  alpha blends on the target. Polygons fill even-odd.
- `drawPixels` and `getPixels` take `int[]`, `short[]` and `byte[]` pixels in Nokia's formats:
  - 4444, 444, 555, 1555, 565, 888 and 8888;
  - 8-bit grey and 332;
  - 1-bit, horizontal (most significant bit first) or vertical (least significant bit at the
    top).
- `getNativePixelFormat()` returns `TYPE_USHORT_4444_ARGB`.

## Samsung (`com.samsung.util`)

| Class | Suites | FW89 |
|---|---|---|
| `AudioClip` | 133 | MIDI data (an SMF, whatever the type) plays through the DSP's synth ([java.md](java.md), "Sound"); `play(loop, volume)` plays it `loop` times (0 as 1) at volume 0-5, `pause` and `resume` keep the position. MMF and MP3 are silent. A resource that does not exist throws `IOException`, as on Samsung's phones, and the games catch it. `isSupported()` is true. |
| `LCDLight`, `Vibration` | | The backlight and the vibrator, as Nokia's above. |
| `SM`, `SMS` | | `send` throws `IOException`, as a failed send does. |

## Motorola and LG

| Class | Suites | FW89 |
|---|---|---|
| `com.motorola.funlight.FunLight`, `Region` | 22 | No coloured lights. Every region keeps its colour, and every call returns SUCCESS. |
| `com.motorola.multimedia.Lighting` | 25 | `backlightOn` lights the screen. |
| `com.motorola.multimedia.Vibrator` | | The vibrator. |
| `mmpp.media.BackLight` (LG) | 22 | `on(ms)` lights the screen. |

## MIDP 2.0 and Siemens members that games name

| Member | Suites |
|---|---|
| `Form(String, Item[])` | 153 |
| `DateField` (shows the date; editing it does nothing) | 49 |
| Siemens `Form.appendStaticItem` | 37 |
| `RecordStore.openRecordStore(String, String, String)`. Suites share no stores on FW89, so it finds only a store of the suite's own. | 22 |
| Siemens `media.NativePlayer`, a public class: its Manager's players | 22 |
| Siemens `XList(String, int, String[], Image[], XListConfig)` and `setCharSearchListener` (search by letters is not done) | 14 |
| `Alert.DISMISS_COMMAND` | 12 |
| `Display.getBestImageWidth/Height`, `getBorderStyle` | 9, 8 |
| Siemens `lcdui.Display.getColor(int)`, `lcdui.TextField` | 7 |
| Siemens `wireless.messaging` (`MessagePart`, `MultipartMessage`, `MessageConnection`). These are copies of JSR-205's. Nothing sends them, and `Connector.open("mms:…")` fails. | 74 |
| Siemens `misc.Debug`, `DebugPrint`, `StringConverter` (the GSM 7-bit alphabet of 3GPP TS 23.038), `Security` (allows everything), `NativeMem` | |

## Absent or without a provider

- **JSR-82 Bluetooth** (`javax.bluetooth`, 77 suites): the classes are there, the Java radio
  provider isn't. `LocalDevice.getLocalDevice()` throws `BluetoothStateException`
  ([java-siemens-api.md](java-siemens-api.md)).
- **MascotCapsule** 3D: a suite that needs it fails with `NoClassDefFoundError`. M3G is there
  ([java.md](java.md), "M3G").
- **`PushRegistry`** (24) has no registrations and refuses new ones. `HttpConnection` (39) opens
  nothing: `ConnectionNotFoundException`.
