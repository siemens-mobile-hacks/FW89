# The stock Siemens phones' keys and canvas for a MIDlet (facts)

What the stock firmware gives a MIDlet: key codes, canvas sizes and system properties. FW89's
Siemens key set (`fw89.midp.Keys`, [java-vendor-api.md](java-vendor-api.md#key-codes),
[D73](decisions.md)) follows it; its canvas sizes don't ("Canvas size").

**Source.** The stock firmwares S75v40 and EL71v45, booted in the emulator (pmb887x), ran a key-echo
MIDlet written for the purpose, installed into a copy of each fullflash's FFS under
`/Games/KeyEcho`. It logs `keyPressed`, `keyReleased`, `keyRepeated`, `getGameAction`, `getKeyName`,
`getKeyCode`, the life-cycle calls and the system properties; its screen was read from screenshots.
No firmware code was read. Consistent with the table, but not its source: the EL71v45's ROMized Java
data holds an int array at 0xA046326C with `-1, -59, -60, -61, -62, -26`, in that order, next to
small integers.

The C65's canvas sizes and platform string come from the C65v56 in the emulator, from a MIDlet that
draws them, put in place of a preinstalled game in a copy of the fullflash.

## Key codes (S75v40 and EL71v45 alike)

| Key | `keyPressed` | `getGameAction` | `getKeyName` | released |
|---|---|---|---|---|
| left soft key | -1 | FIRE (8) | `Softkey 1` | yes |
| right soft key | -4 | FIRE (8) | `Softkey 4` | yes |
| joystick centre | -26 | FIRE (8) | `NAVI-CENTER` | yes |
| up, down | -59, -60 | UP, DOWN | `NAVI-UP`, `NAVI-DOWN` | yes |
| left, right | -61, -62 | LEFT, RIGHT | `NAVI-LEFT`, `NAVI-RIGHT` | yes |
| 2, 4, 6, 8 | 50, 52, 54, 56 | UP, LEFT, RIGHT, DOWN | the digit | yes |
| 5 | 53 | FIRE | `5` | yes |
| 1, 3, 7, 9 | 49, 51, 55, 57 | GAME_A to GAME_D | the digit | yes |
| 0, `*`, `#` | 48, 42, 35 | 0 | `0`, `*`, `#` | yes |
| green (Send) | -11 | 0 | `Start` | yes |
| volume up, down | -13, -14 | 0 | `Vol. Up`, `Vol. Down` | yes |
| red (End) | -12 | 0 | `ON/OFF` | no; the MIDlet is ended (below) |
| camera | -20 | 0 | throws | no; a system popup pauses the MIDlet |
| push-to-talk (EL71) | -21 | 0 | throws | no; as camera |
| browser (S75) | -17 | 0 | throws | no; the MIDlet is ended |
| music, play/pause | not delivered | | | the music player opens over the paused MIDlet |

- `getKeyCode`: UP -59, DOWN -60, LEFT -61, RIGHT -62, FIRE -26; GAME_A to GAME_D 49, 51, 55 and 57
  (the digits 1, 3, 7 and 9).
- The soft keys report FIRE as well as the centre key.
- `hasRepeatEvents()` is true. A held key repeats after 0.6 s and then every 0.4 s
  ([hw/stock-java.md](hw/stock-java.md) fact 18).
- A canvas in full-screen mode also gets -1, -4 and -26.
- **End:** on the S75 the MIDlet gets `keyPressed(-12)`, then `pauseApp`, `hideNotify`,
  `showNotify`, `destroyApp` and `hideNotify`. On the EL71 it gets `destroyApp` first, then
  `keyPressed(-12)`. (The emulator shows the camera key failing with "An error occurred!" because it
  has no camera.)

**FW89** gives a suite of the Siemens set the same codes, game actions and names for the keys its UI
passes on: the soft keys, the joystick, the digits, `*`, `#` and Send. The volume keys set the
phone's volume and don't reach the MIDlet, though the set has their codes. The End key minimizes the
MIDlet, which by default goes on running and gets `hideNotify()` ([java.md](java.md#minimized)). The camera and side
keys aren't passed on. A held key repeats on a canvas at the stock's times (`Display.Held`), for every
key set; FW89's own lists, forms and text boxes repeat as the rest of the phone does, after 0.5 s and
every 0.15 s.

## A GameCanvas that suppresses key events (S68 v31)

The stock S68 v31 doesn't suppress keys. Its own Chess Master (Gameloft, in the owner's FFS under
`/Games/ChessMaster`) makes its `GameCanvas` with `suppressKeyEvents` true, never calls
`getKeyStates()`, and reads every key in `keyPressed`, comparing with -1, -4, -26 and -59 to -62. In
the emulator it answers "Enable Sound?" with the right soft key, leaves "Press any key" on the
joystick centre, and its menus and a game work with the joystick. So the soft keys, the centre and
the arrows all reach a suppressed canvas. The S68's codes weren't echoed one by one: the game
working is consistent with the table above, but not a measurement of it.

FW89 suppresses nothing for a suite of the Siemens set either. Other sets get MIDP 2.0's rule: the
game keys only, never the soft keys (`GameCanvas.keyEvent`).

## Canvas size

| | normal | `setFullScreenMode(true)` |
|---|---|---|
| S75 (132x176) | 132x154: from the top, with a 22-pixel soft key bar below | 132x176 |
| EL71 (240x320) | 240x264: below the 24-pixel status bar, above a 32-pixel soft key bar | 240x320 |
| C65 (130x130) | 130x94: below an 18-pixel title bar, above an 18-pixel soft key bar | 130x130 |

Each switch calls `sizeChanged`. A canvas without commands is the normal size too.

**FW89** gives a canvas the whole screen, or the suite's own size ([java.md](java.md#screen-size)),
in both modes; the switch only calls `sizeChanged`.

## System properties

`microedition.platform` is `SIE-S75/40` on the S75, `SIE-EL71/45` on the EL71 and `C65` on the C65.
`microedition.locale` is `en`, `microedition.encoding` is `ISO8859_1`, and the profiles are MIDP-2.0
and CLDC-1.1. `com.siemens.IMEI` is the phone's IMEI (15 digits).
