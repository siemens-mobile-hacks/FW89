# The stock Siemens phones' keys and canvas for a MIDlet (facts)

These are the facts behind FW89's Siemens key set (`fw89.midp.Keys`,
[java-vendor-api.md](java-vendor-api.md), [decisions.md](decisions.md) D73) and its canvas
sizes (D74).

**Source.** The stock firmwares S75v40 and EL71v45 were booted in the emulator (pmb887x).
They ran a key-echo MIDlet written for the purpose: it logs `keyPressed`, `keyReleased`,
`keyRepeated`, `getGameAction`, `getKeyName` and `getKeyCode`, the life-cycle calls and the
system properties. It was installed into a copy of each fullflash's FFS under
`/Games/KeyEcho` and started from the stock Games menu. Keys were pressed through the
emulator, and the MIDlet's screen was read from screenshots. No firmware code was read. One
supporting observation: the EL71v45's ROMized Java data holds an int array at 0xA046326C
that contains `-1, -59, -60, -61, -62, -26`, in that order, next to small integers. That is
consistent with the table below, but it is not the source of it.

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

- `getKeyCode`: UP -59, DOWN -60, LEFT -61, RIGHT -62, FIRE -26; GAME_A to GAME_D 49, 51, 55
  and 57 (the digits 1, 3, 7 and 9).
- The soft keys report FIRE as well as the centre key.
- `hasRepeatEvents()` is true. A held key repeats about every 0.4 s, after about 0.4 s.
- A canvas in full-screen mode also gets -1, -4 and -26.
- **End:** on the S75 the MIDlet gets `keyPressed(-12)`, then `pauseApp`, `hideNotify`,
  `showNotify`, `destroyApp` and `hideNotify`. On the EL71 it gets `destroyApp` first, then
  `keyPressed(-12)`. (The emulator shows the camera key failing with "An error occurred!"
  because it has no camera.)

FW89 gives a Siemens-set suite the same codes for the keys its UI passes on: the soft keys,
the joystick, the digits, `*`, `#`, Send and the volume keys. FW89 gives the same game
actions and the same names. The End key leaves the MIDlet, as before. The camera and side
keys are not passed on.

## A GameCanvas that suppresses key events (S68 v31)

The stock S68 v31 does not suppress keys. Its own Chess Master (Gameloft, in the owner's FFS
under `/Games/ChessMaster`) makes its `GameCanvas` with `suppressKeyEvents` true. It never
calls `getKeyStates()` and reads every key in `keyPressed`. Its code compares the codes with
-1, -4, -26 and -59 to -62, the table above. In the emulator, started from the stock Games
menu, it answers "Enable Sound?" with the right soft key and leaves "Press any key" on the
joystick centre. Up and left then move through its menus, and a game is played with the
joystick. So the soft keys, the centre and the arrows all reach a suppressed canvas. The
codes the S68 gives were not echoed one by one: Chess Master working with the Siemens set is
consistent with the S75's and EL71's table, but is not a measurement of it. FW89 suppresses
nothing for a Siemens-set suite either; other sets get MIDP 2.0's rule, the game keys only,
never the soft keys (`GameCanvas.keyEvent`).

## Canvas size

| | normal | `setFullScreenMode(true)` |
|---|---|---|
| S75 (132x176) | 132x154: from the top, with a 22-pixel soft key bar below | 132x176 |
| EL71 (240x320) | 240x264: below the 24-pixel status bar, above a 32-pixel soft key bar | 240x320 |

Each switch calls `sizeChanged`. A canvas without commands is the normal size too.

## System properties

`microedition.platform` is `SIE-S75/40` on the S75 and `SIE-EL71/45` on the EL71.
`microedition.locale` is `en`, `microedition.encoding` is `ISO8859_1`, and the profiles are
MIDP-2.0 and CLDC-1.1. `com.siemens.IMEI` is the phone's IMEI (15 digits).
