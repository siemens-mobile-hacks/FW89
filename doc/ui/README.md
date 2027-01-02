# FW89 UI design

What the UI looks like and how it behaves: conventions, every screen with its keys, the status bar,
theme, icons and fonts. The S75, S68, C81 and SGOLD phones use the `compact` density at their panel size,
the 240 × 320 ones (EL71, E71) the `regular` one; "S75" and "EL71" below stand for the two unless a
sentence is about that phone alone.

| What | Where |
|---|---|
| Design tokens (the LVGL theme is generated from them) | [tokens.json](tokens.json) |
| Icons | regular: [assets/icons/phosphor/](../../assets/icons/phosphor/); compact: [assets/icons/pixel/](../../assets/icons/pixel/); [adding one](#adding-an-icon) |
| Fonts | regular: [assets/fonts/](../../assets/fonts/) (Noto); compact: [assets/fonts/pixel/](../../assets/fonts/pixel/) |
| Boot image | [assets/images/boot/](../../assets/images/boot/) |
| The screens as they are | the goldens in `test/host/ui/goldens/<board>/` and `test/emu/<board>/goldens/` |
| Interactive mockup page (works from the file alone) | [mockups/index.html](mockups/index.html) |

The mockup page is where the look was designed and still the place to try a change of it. It does
not follow the firmware: where it differs from this text or the goldens, the page is behind.

## Using the page

Open `mockups/index.html` in a browser. Both phones run the same state: the S75 (132×176,
`compact`) and the EL71 (240×320, `regular`), each at 1:1 and 3×.

- Keys are the emulator's (pmb887x-emu `docs/usage.md`): arrows, Enter (centre), F1/F2
  (softkeys), F3 (Send), F4 or Esc (END), F5 (MUSIC), F6 or P (PLAY_PAUSE), F7 (PTT, EL71),
  F8 (CAMERA), F9 (BROWSER, S75), digits, `*`, `#` (or `/`), `+`/`-` for volume. Extras of the
  page: `[` and `]` for the softkeys, Backspace for the right softkey (it erases in text input),
  A for the app switcher (BROWSER/PTT), H for the headset button. Both phones run one state, so
  BROWSER and PTT both open the switcher. The numpad rows map as in the emulator
  (7 8 9 = 1 2 3). The keypad beside the phones does the same with the mouse; holding a button is
  a long press (700 ms).
- *Hardware* switches the charger, the memory card and the EL71 slider, and sets the battery level
  (10 % shows the low-battery warning, 3 % the shutdown countdown).
- Controls at the top: phone theme (dark/light), interface language (English/Russian), main menu
  (list/grid), zoom (3×/2×), pixel grid on the 3× view.
- *Every screen* lists all screens at 1:1 on both phones; clicking one loads it on the bench.
  Each has a stable link, `index.html#<id>` (the ids are in the table below).
- *Flows* presses the keys for you, step by step: keeping apps running and switching between
  them, closing an app from the switcher, switching off and on, and erasing with the right
  softkey in the rename editor.
- *Fit check* renders every screen at both sizes in English and Russian and measures all fixed
  interface text.

**Rebuilding the page:** the fonts, icons, tokens and the boot image are embedded between
`@generated` markers; the S75 view uses the pixel fonts and pixel-art icons of the firmware,
rebuilt from `assets/fonts/pixel` and `assets/icons/pixel` on every run. After editing
`tokens.json`, the icon list, the pixel icons or fonts, or the boot image, run

```sh
python3 tools/ui/mockup_assets.py                       # icons, tokens, boot image
python3 tools/ui/mockup_assets.py \                     # also re-subset the fonts
    --noto 'NotoSans[wdth,wght].ttf' --noto-jp 'NotoSansJP[wght].ttf'
```

It needs fontTools and brotli (`tools/requirements.txt`). The CJK subset holds only the characters
the page uses, so re-run with the fonts after adding CJK sample text, or after changing a `cjkSize`
in the tokens (the scaled CJK caption face is generated from it).

## Adding an icon

```sh
tools/ui/add_icon.py heart          # any number of names, as https://phosphoricons.com has them
```

It appends the name to [ICONS](../../assets/icons/phosphor/ICONS), fetches the bold and the filled
drawing from the pinned Phosphor package, writes `FW89_ICON_HEART` into `fw89/icons.h`, and appends a
draft of the pixel drawing at every size to `assets/icons/pixel/*.txt`, for the phones of 132 pixels.
**Look at the drafts** and edit the ones that aren't clear: `#` is ink. Commit all it changed, with the
SDK's next minor version ([sdk/README.md](../../sdk/README.md#versions)), as `icons.h` is a header. A name
added to `ICONS` by hand works too: run the command without names.

- **An icon that Phosphor lacks:** draw `NAME-bold.svg` and `NAME-fill.svg` (256 × 256, filled paths)
  into `assets/icons/phosphor/bold/` and `fill/` first, and list it in `PROVENANCE` there.
- **The order never changes:** an icon's line in `ICONS` is its number in built apps. The build refuses
  another order. There is room for 256 icons.
- **Large icons need nothing.** At the hero size (56 pixels, 32 on 132 × 176) the image has only the
  icons that `ui/` and `apps/` draw so: an empty screen, a panel's `FW89_ICONSIZE_HERO`, the lock.
  `tools/ui/large_icons.py` finds them in the sources (`--list` shows them), and the build follows. Only
  an icon that is chosen while FW89 runs, such as `fw89_empty(s, file->icon, …)`, can't be read from the
  source: the build stops and gives the line to add to
  [assets/icons/large.toml](../../assets/icons/large.toml). The host walks fail when a screen draws a
  large icon that the image lacks.
- **All others at the hero size** are in the package `icons`, for apps from elsewhere. Without the
  package, or while the store writes, the menu's size is drawn in the middle of the same space; the
  large one follows when the package can be read again. A RAM boot has no package.
- **An icon pack** shows FW89's own icon until it has a picture for it
  ([icon-packs.md](icon-packs.md#making-fw89s-packs)).

What is missing somewhere stops the build with the file's name and the command to run.

## Conventions

On the 130 × 130 phones the status bar is visible on the idle screen. Apps and menus use
the space for content. With an 18-pixel title and 16-pixel softkeys the body is 96 pixels
high, or 114 without a title. Full-screen content uses all 130 × 130 pixels. A menu row
(Developer) is as high as a row of two lines, so three fit. Dialogs have narrower margins, a long
text scrolls by whole lines, and an error takes the place of a toast that is showing, which would
cover its text. None of these phones has a card slot. The host tests `ui.square.s75` and
`ui.square_*.s75` compare the main pages with `test/host/ui/goldens/square/`.

- **Softkeys:** left is *Options* (or the confirm action, such as Done, where a screen has no
  options); the centre key does the main action, shown as an icon in the middle of the softkey
  bar; right is *Back* or *Cancel*. In text input the right softkey is *Clear* while there is
  text (see the editor below).
- **END (D20, D213)** does what [Settings → Keyboard → Keys](#keys) says, by default:
  - Short press: the idle screen, from any app or screen. Nothing is closed or backed out: every
    running app stays on the screen it was on, and the main menu and the dialler (its number
    dropped) close. With a dialog, options sheet or progress open, it is cancelled first (a copy
    in progress stops). On the idle screen it opens the Phone menu (`power-menu`), and closes it
    again. On the E71 and the SK65, which have no key for the switcher, it opens the switcher, on
    the idle screen too, and a second press goes to the idle screen.
  - Held: back one screen, like the right softkey (Cancel in dialogs, close in options sheets; in the
    editor back without saving).
- **END, whatever it is set to:** in a call it rejects or hangs up ([Calls](#calls)), also on the idle
  screen that the switcher put in front of one, and held it goes to the idle screen behind the call.
  In the switcher a short press goes to the idle screen, held it closes the switcher. Held on the
  idle screen it switches the phone off, and held on a phone that is off it switches it on. While the
  keypad is locked, holding it does nothing.
- **No `C` key:** Siemens phones have none, so nothing in the UI depends on one.
- **Running apps (D20):** see [Running apps and the switcher](#running-apps-and-the-switcher).
- **The other keys that work on every screen** (the switcher's, music, play/pause, camera and volume keys)
  do what [Settings → Keyboard → Keys](#keys) says. Which of them a phone has, and their names, are in
  `boards/<board>.toml` and boardgen's SGOLD tables ([hw/keypad.md](../hw/keypad.md#the-keys-names)).
- **The wired headset's button** plays and pauses, also while the keypad is locked; held it is the next
  track. In a call either answers or ends it, and answers a second one that waits. **Send** opens the
  calls on the idle screen and answers an incoming call ([Calls](#calls)).
- **A key held while its press opens another screen** does nothing there until it is pressed again.
- **Keypad lock:** hold `#` on the idle screen, or the automatic lock, or closing the slider; see
  [Keypad lock](#keypad-lock).
- **Lists:** wrap around at both ends; scroll by whole rows; a 2–3 px scroll bar on the right and a
  position counter (`3/10`) in the header when the list is longer than the screen. On the small screens a
  title that doesn't fit beside it is set smaller, and beside a badge too the counter gives way to it.
  Rows of an open list that show the time follow each minute, keeping the focus and the scroll place. Digits 1–9 open
  rows directly in Library, Settings, Developer, Other and the Keyboard pages. A row may lead with a picture
  instead of an icon (`fw89_row.image`: a game's icon in Apps): fitted to the cover thumb's square
  (22/36 px; 18/30 px in a one-line row, `FW89_SIZE_ROW_IMAGE`) on a raised tile, a picture up to half that size grown by whole pixels; the rows
  without one keep their icon centred in the same square (`FW89_ROW_IMAGE`), so the text lines up.
- **Text that may not fit:** fixed interface text must fit (the fit check enforces it). Names
  from data (file names, tags, paths) end in an ellipsis and scroll sideways when their row is
  focused (28 px/s, 1.2 s pause at each end; LVGL `LV_LABEL_LONG_SCROLL`-style). Tag values are
  shown as stored, never translated. A text that scrolls is drawn once into a strip as long as it
  is (`ui/theme/marquee.c`, up to 24 KiB from the system heap while it scrolls), and each step
  shows another part of the strip. LVGL draws it letter by letter when the strip can't hold it: an
  emoji, a letter without a glyph, a longer text or no memory.
- **Text pages** (`fw89_textview()`; `fw89_textview_dense()` in the log font): Up/Down scroll three
  lines, 3/9 a page up/down; Left/Right scroll sideways where the page doesn't wrap its lines.
- **Overlays** (system-modal layer of the app manager): dialogs are centred (Up and Down scroll a
  text too long for the screen), options menus are
  bottom sheets, toasts and the volume overlay sit above the softkey bar. A dialog's actions are
  on the softkeys; the centre key presses the only one. The scrim is `scrim` from the tokens.
- **Errors:** a failure the user has to know of is a dialog titled *Error* over every screen
  (`fw89_error`, `ui_error_show`; `ui/chrome/layer.c`; path `+error`), which stays until **OK**, the
  right softkey or centre. A text longer than the screen scrolls with Up/Down.
  - The other keys do nothing, but for those set to volume or playback, and END: END closes it and, if
    it is set to that, goes to the idle screen; held it only closes it. The keypad still locks, and the error waits behind the
    lock.
  - Up to four errors and eight notices (the same dialog for what isn't a failure) wait their turn,
    oldest first; one more is a toast. The same text again is one error.
  - Start-up, switching off, charging, the SIM PIN and battery dialogs come first. So does a call:
    an error from before it shows after it, one raised during it shows over it (END still ends the
    call) but never while the phone rings.
  - What may be missed stays a toast (1.8 s, up to three lines): confirmations and hints, a song
    that can't play in the background, digits or letters over a limit, T9 without a match, a page
    number out of range, a picture that can't be sharpened or shows its preview, a message that
    can't be marked as read.

## Keypad lock

**Locking.** Hold `#` on the idle screen. The automatic lock comes after the set time (off by default);
it locks only on the idle screen, under a notice too, never in an app, a call, an alarm or a dialog with a
question, but then once the idle screen is back without a key. On the EL71 and the SL65 closing the slider
locks as *Settings, Keyboard, Keypad lock, When closing the slider* says:

| Setting | Closing the slider |
|---|---|
| Do nothing | changes nothing: the screen, its light and the app stay. An unlocked keypad stays unlocked, a locked one locked |
| Lock on the idle screen (default; on small screens *Lock if idle*) | locks if the user has nothing open, else as *Do nothing* |
| Always lock | locks from any screen and goes to the idle screen. Apps, their dialogs, playback, the Voice recorder and a call go on; filming ends and the video is kept, as whenever Camera leaves the screen |

At each setting the keypad's light goes off and stays off until the slider opens. When closing locks, the
screen goes dark after 3 s, or at once if the keypad was locked already; not during a call. The SK65 has no
such setting: turning its keyboard in always locks, and `#` stays in reach.

The idle screen counts as such when no app, menu, switcher, dialler, file offer or options sheet (the Phone
menu too) is in front. What comes by itself doesn't count, only what is behind it does: a call, a ringing
alarm, a battery warning, the SIM's PIN, an error, a toast. Nor do apps in the background, whether they
play or record. A call and a ringing alarm stay in front and go on.

**While locked** every key of the phone is stopped, the media keys too, and shows how to unlock. In the
dark the first press only lights the screen; END also acts. These pass:

| Key | When |
|---|---|
| every key | an alarm rings |
| every key but a held END | the call screen is in front: the call is answered, ended, and its volume set |
| the volume keys | a call rings or goes on |

All keys pass one check before they can do anything (`lock_key()` in `ui/appmgr/appmgr.c`; the rules
are in `ui/appmgr/lock.c`). What [Settings → Keyboard → Keys](#keys) sets comes after it: on a locked phone none of it
runs.

**Unlocking,** as the stock ([hw/keypad.md](../hw/keypad.md) facts 21, 22, 24):

- Holding `#`. The card says "Hold # to unlock"; its bar fills while `#` is down, and is empty again when it
  is let go too early.
- Opening the slider, whatever locked the keypad. It lights the screen. Half-way it only lights it.
- With the slider closed, over the `#` key, the card says "Press END or open the slider" for 4 s. A short
  END asks "Press OK to unlock" for 3 s, with *OK* on the left softkey, which unlocks. The centre key and
  the right softkey close the question.

When the slider moves the card changes to the way that works there. A call or an alarm that comes takes it
away. A dialog that waits for an answer (an
error, the SIM PIN, a battery warning) shows the padlock in place of its softkeys while the keypad is
locked and takes its keys once it is unlocked.

## Running apps and the switcher

The idle screen and the main menu are not apps.

- **Leaving keeps an app running:** END, switching in the switcher, or the music key. Each running
  app keeps its own screen stack and comes back on the screen you left. Opening a running app again
  (from the menu, the idle softkeys or the switcher) resumes it; Now playing (idle Down, the music
  key) resumes Music and shows Now playing, or its library with nothing queued.
- **The music key leads into Music and back,** from any screen: pressed in Music, whichever of its
  screens, menus or questions is open, it shows what was there when Music came in front (the idle
  screen, the main menu, an app where it was left). Playback goes on.
- **Backing out of an app's first screen closes it.** The exception is Music while a song plays:
  it keeps running in the background, at its first screen. Starting playback from the idle
  screen or with the play/pause key starts Music in the background; the screen in front stays the
  switcher's first card, and Music is the next.
- **While a call or a recording uses the sound,** nothing that starts a song does: play, the next or
  previous song, a song chosen in Music or Files. The toast *Can't play during a call or recording*
  says so, and the queue keeps its song and position.
- **Playing a file from Files** opens Now playing in Music. Backing out of it returns to Files,
  which kept its folder.
- **Back from what another app opened** returns to that app, also when the opened app was already
  running and shows the file on a screen it had: a picture opened in Gallery returns to Gallery.
  USB, which opens when a cable is plugged in, goes back the same way.
  Bringing the opened app to the front from the menu or the switcher ends that.
- **The switcher** (`switcher`): a full screen titled "Running apps" with a position counter, with the
  running apps, the open main menu and dialler, and the idle screen (the clock icon),
  most recent first (the one in front first). Its look is a setting (Settings → Appearance → Task Switcher):
  - **Cards,** the default on the 240 × 320 screens: each is a thumbnail of the app's screen, or of the
    idle screen as it was last shown, with the neighbours peeking in at the sides. Below the card in
    focus are the app's icon and name and, on the large screens, where it is ("Now playing · <title>", a
    folder name, "Display"). An icon for every one follows, with the digit that leads to it, as many as
    fit around the one in focus.
  - **List,** the default on the smaller screens: a row each with its digit, icon, name and where it
    is. On the square screens the rows are lower, six of them, and where it is stands beside the
    name, if both fit whole. The longest app names fit whole (`test/ui/switcher-names.walk`).
  - Where the app is isn't said when it is the app's own name, nor, after another language was chosen,
    until the app's screen has been in front again.
  - Music has a green mark while it plays: a dot on its icon among the cards, the play icon in the list.
  - An app may name itself there while it runs (`fw89_app_set_label`): Java shows the running MIDlet's
    name.
- **It opens on the second one** (as XTask): the app or idle screen used before the one in front,
  so pressing the switcher key twice swaps between two. On the idle screen that is the most recent
  app.
- **Switcher keys:**
  - Left/Right (or Up/Down): choose. 1–9: switch to the one with that digit at once.
  - Centre, or the switcher key again: switch (to the idle screen on its card).
  - Left softkey *Idle*, or END: to the idle screen; the apps keep running.
  - `#`: close the app in focus; closing Music stops playback, and the queue is kept. The idle
    screen can't be closed (`#` does nothing there), nor can an app that is pinned meanwhile. Held:
    close all but the one in focus, after a question that names them.
  - `*`: a screenshot of the screen the switcher was opened over, saved and the switcher closed.
  - A line above the softkeys says both, "Kill" after a boxed `#` and "Screenshot" after a boxed `*`; in
    the square screens' list it takes the place of the title and the counter. The
    first is left out where `#` does nothing, the second in the SGOLD shell, without screenshots.
    While the screen is recorded, it names `0` instead ([Screen recorder](#screen-recorder)).
  - Right softkey, or END held: back. Over the question a held END closes only the question.
  - The idle screen always has a card, even when it is the only one.
  - During an active call the switcher key opens the task list. Choose Call to return.
    Incoming calls and the keypad lock retain priority.
  - Dialogs and progress appear on their owning task, including package installation,
    updates and removal. Switching away keeps the job running. The App store also stays open on Back
    from its first screen while a [system update](../system-updates.md#while-it-runs) runs, and its
    question waits there. Firmware isn't installed during a package job: the installer says to wait.
- **Thumbnails** are snapshots taken when an app leaves the foreground, in RGB565: 108 × 144 on the
  240 × 320 screens, 53 × 70 on the 132 × 176 ones and 36 × 36 on the square ones; 30.4, 7.2 or 2.5 KB per
  app, and one more for the idle screen.

### Keys

Settings → Keyboard → Keys (`apps/settings/keys.c`; `ui/appmgr/keys.c`, D213) has what each key that works on every
screen does when it is pressed and when it is held.

| Id | Screen | Keys |
|---|---|---|
| `keys` | The phone's keys, each with what a press and a hold does ("Nothing" dimmed), the softkeys with a hold only, then *Reset to defaults*, which asks first | centre |
| `key` | Press and Hold of one key; below END's what can't be changed, below a softkey's that a press does what the screen shows | centre |
| `key-action` | The actions, the one in use marked. *Open app*, *Open Setting* and *Call number* open that part of the picker of [targets](#targets); the key then shows the name of what was chosen | centre |

| Action | What it does |
|---|---|
| Open switcher | Opens the switcher; in it, switches to the one in focus |
| Idle screen, then Phone menu | The idle screen; on it, opens or closes the Phone menu |
| Idle screen | The idle screen |
| Back | As END held does by default; on the idle screen nothing |
| Stop current app | Closes the app in front and shows the one used before it, or the idle screen without one. Not a pinned one, nor in the switcher; on the idle screen nothing |
| Screen off | As the backlight's timeout does |
| Back, then screen off | Back; on the idle screen, Screen off |
| Lock keypad | The idle screen, locked, dark after 3 s |
| Now playing | Opens it in Music; in Music, back to what was in front before |
| Play/pause, Next track, Previous track | Playback; with a video in front Play/pause is the video's. Play/pause does nothing in a call; outside Music a toast confirms it |
| Volume up, Volume down | The volume, with its overlay |
| Open Camera | Opens Camera; in it, the shutter. Not on phones without a camera app |
| Open app, Open Setting, Call number | What was chosen; no Call number on the SGOLD phones |
| Nothing | Nothing |

- **Defaults.** END: [above](#conventions). The switcher's key: Open switcher, held Stop current app. The
  other keys do what their names say, Voice memo opens Now playing (Play/pause on the S68, nothing on the
  SL65), and none of them has a hold; neither have the softkeys.
- **A key with a hold** acts on its release, or after 0.7 s held; without one, at once.
- **Volume** actions repeat while the key is held.
- **Softkeys.** The press always does what the screen shows. With a hold set it comes on the release,
  in Java programs too, which then never see that key held. The softkeys of a call, an error, a system
  dialog and the locked keypad have no hold.
- **In a call** the volume keys set its volume, and END and Send are the call's, whatever is set.
  On a screen that has tried a ringtone they set how loud it rings.
- **On a dark screen** the first press only lights it, but for END and keys set to volume or playback.
- The changed ones only are in `keys/layout` beside the [main menu's file](#main-menu), in its format.
  Settings → Reset settings brings the defaults back too.

### XTask

The Siemens task managers FW89's switcher and END follow: XTask and XTask3 (svn_boba_mirror,
`ARM/XTASK`, `ARM/XTASK3`) and XTask4 (siemens-mobile-hacks/xtask4, `src/` at 6202093). None
has a licence file or header, so FW89 takes their behaviour only, never their code.

| | XTask | XTask3 | XTask4 | FW89 |
|---|---|---|---|---|
| Opens with | INTERNET (NSG), POC (ELKA), Enter held (SGOLD) (`main.c`) | "Activation key", short press: 0x11, 0x15 (ELKA), 99 (SGOLD) (`config_data.c`) | the same, RED on ELKA (`config.c`) | its key ([Keys](#keys)); END on the E71 and SK65 |
| Order | most recent first; the queue walked bottom-up, each prepended (`gui.c` `GetNumberOfDialogs`) | the same, daemons last (`gui.c`) | the same (`dialogs.c` `BuildDialogList`) | most recent first |
| Idle screen | always an entry, "IDLE Screen" | "Show IDLE screen", on | "Show IDLE", on | a card, "Idle screen" |
| Cursor at opening | the second entry (`gui.c` `CreateMenu(..., 1, ...)`) | the second, if there are two | the second, if there are two (`ui/ui.c` `UI_Create`) | the second card |
| The key again inside | Centre: switches (`main.c` sends ENTER) | the same | the same (`main.c` `KeyHook`) | switches |
| Centre / right softkey | switch / back | the same | the same (`ui/ui.c` `OnKey`) | the same |
| Left softkey | "Idle" | "Idle" | "Options": Show IDLE, Close CSM, Close all, Exit (`ui/menu_options.c`) | "Idle" |
| Close a task | `#` (not the idle entry) | `#` or Left | `#` or Left (`csm_utils.c` `CSM_Close`) | `#` (not the idle card) |
| Other keys | 0 bookmarks, 1–9 start one | the same; `*` shows the daemons | the same | 1–9 to that card, `#` held closes the others |
| Red key mode (NSG) | "Hide all tasks" by default; As in FW, Classic (red = right softkey) | the same | "As in FW" by default | as "Hide all tasks" |
| Red short, outside the list | the idle screen to the top, tasks kept (`main.c` `my_keyhook`) | the same | the same, when chosen | the idle screen |
| Red held, outside the list | the firmware's own red press: back or close of the screen | the same | the same | back one screen |
| Red on idle, in a call | the firmware's | the same | the same | Phone menu, switches off; the call's |
| Red inside the list | short: nothing; held: the firmware's, closes the list | the same | the same | short: the idle screen; held: closes the list |
| While locked | doesn't open | opens ("Enable if keyboard locked", on) | doesn't open | doesn't open |

## Screens

Ids are the names the code, the walks and the page (`index.html#id`) use. "Keys" lists what each
screen adds to the conventions above.

### Boot and idle

| Id | Screen | Keys |
|---|---|---|
| `boot` | The Viktor89 snowflake (120 px on the S75, 216 px on the EL71), centred, with FW89's version and commit below it on the theme background. A trailing `+` after the short Git hash marks changes to tracked files at build time. See [Boot image](#boot-image) | – |
| `idle` | Status bar with the time and network name, the SIM's provider below it when the SIM or a foreign network calls for it ([names](../gsm.md)), the chosen widgets (by default Clock, Free space on tall phones with a card slot, and Player), softkeys with the names of what they open (Music and Files by default, Music and Phone on the E71 and the SK65) and the menu icon between them | Every key but END does what [Settings → Keyboard](#idle-screen-and-main-menu-keys) gives it; these are the defaults. Centre: main menu. The softkeys: their targets, an app resumed where you left it (Music: Now playing when it starts, Library when nothing is queued); one without a target has no name and does nothing. Up: nothing. Digits, `*` and `#`: the dialler with that sign. Left/Right: previous/next. Down: Now playing. Hold `#`: lock. Hold `*`: all ringtones off or on ([Sound profiles](#sound-profiles)). END: the Phone menu (`power-menu`). Hold END: the phone switches off. Send: the [dialled calls](#call-lists) |
| `idle-paused` | Paused and charging (status bar shows both) | as idle |
| `idle-empty` | Nothing queued, no card: the widget shows "Nothing playing", the card line "No memory card", "Can't read the card", or "Shared with PC" while a PC has the slot | as idle |

**Settings → Appearance → Idle widgets** has six rows, or four on 130×130 phones.
A small widget uses one row and a large widget uses two. The badge counts occupied rows.
Centre adds, changes or removes a widget. The picker lists the available sizes and dims
choices that need more free rows. Enlarging a widget takes the nearest empty row.
Press Move, use Up or Down, then press Centre or Place. Cancel restores the old order.
You can move an empty row to leave space for the wallpaper.

Clock is large. Date, Network, Free space, Sound profile and Bluetooth (where supported)
are small. Network shows signal bars with the network name, Network Search or GSM off.
Free space shows the card status or, on a phone without a slot, the phone's free space.
Player, Next alarm, Next reminder, Pinned note and Missed events come in both sizes.
The keypad lock hides pinned notes and text published by [apps](../../sdk/guide.md#idle-widgets).
Removing an app leaves its rows empty. Reinstalling restores the widgets if the layout
hasn't since been edited. The old top and bottom choices keep their positions.
Missed events counts calls and organizer alerts waiting for acknowledgement. Next alarm and Next
reminder count a snoozed one from when it comes back.

### Main menu

Settings → Appearance → **3×3 menu** shows a fixed grid, the default on square phones
(C65, C6V, C72 and SL65). The first two rows stay in place. The bottom row shows the
tiles for `*`, `0` and `#`. Keys `7`, `8` and `9` also open those tiles, respectively.
Apps from the hidden row are available in Other. Turning off 3×3 restores the hidden
row with its assignments intact.

The title names the selected tile, or says *Empty*. Use the arrows and Centre, or press the key of
the tile. Every place but `*` can be changed; these are the defaults:

| Left | Middle | Right |
|---|---|---|
| 1 Contacts | 2 Developer | 3 Agave, the web browser |
| 4 Camera (where available) | 5 Messages | 6 App store |
| 7 Apps | 8 Mediaplayer | 9 Gallery |
| * Other | 0 File Explorer | # Settings |

A place whose app the phone doesn't have (Camera on the S68) is empty. The App store is there on every
phone, also in the 3×3 menu.

- **Changing it:** *Options* (left softkey) on a tile: *Change* (*Assign* on an empty place) opens
  the picker of [targets](#targets), *Move*, *Remove*, and *Reset menu*, which asks first. While a
  tile is moved it follows the cursor, the title says so, and Centre or a key makes the two places
  change their targets; Cancel leaves everything as it was. On an empty place the key only selects
  it, and Centre opens the picker. `*` is always Other: nothing can be put there. The same list of
  places is in Settings → Keyboard → [Main menu](#idle-screen-and-main-menu-keys), with *Change*, *Remove* and *Reset
  menu*. Both ask before *Change* or *Remove* takes away a folder, whose shortcuts go with it.
- **Folder shortcuts** follow the keypad in both user folders and Other. Keys `1` to `9`
  open the first nine items. Press `*` for the tenth, `0` for the eleventh or `#` for the
  twelfth. An unused key does nothing. Select Add shortcut with the arrows and Centre.
- **Other** has everything of the image that the menu doesn't show, About first, then by name in the
  interface's language. An app taken out of the menu is there again (a toast says so), one put into
  the menu leaves it. *Enter PIN* or *Enter PUK* is above About while the SIM waits for it, and the
  SIM menu is listed when the SIM has one. An app whose package isn't installed is dimmed, as in the
  menu; opening it says so and offers the App store. A new app of the image needs no entry of its own
  (`collect_other`, `ui/appmgr/appmgr.c`). Installed packages and Java programs that the image has
  no place for are listed in Apps, whether they are in the menu or not.
- **Storage:** `/data/fw89var/apps/mainmenu/layout` holds only the places the user changed, the idle
  screen's keys as places 12 to 31 with them, so a new default reaches the others with an update.
  It is checked and replaced whole: a damaged file gives the defaults. *Reset menu* and *Reset
  keys* leave each other's places alone; Settings → Reset settings resets both.

Developer contains Cell monitor, then System log: the newest lines of the system log's RAM ring
(`fw89_system_log()`) in the log font (`fw89_textview_log()`: 10/12 px on the 240 × 320 screens, 5 ×
8 pixels on the others), opened at its end; its Options (left softkey) turn line wrapping off and on
(`fw89_textview_wrap()`, kept); then Logging, the switch of the system and charging logs. While it
is off the System log page says so; then Vibration: pulses of 0.5 s at strength 30, 60 and 100,
one of 3 s, short ones of 20, 50 and 100 ms, a MIDlet's of 100 and 500 ms, and the stock's own test
([../powerd.md](../powerd.md#vibration)). A row played shows the motor's drive of 84; leaving the page
stops the motor, and a refused pulse shows its error number. Exit log lists the phone's crashes and
faulty turn-offs, newest first, the stock's own included, ordinary turn-offs not
(`fw89_exit_log()`, [../logs.md](../logs.md#where-a-panic-writes)),
a record a line (`FW89_ROW_DENSE`: 11 rows on the 240 × 320 screens): the time and a few words,
with the power icon for a turn-off and the warning icon for a crash. On the 132 × 176 screens the
days are captions above their records, so a row has only the time of day. A record opens as a dense
page in the log font (`fw89_textview_dense()`): its text, number, code, time and firmware, for a
crash the registers, and from FW89 the report: its part records joined, the last log lines and the
dump. `apps/developer/dense.c` makes the report fit: no empty lines, the seconds up instead of each
line's stamp, registers and the stack four words a line (two on the narrow screens), and `*` for
stack lines equal to the one above.

SIM card is one dense page with headings (`FW89_TEXT_HEADING`): a line that says how it is going
(*Works without errors*, *Errors: 3. All repeated successfully*, *The card stopped answering at
21:14*, *The card waits for the PIN*), then the card: first how many contacts and messages it holds
of how many places (*Contacts: 87 of 250*, *Messages: 12 of 30, unread 2*) and the same of its own,
service, last dialled and fixed numbers where it has those files, then its numbers and services. A
list that can't be read says why (*not readable: PIN not entered*), one that is being read how far
it is, and the page follows by itself. After that PIN and locks,
the last failures with their time, the communication's counters, the answers other than success, the
networks and the line. A line stands only for what is known. The page has the phone's local time,
the file and the console the system log's UTC with the uptime. What each value means and where it
comes from: [SIM information](../gsm.md#sim-information). Opened, it has
only those files read that nobody has read since the switch-on. Options: *Read again*,
*Save to a file* and *Save with numbers*, into `sim-<date>-<time>.txt` beside the logs. The first
file has only the first digits of the ICCID and the IMSI. `fw89 sim info` (or `fw89 developer sim`)
prints the page without either, since what an app prints goes into the system log. While GSM is
off the page says that its values are from before.

Crash now, behind a question, writes to an unmapped address: a real CPU fault, for trying the exit log,
the crash sound and the switch-off on a phone, images included
([../logs.md](../logs.md#crashes)).

Goldens of all these pages `developer-*` (`test/ui/developer.walk`). File viewers
open from Files.

The walks of the menu, Other, the picker, speed dial and the softkeys are `test/ui/menu.walk` (goldens
`menu-*`), `test/ui/shortcuts.walk` (`shortcuts-*`) and `test/emu/menu.walk`.

The Camera's viewfinder, keys and layouts are in [../camera.md](../camera.md#the-screen). Its left
softkey opens *Photo settings* (Resolution, Quality, File format, Exposure, Flash where the phone has
one, Save location, Help) or *Video settings* (Video size, Video format: MPEG-4 (MP4), the default, or
Motion JPEG (AVI), Video preview, Exposure, Save location, Help), by what the viewfinder takes. Save
location: *Default* (Pictures and Videos on the card while it is in, else on the phone) or a
folder chosen in the [folder picker](#folder-picker), which can make one. Photos and videos go to
the same folder. A chosen folder that is missing: the default, and *Folder missing* after the
photo or the recording.

On the S75, Camera opens from key 4 or the camera key, on the C81 from key 4.
The S68 has no camera and leaves this position empty. On the S75, C81, EL71 and E71 a JPEG photo
records in its Exif the phone ("Siemens EL71"), FW89's version and when it was taken, in the
phone's time zone; a BMP records nothing.

**Other → Search** or **Options → Search** lists applications and Settings pages together.
Type the digits of a word as in Contacts. Clear removes one digit. Centre opens the result. While the
SIM asks for its PIN, *Enter PIN* is found too.

**Options → New folder** assigns a named folder to the selected place; an app that was there is in
Other again, and a toast says so. On a folder the row is **Rename folder**. Open it and choose
**Add shortcut** to use the existing target picker. **Options** has *Remove shortcut* and *Rename
folder*. The switcher shows the folder's name. A folder holds up to twelve shortcuts, each of them once,
in [keypad order](#main-menu) and moves with its tile. Folders cannot contain other folders. Removing the tile leaves the original apps installed.

### Targets

What a place of the main menu, a key of the idle screen or a speed dial key opens
(`fw89/system/target.h`, `ui/appmgr/target.c`). The picker (`apps/shortcuts/pick.c`) is the same for all:

| Id | Screen | Keys |
|---|---|---|
| `target` | *From contacts* (with contacts in the phone) and *Enter number*, for speed dial only; *App*; *Settings page*; *Action*, for the idle screen's keys only | centre or the digit |
| `targets` | The apps by name: the image's, the installed packages and the Java programs. Or the pages of Settings in its menus' order, each with the page it is on below. Or the [actions](#idle-screen-and-main-menu-keys). A pill shows the digits searched for | 0–9 search, as in Contacts: the start of any word. Right softkey *Clear* takes a digit back, then *Back*. Centre chooses |

- **Names, not positions:** a target is saved as `tel:NUMBER`, `app:ID`, `java:PATH`, `set:PAGE` or `act:NAME`,
  with the name it had, so a restart or an update of the app changes nothing. The page ids are in
  `pages` (`ui/appmgr/target.c`) and never get another meaning. What moves keeps its old name as well
  (`moved`): `app:speeddial` and `set:display/menu` open their pages of Settings → Keyboard.
- **The list opens at once:** the Java programs come from the cached list that Apps shows too
  (`fw89/system/jars.h`). When it changes, the rows follow and the focus stays on its row. Two
  programs of one title have their files' names. They have the Java icon, not their own.
- **A Java program's own icon** is on its place in the main menu and in the pages of Settings → Keyboard
  (`ui/theme/java_icons.c`), from the first frame if it is one of the
  [kept icons](../java.md#the-icons-are-kept). Else a thread reads it from the jar, and until then the
  Java icon is there. A jar without an icon keeps that one. While the card is out, its programs keep
  their icons.
- **Settings pages** are all of its menus' pages. Not there: rows that do something at once (Reset
  settings, Erase drives, Drive sizes, Rescan music, Wallpaper) and the Bluetooth pages of
  one device. Back from a page opened this way leaves Settings.
- **One that is gone** (its package uninstalled, its jar deleted, the card out) stays, dimmed, under
  the name it had; opening it says what is wrong. It works again when the app or the card is back,
  and can be changed or removed. While packages are written they count as present.

### Flashlight

On EL71 and S75, choose **Other → Flashlight** to toggle the steady light.
To assign it to a menu tile, a softkey or a speed dial key, choose **App → Flashlight** in
the picker. All use `app:flashlight`. Assigning it leaves the light unchanged.
Launching it toggles the light without opening a screen. The same battery checks
apply as for [the Phone menu](../powerd.md). Like other apps, it leaves Other while pinned.

### Phone menu

The sheet of END on the idle screen (`power-menu`) is a target too, **App → Phone menu**
(`app:phonemenu`): it goes to the idle screen and opens there. A softkey calls it *Phone*.

### Idle screen and main menu keys

Settings → Keyboard has a page each for what the speed dial keys, the idle screen's keys and the main menu's
places open (`apps/shortcuts`). The Idle screen row shows the softkeys' names. Back returns to Keyboard.

| Id | Screen | Keys |
|---|---|---|
| `speed` | The keys 1 to 9 with what they open ([below](#speed-dial)) | centre or the digit |
| `idle` | Left and Right softkey, Centre key, Up, Down, Left, Right, Green key, then the keys 1 to 9, `*`, `0` and `#`, each with the icon and name of its target | Centre, or the digit, `*` or `#` for its own row: the picker of [targets](#targets), without phone numbers and with *Action*. Options (left softkey): *Change* (*Assign* for an empty one), *Remove*, *Reset keys*, which asks first and brings all the defaults back: for the softkeys Music and Files, on the E71 and the SK65 Music and the [Phone menu](#phone-menu); for the others [what they do on the idle screen](#boot-and-idle) |
| `layout` | The places of the [main menu](#main-menu) but `*` | as `idle`, with *Reset menu* |

- **Actions:** Open dialler and dial the key's own sign (digits, `*` and `#` only), Main menu, Dialled calls, Open switcher,
  Now playing, Play/pause, Next track, Previous track, Volume up, Volume down, Lock keypad and Screen off
  (`idle_actions`, `ui/appmgr/target.c`). An arrow, Centre, Send or a softkey set to a volume action repeats while held.
- **Holding a digit, `*` or `#`** does the same whatever its press is set to: [speed dial](#speed-dial), `+`
  for `0`, ringtones off or on for `*`, the keypad lock for `#`. So a digit or `*` that doesn't open the
  dialler acts when it is let go.
- **One key always opens the main menu,** the only way to Settings: the last one with *Main menu* can't be
  changed or removed, and an error says to give it to another key first.
- **On the idle screen** a softkey has its target's name in the interface's language, an app of the
  image its short one (*Music*, not *Mediaplayer*). Both have the same width beside the menu icon,
  52 pixels on the 132-pixel screens; a longer name ends in dots.
- **A target that is gone** stays there under its name, and pressing the softkey says what is wrong,
  as for the menu's places.
- The keypad lock, a call, a missed one and the other dialogs have softkeys of their own meanwhile.

### Speed dial

Hold a digit from 1 to 9 on the idle screen: a number is called through the normal dialler, an app
or a settings page opens, and Back returns to the idle screen. A key without a target opens the
[picker](#targets) for it; choosing assigns the key, a toast names it, and nothing is called or
opened. Holding 0 still enters +.

Held as the first digit of a dialler whose number was cleared, a digit calls its number, or
opens the picker if it has none (not while a call is on hold).
A digit of an app or a page stays typed there, as the dialler is for numbers, and a toast says
where it works. A long press after another digit leaves the typed number alone.

Settings → Keyboard → Speed dial (not in the SGOLD RAM image) lists the keys with icon and name. Press a digit or choose its row: *Edit* for a
number, *Change* (the picker) and *Clear*, which asks first. Numbers are digits with an optional
leading +, up to 32 characters, and show their contact's name. Each key has its own checked file,
`/data/fw89var/apps/speeddial/N`; a number is stored in a form older firmware reads too, any other
target in a second one. Reset settings clears the keys of apps and pages and keeps the numbers.

### Call lists

Other → Calls (`apps/calls`), and Send on the idle screen, which opens it on the dialled calls. There
are three lists, as in the stock: dialled, missed and received (answered or rejected). Left and Right
go from one to the next, and so do the lists' names in Options. The newest call is on top. A row has
the contact's name or the number, the time (the date of another day) and the length of a call that
connected; a missed number that called more than once says how often.

Centre or Send calls the number in focus, which is the last one after opening: Send twice on the idle
screen repeats the last call. Options: Call, Send message, Add to contacts (a number without a
contact), Details, Delete, the other lists, Delete all and Contacts. They are about the entry they were
opened for, also when a call moves the list meanwhile; if its number called again, Delete leaves the
new entry.

A list holds 20 numbers. A number that calls again moves to the top instead of taking a second row.
Each list is a checked file of its own in `/data/fw89var/apps/calls/N` (`ui/sdk/call_log.c`),
replaced once when a call ends, so a missed call is there after a restart too. A number that couldn't be called
for lack of a network, or because the SIM was still being read, is a dialled one too, to call it again; one that
fixed dialling refused isn't. A call to a number of the SIM's fixed dialling, an emergency call and one that the SIM menu makes are listed like others; a
USSD code is not a call. Numbers never go into a log.

### Contacts

`apps/contacts` is at 1 in the main menu, and Down in the dialler opens it. The list is the SDK's
(`fw89_contact_pick`, `ui/sdk/contact_pick.c`); Messages and Speed dial choose numbers from the same
one. The walk is `test/ui/contacts.walk` (goldens `contacts-*`).

| Id | Screen | Keys |
|---|---|---|
| `contacts` | The names, sorted as the library sorts. A pill shows the digits searched for, and only the last ones when they would push out the title | 0–9 search: a digit stands for the Latin and Russian letters of its key at the start of any word of the name; three digits or more are found in the numbers too. Right softkey *Clear* takes a digit back, then *Back*. Centre opens the contact, Send calls its first number. *Options*: New contact (with 1000 it says at once that the list is full), Import .vcf, Export to the card. After a contact is saved the list stands on it |
| `contact` | Its numbers with their type, e-mail, birthday with its reminder, and note | Centre on a number: *Call*, *Send message*; on the e-mail or note: the whole text; on the birthday: the editor. Send calls the focused number. *Options*: Edit, Delete (asked first) |
| `contact-edit` | Name, up to three numbers, e-mail, birthday and its reminder, note | Centre edits a field; on a number: Edit, Type (Mobile, Home, Work, Other), Remove. *Save*; *Back* asks before it drops changes. A contact needs a name |
| `contact-add` | A number from the dialler or a message: *New contact* or *Add to a contact* | |
| `contacts-file` | Import and export: the question (for a `.vcf` opened in Files), an import's progress, then what was added, what was there already and what could not be read | While it imports: *Cancel* adds nothing; END leaves it going |

- **Storage:** `/data/fw89var/apps/contacts/vcf`, one vCard 3.0 file sorted by name, at most 1000
  contacts, replaced whole on every change. Its last line holds the number of cards and a CRC. A
  damaged file is never written over: it is renamed to `contacts.damaged-N.vcf`, an error says so,
  and importing it brings back what is readable. Until Contacts opens and does that, names are not
  looked up.
- **Birthday:** typed as DDMMYYYY, or DDMM without the year; an empty field takes it away. *Reminder* is
  off until it is switched on, for that day at 09:00 or another time
  ([Reminders](#reminders)). In the file they are `BDAY` (`--MMDD` without a year) and
  `X-FW89-REMIND`, so an export carries them.
- **Import** reads vCard 2.1, 3.0 and 4.0, UTF-8, Windows-1251 and Latin-1, and skips pictures.
  Text without a declared encoding that isn't UTF-8 follows Settings' legacy text encoding. A
  contact that is there already with the same name, numbers, e-mail and note isn't added again, but
  gets the file's birthday if it has none. An
  import that would go over 1000 adds nothing, nor does one that is cancelled or whose card goes
  while the file is read. It runs in short steps, so calls and keys work meanwhile; files over 8 MiB
  are refused. **Export** writes `contacts-YYYYMMDD.vcf` to the
  card, never over another file. Phones without a card slot have *Export to the phone* instead: the
  file goes to the phone's own memory, where Import, Files and a PC find it. That needs 256 KiB more
  than the file takes, else *The phone's memory is full.*
- **Whose number:** `+7 916 …`, `8 916 …` and the last seven digits or more of a national number
  are the same number; two full international numbers must be equal; a number of fewer than seven
  digits is only itself; a sender that is a name, and service codes, are nobody's. When a shortened
  form fits two contacts, the number is shown instead of a name.
- **Calls** go through `fw89_dial()`, the dialler's own: the same reasons for a refused call, and a
  code such as `*100#` is sent as USSD, with the answer over Contacts.
- A number that comes from the dialler or a message while a contact is edited waits, and *New contact
  or Add to a contact* opens when the editor closes.
- Without Messages in the image (the SGOLD RAM image) there is no *Call* and no *Send message*.
- Contacts on the SIM card are not read.

In contact details **Options → Choose photo** lists folders and pictures, decodes the one chosen in the
background and stores a small RGB565 thumbnail in phone memory. The first detail row and the call screen
use the thumbnail. Remove photo deletes it. The association uses the name and first number.
The thumbnail stays local and is not part of a vCard export.

### Pauses and tones

A number may go on with a pause and tones: `5550100p12pp3#` calls `5550100`, and once the call is answered it
waits 3 s, sends `12`, waits 6 s and sends `3#`. A held 0 after the first digit types the `p`, as the stock's `+`
does. On hold the tones wait; when the call ends the rest is dropped.

- Contacts, the call lists, the speed dial and shortcuts keep the whole number, at most 32 characters. Everything
  else goes by the number alone: the call and its screen, fixed dialling, whose number it is, and the
  recipient of a message.
- From a vCard `p`, `,`, `w`, a `+` inside the number, RFC 3966's `;ext=` and a `;` before a digit (Android's and
  Apple's "wait", kept as `w`) are read as pauses. A wait doesn't ask before it goes on. A number whose tones don't fit is imported without them, and
  the import's result counts it as cut.

### USB drive

`apps/usb` comes to the front by itself when a PC starts using the phone as a drive, and again when
a save of files takes longer than 1 s; a shorter one is only the toast *USB: files saved*. *Hide* (or END) leaves it,
the switcher has it with its state under the name, and `#` there doesn't close it while it works. When it
closes, what was in front before is there again: the app, its screen or the menu. Goldens `usb-*`
(`test/ui/usb.walk`).

- **ADB** and **Disk sharing** stay available while *Preparing files* shows the count and progress
  below them. Turning off **Disk sharing** stops the scan and keeps the ADB setting.
  Both switches keep their values across reconnects and restarts. Ejecting disks on the PC
  pauses sharing for the current connection only.
- When connected, **Sync now** and the transfer statistics replace the progress row.
- *Waiting for the PC to finish writing*: after either, until the PC has not written for 1.5 s.
- *Saving files*, with progress: after a switch change, Sync now, an eject on the PC and pulling the
  cable alike. The phone and its files can be used meanwhile.
- *Connecting again* after Sync now: the PC sees the files as they are now.
- With sharing off, the two switches remain available in the switcher until unplugged.
  With ADB also off the cable supplies power only.

It closes by itself when the cable is out and all is saved. A save that lost something is an error
dialog with the files' names, as many as fit in two or three lines, and a file changed on both sides is one titled *Two versions* (`ui_notice_show()`). Switching off
or restarting waits for the save, up to three minutes.

### Receiving files

Files that a Bluetooth device sends ([bluetooth.md](../bluetooth.md#receive-files)) and that follow
each other within 1.5 s are one batch, with one progress and one notice (`ui/appmgr/bt_receive.c`).
Goldens `bt-receive-*` (`test/ui/bt-receive.walk`).

- **The progress** is the app `apps/btreceive`: the file's name, percent, received and total size
  (only the received one if the sender didn't tell the length), and how many files came before it. It
  comes to the front after 1 s, or after 3 s if the file was more than half there by then; a small file
  never shows it.
- *Hide* (left softkey, or END) leaves it and the files go on. The switcher has it with percent and name, and `#`
  there doesn't close it. It doesn't come up again by itself in the batch.
- *Cancel* (right softkey) refuses the file and what the sender has after it, without a notice.
- It starts hidden, only in the switcher, while the keypad is locked, in a call, under a system prompt
  such as the PIN, over a dialog, sheet or text being typed, and over a program that has the whole
  screen (games, video, pictures, camera). A toast says *Receiving …* then, but not over a call, a
  prompt or such a program.
- **File received** or **Files received** (`ui_notice_keep()`) names the file, or says how many are in the
  Bluetooth folder, until *Open* or OK. It has the message sound and vibration of the profile. *Open*
  opens one file with the app for its type; a program or a type that nothing opens is shown in Files,
  as is the last one of several. More files before it was read add to it. It isn't kept over a restart.
- **Error**, the same way: *… didn't arrive*, or how many didn't, and why: the connection was lost, the
  sender cancelled, not enough space, or it couldn't be saved.

### Screenshots

Open the task switcher and press * to save the screen you left. The shortcut
also works with no running apps. It always captures the screen from before
opening the switcher, regardless of the highlighted card. Back discards the
temporary copy. System prompts and the keypad lock block the shortcut.

The worker saves a full-resolution lossless PNG in the folder chosen in Settings → Storage →
Screenshots (`fw89_screenshot_folder`), by default `/card/Screenshots` when
a card is mounted, otherwise `/data/Screenshots`. A chosen folder that is missing: the default,
and the toast says so (*Folder missing: saved to Screenshots*). The name includes the
local date, minute and a sequence number. The file appears after the write
finishes. The encoder compresses one row at a time. File size depends on the screen content.

### Gallery

Other → Gallery is a preinstalled, removable package. It searches Pictures, DCIM, Images and
Screenshots on the phone and mounted card, including two levels of subfolders, and the screenshot
folder chosen in Settings, and the Camera's Save location. The newest 512 pictures appear first,
nine per page. A + after the total indicates a partial list. Options shows All, only the Photos
(Pictures, DCIM and the Camera's folder) or only the Screenshots (Screenshots and the chosen
screenshot folder). Send by Bluetooth (on phones with it), Show in Files and Delete, after a
question, are for the picture in focus; so they are in the viewer and in Video, which go on to the
next file after a deletion.

Each time it comes to the front, Gallery looks through the folders again in the background. If the
names in them are still the same, no file is read (a folder on a FAT drive keeps its time when a
file is added). Otherwise the album is read anew and replaces the shown one at once, with the focus
on the same picture. Refresh reads it anew in any case.

The thumbnails fill the width of the screen. Use the arrow keys to browse and centre to open the selection in Pictures, which goes through the
album in the same order; opened from Files, it goes through the folder by name. Back returns to the
same position. Removing Pictures leaves the thumbnail
grid available. A diagonal mark indicates an unreadable image. Scanning
and decoding run on a worker below the UI priority. The index and current
page live in memory only.

### Screen recorder

Other → Screen recorder is a removable app. Start recording returns to the previous screen. The
default delay is three seconds. In Running apps, release `0` to start immediately or stop and save.
A toast says so at the start, and while the screen is recorded, the line above the softkeys in
Running apps says only *Stop recording*, after a boxed `0`. Hold `0` to pause or resume. Back and
END keep a recording running. Closing the recorder saves it. The recording screen shows duration,
file size and free space.

Recordings lists clips from both drives with the newest first. A clip saved while the list is
open appears in it, and the focus stays on its clip. Centre opens Video. Options →
Show in Files selects the clip in File Explorer for sending, renaming, details and deletion.
The folder is `Videos/Screen recordings`. Automatic storage chooses the card when mounted,
otherwise the phone. A chosen drive never silently redirects a recording to another drive.

A missing card, no room and a battery at 10 % or less are named before the countdown. A camera that
films and a microphone in use only show when the recording begins.

The defaults are MP4, normal quality, original size, sound off, key display off and a red line. AVI,
half size, microphone, internal sound and mixed sound are available. The encoder drops work when
busy and skips duplicate frames for up to a second. Smaller pictures are padded to the next 16-pixel
boundary. Key display adds pressed keys to the clip only. The line, 16 × 3 px in the middle of the
upper edge, where hardly a screen has text (yellow and with a gap while paused), or the timer is
drawn on the panel after the clean screen copy. A direct hardware surface can cover the indicator.
Hardware-converted video and camera layers can leave the last recorded image on screen until RGB
drawing resumes.

The switcher is omitted, and so is the time in it. Keypad lock, the system SIM PIN prompt, the
dialler and native secret editors suspend capture. Applications that draw their own fields must be
treated as visible. A call, shutdown, low battery, removal of the recording drive or less than 1 MiB
free ends recording. A removed card can lose the unfinished fragment.

Internal sound follows audiod's decoded PCM path. DSP-only tones and synthesizers bypass
that path. In mixed mode the microphone owns the DSP and clocks the media mix. Decoded
media goes into the file with the microphone while the speaker is silent. A MIDI file, which the
DSP plays, can't be started then (the message of a call or recording) and stops when the recording begins.
`test/emu/screenrec_test.py` exercises the switcher, saved clip and player.

### Voice recorder

Other → Voice recorder (`apps/recorder/`) is a preinstalled, removable package. It records the
microphone to `Recordings` on the memory card, or on the phone without a card. A file is named after
the clock, `2026-12-07 14.41.wav`, with ` (2)` for the next one of the same minute.

| Screen | Keys |
|---|---|
| `recordings`: New recording with the time there is room for, then the recordings of both drives, last name first, with length and date. A new or renamed recording gets the focus, wherever its name puts it | Centre: records, or plays in Music. Left softkey: Play, Rename, Delete, Sound quality |
| `recording`: the time, the state, the time left | Centre: pause and resume. Left softkey: stop and save. Right softkey and a held END ask whether to stop |

- **In the background.** A short END leaves it recording. The switcher then shows the app as
  "Recording" or "Paused". Closing the app there saves the file.
- **While it records nothing else plays,** key clicks included. A pause gives the microphone back.
- **It ends by itself,** keeps the file and says why: on a call, as soon as it rings or is dialled;
  when the drive is full, less 512 KB on the phone and 64 KB on the card; when the card is pulled or
  the USB drive takes it; when the microphone stops giving sound. Nothing recorded at all is said too,
  and leaves no file. Switching the phone off, or an empty battery, saves it.
- **Sound quality** (in Options, also of New recording) is kept. *Best*, the default: 16-bit PCM WAV,
  16 kHz mono, 32 KB a second (115 MB an hour), exactly what the microphone gave. *Small files*: IMA
  ADPCM WAV at the same 16 kHz, 8 KB a second (29 MB an hour). Both play on any computer.
  Blocks the microphone lost become silence, so the length stays true.
- **A cut file plays.** The header gives no size until the end, which players take as "to the end of
  the file", and the file is synced after 1 s and then
  every 3 s, so a pulled card or a power cut loses about the last 3 s. The message about a pulled
  card says when nothing was kept. The sizes are written at the end on the card only: a
  file on `/data` is never rewritten in place.
- **Music's library** finds the recordings on the card at its next scan, like any other WAV file.

There is no recording of calls. `test/emu/recorder_test.py` tests it.

### Disk usage

Other → Disk usage (`apps/disk_usage/`) is a preinstalled, removable package that shows what fills
the phone, where mounted Cache and Config, and the card.

| Screen | Keys |
|---|---|
| `drives`: used and total size of each | Centre reads the drive; the right softkey cancels |
| `folder`: folders and files, largest first, each with its size, its share of the folder and a bar | Centre opens a folder. Left softkey: Read again, Show in Files, Delete |

- **Sizes** are the files' lengths, as in Files. The space a drive reports as used is larger: each
  file's last block is only partly filled.
- **Memory.** The tree takes at most 256 KB. Files under 4 KB are one row, "12 small files". When the
  tree is full, that limit doubles until it fits, for folders too; the sizes stay exact.
- **"Incomplete"** is a last row that says that a folder in there could not be read.
- **Time.** Each file costs a `stat()`, which searches its folder again on FAT, so a card with
  thousands of files in one folder takes long. The reading runs below the UI, playback and the
  library scan.
- **Show in Files** opens the folder in Files with the entry focused; Files copies and moves.
  Back returns here. If that entry is gone, the totals drop by its size; other changes show after Read
  again.
- **Delete** asks first, with the entry's name, number of files and size, and deletes as Files does,
  with progress and Cancel. The totals drop by its size. When a folder is only partly deleted, by
  Cancel or an error, the drive is read again. A row of small files has no Delete; Show in Files
  opens their folder.
- **The card** pulled or taken by the USB drive ends the reading and goes back to the drives.

`test/host/apps/test_disk_tree.c` and `test/emu/disk_usage_test.py` test it.

### Organizer apps

Open **Menu → Other**. Installed firmware includes eleven independently removable
packages. The SIM menu stays separate.

| Package | Controls |
|---|---|
| Calculator (`calculator`) | Enter numbers with the keypad, `*` for decimal and `#` for sign. Select an operation with the arrows and Centre. Options switches to the extended keypad, manages memory, copies the current value or opens it in Notes; *Edit result* puts the number typed there back into the calculation. The right softkey deletes, and goes back once nothing is left to delete. |
| Calendar (`calendar`) | Left/Right moves a day, Up/Down a week and `*`/`#` a month. Centre lists the selected day's events. Options opens a week, jumps to a date or adds an event. The number below the grid counts events on the selected date. Today is green, with a dot when it has any, and *Today* stands below the grid while it is selected. The list says of a repeating event how often it comes. |
| Notes (`notes`) | New, or Centre on the empty list, opens a multiline note. Centre on an existing note offers Edit and Delete. The first line supplies its list title. Options searches titles and bodies or sorts by title or newest first. Centre also offers Pin note to choose the first line for the idle widget, and says where to choose that widget if it isn't on the idle screen; the pinned note has a star and *Unpin note*. After a search *Clear* shows all notes again. |
| Converter (`converter`) | Choose a category, source, target and amount. Swap reverses the conversion. Centre on the result copies the number. |
| Date calc (`date_calc`) | Choose the difference between two dates or a date plus a signed day offset. Centre on the result copies it. |
| Stopwatch (`stopwatch`) | Centre starts or pauses. Options records a lap while it runs, lists up to 40 laps or resets. Until the reset *Back* leaves it running, or paused with its time and laps. |
| Countdown (`countdown`) | Set HHMMSS in Options, then Centre starts or pauses. Its end rings as an alarm does, with the alarm's tone, level and vibration whatever the profile, until *Stop* or *Snooze*; unanswered for a minute it is told as a missed alarm. The timer keeps running when the app closes. Restarting the phone clears it. |
| Alarm (`alarm`) | Centre switches an alarm on or off, Options changes or deletes it. [Alarm](#alarm) |
| World time (`world_time`) | Cities selects the displayed clocks. Keep at least one. The package includes time zone transitions for 22 cities from 1970 through 2100. |

Notes holds 128 UTF-8 files of up to 1023 bytes each, in the phone's memory with a card in or out. Notes
in its folder on the card, where SDK 1.1 kept them, come to the phone when it opens: under their own
number or the next free one, and the pin with its note. Those without room stay on the card. Calendar
holds 64 events with titles up to 96 UTF-8 bytes, which the title's editor counts. Type dates as DDMMYYYY
or YYYYMMDD and times as HHMM or HMM (930 is 09:30). Events may be all-day, timed or recurring. Editing or deleting a repeating
event changes the whole series. *Back* asks before it drops changes to an event. Each event has a
reminder ([Reminders](#reminders)); a new one's comes 15 minutes before it. A day also shows the
birthdays of Contacts, first; Centre opens the contact.
There are no locked notes. Calendar and the date calculator cover 1900 through 2200. The
calendar holds 64 events. When it is full, a new one offers to delete those that are over (events that repeat
stay), and nothing is deleted without that answer. A damaged calendar
file opens with the events that can be read; the old file stays beside it as
`calendar/events-v2.damaged1` (to `9`), and a dialog says so. If there is no room for the good events,
Calendar says that instead of opening, and its file and the reminders stay as they are. The file of an
FW89 without reminders, `calendar/events-v1`, is read once and stays; its events get the reminder of a
new one, from the first time Calendar opens.

In Notes, event titles and message bodies, press **Send** to open editing tools.
A held `*` opens them too. Choose Select text and move with the arrows, or choose Select all. Copy and Cut
use the selection, or the whole field if there is no selection; in an empty one they say *Nothing to copy*
and the clipboard keeps what it had. Clear deletes a
selection. Paste replaces it if the new text fits, and so does what is typed or chosen from the symbols.
Up and Down move between
display lines. The same menu inserts a new line and has the input language.
The clipboard is shared in memory and clears on reboot. Filenames keep the ordinary editor, and
phone numbers have only Paste.

### Terminal

[Terminal](../../apps/terminal/README.md) opens a local shell in `/data`. Output starts at the top
of the screen, with the prompt directly below it. Only the softkey bar stays visible. The
multi-tap choices appear while a letter is pending. The command line starts in lowercase Latin
so command names work in either UI language. Centre runs it. The
left softkey recalls history, the right erases or backs out, and Up and Down scroll the output.
Hold * to complete a word or tap it for symbols. Hold # to switch alphabets. The line, history
and output stay with the screen while another app is in front.

### Player

| Id | Screen | Keys |
|---|---|---|
| `now-playing` | Cover (56/128 px; a placeholder note when there is no art), queue position, format and bitrate, shuffle and repeat icons (accent when on), EQ preset; title (scrolls), artist, album; progress bar, elapsed and total time. A file that has no tags shows its name. The place in a folder that Files plays is blank until the folder is read. Opened from Files, it shows at once and fills in what comes later ("Opening a song", below) | Centre: play/pause. Left/Right: previous (restart after 3 s) / next, at the release; held, they rewind / fast-forward: the time and bar move while held (2 s per repeat, 5 s after 3 s held, 10 s after 6 s; forward stops 1 s short of the end) and one seek happens at the release. Up/Down: volume. Left softkey: options. `*`: Library. `#`: Queue |
| `now-playing-volume` | Volume overlay (15 steps), and a song without cover art | – |
| `player-options` | Options sheet: Library (`*`), Queue (`#`), Shuffle (On/Off), Repeat (Off/All/One), Equalizer, Go to album, then what every song's menu ends with: Song info, Set as ringtone, Send via Bluetooth (on phones that have it), Delete. Shuffle and Repeat change in place | Up/Down, centre or left softkey chooses, 1–9, `*` and `#` |
| `equalizer` | Radio list Flat, Bass, Treble, Vocal, Rock, Pop, Jazz, Classical | Moving previews; centre keeps; leaving it any other way (Back, `*`, `#`, END, the music key, the switcher) restores |
| `song-info` | Label/value rows: title, artist, album, year, genre, track, length, format, tag type, cover source, file path, size, as they were when it was opened | Up/Down scroll; long values scroll sideways |
| `library` | All songs, Artists, Albums, Genres, Folders, Playlists, Queue, each with a count | centre or 1–7 |
| `artists`, `albums`, `album`, `genres`, `folders`, `playlists`, `all-songs` | Lists: artists with album and song counts; albums with artist and year; album tracks with numbers and lengths; genres with counts; folders with paths; playlists; all songs with artist and length. When the library changes, an open list stays with its artist, album, genre, folder or playlist; it is empty while the library doesn't have it | Centre plays from the focused song (the list becomes the queue). Left/Right: a page up / down, five pages at a time once held for 3 s. Left softkey on songs: Play, Play next, Add to queue, Song info, Set as ringtone, Send via Bluetooth, Delete. On artists, albums, genres, folders and playlists: Play, Shuffle, Play next, Add to queue, for all of their songs; no Delete |
| `queue` | Numbered queue, the current song marked with a play icon in the accent colour. The line under the title is that song's progress bar (3 px, 2 px on the smaller screens) | Centre plays the song. Left/Right: pages, as in the lists. Left softkey: Play, Remove from queue, Clear queue (asks first), Song info; deleting the file isn't there, so that nobody takes it for Remove |
| `library-empty` | Empty state: "No music yet. Copy songs to the Music folder on the phone or the memory card". During the first scan "Looking for music…" and how many songs it has found, each second | – |

#### Getting around in Music

- **The library stays where it was left.** Now playing and the queue lie on top of its lists: `*` shows
  Now playing over the list, and the same list, at the same row, again.
- **`*` switches between Now playing and the library, `#` between Now playing and the queue.** From a
  list `#` opens the queue, from the queue `*` shows the list. The queue opens at the current song.
  With nothing queued `*` stays in the library, and `#` in the queue goes back to it.
- **Back goes up one screen:** from Now playing to the list below it, from there to the library, and
  out of Music.
- **Go to album** opens it right on the library's first screen.
- **Play next and Add to queue** with nothing queued play the song or group.
- **Delete** asks as Files does ("Delete file?" with the name and size). The song leaves the queue at
  once, and the next one plays if it was playing; its lists follow after the scan.
- **Set as ringtone** is for calls. **Send via Bluetooth** goes on in Files' list of devices, and
  *Edit tags* in its questions; Music is back in front once the song is sent or saved, or with Back.
- **A song that can't be played** is named in a message, as the next one may be on the screen by then.

#### The player of a phone that plays here

While a phone or computer uses FW89 as its [Bluetooth speaker](../bluetooth.md#the-senders-player), Music is its
player: `sender` is the first screen, also in an open Music, and the library comes back when the link ends.

| Id | Screen | Keys |
|---|---|---|
| `sender` | As `now-playing`, without a cover, shuffle and repeat: the place in its list, playing or paused, the EQ preset; a Bluetooth icon with the device's name, always; title (scrolls; without one *Playing* or *Paused*), artist, album or else the genre; progress and times if the device tells them | As `now-playing`: Centre, Left/Right, held to seek, Up/Down. Left softkey: Equalizer, This phone's music. Every phone has these keys |

- **`*` and `#` do nothing** on `sender` and its equalizer.
- **This phone's music** opens the library, with Now playing on top when something is queued. Back leads to
  `sender`.
- **A song of the phone that plays**, such as a file opened in Files, has its Now playing over `sender` and pauses
  the device. When the device plays again, `sender` is alone in front again.
- **The idle screen's widget** has the title, the artist and the device's name in three lines. Without an artist
  the name is the second line, without a title the first, over *Playing* or *Paused*.

#### Opening a song

Now playing shows right after the key, with what the UI knows. Its tags, cover, queue place and
state follow as mediad's and audiod's events arrive.
- **Music takes the state from the UI's cache:** `fw89_media_now_cached` and
  `fw89_audio_state_cached`, as the last events left them. It never waits for mediad or audiod
  to build a screen, since mediad may be opening a track; the library's Queue row takes its count
  from there too.
- **mediad answers before it opens the file:** its answer to `fw89_media_play_file` has the new
  song, so Music shows its name at once (its tags too if the library has it), with a blank queue place.
  mediad then reads the file's tags and the folder ([../mediad.md](../mediad.md#a-folder-as-the-queue)): the texts and "2 of 300"
  change in place, and a cover that the library doesn't have comes with one rebuild.
- **One thumbnail:** the thumbnail of the app left behind is rendered once, as its screen is
  replaced. Music's library is still built under Now playing (about 60 ms): apps rely on
  `fw89_screen_push` building the screen at once (Pictures sizes its view there), so
  `fw89_app_start` can't skip it.
- **The new screen is drawn before the services run:** once a key has brought a new screen to
  the front, the port renders it at once (`ui_core_new_front`, `lv_refr_now`). Otherwise
  audiod's open, above the UI's priority, holds the frame back by about 100 ms.
- **mediad answers first and preloads 500 ms later** ([../mediad.md](../mediad.md), "Opening a
  track").
- **Files lists a folder from the directory alone:** it reads names and kinds with `d_type`,
  and sizes only for the rows shown. A `stat()` per entry searches the FAT directory from its
  start each time (11 s for 300 files).

From the key to Now playing on the panel, in the emulator at host speed (hardware is slower), with
an MMC card holding MP3s with ID3 tags and 500 px covers, 200 in one folder of the library's and 100 in
one it doesn't have (`test/emu/player_test.py --only open`, which bounds it at 500 ms and wants the
song on the panel before audiod reports it playing). Whether the library has the song makes no
difference:

| Board | Now playing on the panel | Song playing |
|---|---|---|
| S75 | 129–133 ms | 225–252 ms |
| EL71 | 141–144 ms | 259–287 ms |

### File manager

| Id | Screen | Keys |
|---|---|---|
| `files` | The [drives](#drives): Phone and Memory card with free space and a usage bar; "Not inserted" when the card is out, "Can't be read" for one without a file system FW89 knows, "Shared with PC" while a PC has it. Centre on it then says what to do. While the phone's own FFS is mounted (installed over the stock layout, or a RAM boot) also Cache (`/cache`) and Config (`/config`, gear icon), the same way; a volume mounted read-only says "Read-only" in place of its free space and offers no Move, Delete, Rename, Create ZIP or New folder. Apps (`/app`, read-only) shows how much of the apps area is used, with the same bar ("Read-only" without an area, as in a RAM boot, and while an install runs), and opens the list of the installed packages: each is one entry with its friendly name, icon, version and total size, whatever it is made of (its folder is `/app/packages`; centre opens the app or program, or the Info of a package of libraries; Copy takes the package to the phone or the card as a `.pkg89` that installs again, on this phone or another; Uninstall in the options). `/app`'s other folders, `bin`, `lib` and `share`, have the parts one by one for the terminal, the SDK and OBEX. Centre on an `.upd89` file asks whether to install that firmware update, with its name, version, size and description ([updates.md](../updates.md)). The copy-to picker keeps to Phone and Memory card | Centre opens |
| `folder` | Folders first (accent folder icon, item count), then files (type icon: Play for videos; size), sorted by name with numbers in order. Shows Latin, Cyrillic and CJK names | Centre: open folder; play audio (the folder's sound files become the queue, tones and MIDI too, whether the library has them or not; Now playing opens in Music and Back returns here); run a `.jar` in Java (Back returns here); play a video in Video, by its extension or its first bytes (Back returns here); show a picture in Pictures, by its extension or its first bytes (Back returns here); open PDFs in [PDF Viewer](#documents) and archives in [Archive Manager](#documents); other files open in the [Viewer](#viewer), as text or as hex rows (Back returns here). Left softkey: options. `0`: marks the entry and advances ([below](#selecting-several-entries)). Back: up one level |
| `file-options` | Play/Open, Install (a package, or a Java program: [below](#installing-java-programs)), Open as text and Open as hex (files only, known types too: the [Viewer](#viewer)), Copy, Move, Delete, Rename, Info, New folder (only New folder in an empty folder), Send via Bluetooth (files), Select and Select all ([below](#selecting-several-entries)) | as options sheets |
| `copy-to` | Destination picker (a paste that is refused or cancelled returns to its folder instead): path line, "Up one level", sub-folders only; at the top level the two drives | Centre/Right: open folder. Left: up. Left softkey: Copy here / Move here, which asks when the name is taken there ([below](#copying-onto-something-that-is-there)). Right softkey: Cancel |
| `progress` | Progress dialog: file being copied, bar, "2 of 3", percent, bytes done/total | Right softkey: Cancel. Ends with a toast ("3 files copied", and "1 file skipped"), or a dialog when anything of it wasn't done, over the other app when Files isn't in front. While a copy, move, deletion or extraction uses the card, a PC gets the card read-only. A move to the other drive deletes only what it copied: files that came to the folder or changed during the copy stay in it, and a dialog says so. *Switch off* and *Restart* ask first while it runs (`power-menu`) |
| `delete` | Delete confirmation: name, size (and file count for folders), "This can't be undone."; before it, that the file is write-protected or the folder holds such files | Left softkey: Delete. Right softkey: Cancel |
| `rename`, `rename-latin`, `rename-empty`, `new-folder` | Multi-tap editor, see below (`rename-empty`: the field erased, so the right softkey reads Back) | see below |
| `symbols` | Symbol table over the editor, laid out as the stock's (nine columns, on the S75, S68 and C81 eight) | Joystick, centre/left softkey inserts, Back or `*` closes. In a prose editor, with an emoji library installed (SDK `emoji.h`), `#` turns to a page of emoji |
| `file-info` | Name, the package's friendly name for an `.elf`, a `.pkg89` or a folder of `/app/share`, type, size (with bytes), length for audio, file count for folders, modified, location; each with its value on a second line | scroll |
| `folder-empty`, `no-card` | Empty states: "Folder is empty / Options → New folder"; "No name matches" and the filter when it hides everything; "No memory card / Insert a card to see its files", "Can't read the card / Format it in Settings > Storage", or "Shared with PC / Turn off Disk sharing to see its files" | – |
| `toast` | Toast above the softkey bar; errors are dialogs ([Conventions](#conventions)) | – |

#### Folder shortcuts and views

Options includes File View, Extra, Sort and filter, Clipboard, New file and Settings.
A small frame shows the assigned key. An underline means hold the key.
In Settings and Sort and filter, use Centre to change as many rows as needed.
Save applies them together. Cancel discards the changes, including any shortcut edits.
Sort by and Direction are separate selectors. Holding 4 opens the name filter in this form.
Settings → Shortcuts shows the current press and hold assignments for the twelve keypad keys.
Select a key, choose Press or Hold and then the command or Unassigned. Reset restores these defaults.
System shortcuts take priority.

| Key | Press | Hold |
|---|---|---|
| 0 | Mark or unmark and advance | File View |
| 1 | Switch panel | Extra |
| 2 | Info | Drive info |
| 3 | Page up | First entry |
| 4 | Rename | Filter |
| 5 | Queue for copy | Copy to the other panel |
| 6 | Queue for move | Move to the other panel |
| 7 | New folder | New file |
| 8 | Ask to delete | Unassigned |
| 9 | Page down | Drive root |
| * | Invert marks | Shortcuts |
| # | Favorites | Add focused item to Favorites |
| Send | Paste here when the system delivers the key | — |

Each of the two panels keeps its own folder, focus, marks, view, sort order and filename mask.
Use Left and Right to change drives in a list. In Gallery the four directions move between
cells. The title highlights the current drive. The numbered icons disappear when you scroll down.
Extra includes Invert marks, Create ZIP and both drive commands in all views.
Use Extra to copy the full path,
refresh the folder or save the current folder as a favorite. In Settings, turn on Open last folders to remember
each panel’s folder when you exit Files. Leave it off to start at the drive list.
Favorites, views, filters and those folders are saved when Files leaves the front, also when the
phone switches off with it in front.
Cache always appears when the phone has a mounted cache drive. Switching drives recalls
the last visited folder and focus in each panel during the session. Marks and queued transfers last only for the session. Settings can keep the
display lit during transfers.

New panels default to One line. A saved File View takes precedence.
Extended shows sizes and folder counts. Info uses a single row per property.
Gallery shows nine cells with a caption for the focused entry. Image and silent video previews
load in the background. A file icon stays in place if decoding fails. Sort by name, extension,
size or modification time. Folders stay first. A filter matches filenames using * for any
sequence and ? for one character, and takes capitals and small letters for the same. Folders
remain accessible.

Use Clipboard to review a mixed queue, change an operation, locate the source or remove a
queued item. Paste asks for confirmation in the destination folder and takes each file as it is
then, changed since or not. One that is gone is named and the others go on. Completed items leave
the queue. Files copied into their own folder get a new name. An entry that is queued already isn't
queued again, and a paste that has nothing to do says why: a folder can't go into itself, a move is
there already, or the name is taken. Copy and Move in the main Options sheet still open the destination picker.
New file suggests .txt, wants a name before it, and offers to open the result in the Viewer's editor.
A taken name stays in the prompt. An editor belongs to the folder and entry it was opened for: when one of
them is gone by the time it is confirmed, or the card is, the phone says so and changes nothing.
Attributes shows whether a file has each supported bit, On or Off, and centre switches it. For a folder,
with its contents if wanted, and for several entries it offers Keep, Set and Clear; a single folder shows
what it has in place of Keep. On FAT these are read-only, hidden, system and archive.
Other writable volumes offer read-only on regular files.

Open a ZIP to browse its folders. Centre enters a folder or extracts a file. Back goes up.
Use 0 and * to select members, including implicit folders. Options also offers preview,
details, sorting and extraction of the whole archive, and of what is marked.
The extraction picker starts in the other panel's folder when it points to an eligible
phone or card folder. Confirm the destination or navigate elsewhere before unpacking.
Create ZIP accepts a name and compression level from 0 to 9. Use the clipboard to combine
entries from different directories.

For MP3 files, Edit tags is available from Options and Music's track information.
Choose the tag generation and a field. Existing ID3v2.2, v2.3 and v2.4 tags keep their version.
New v2 tags default to v2.4. ID3v1 and v1.1 text edits accept ASCII within the byte limit.
Saving one generation preserves the other. With both generations present, a v2 change
that fits v1 can also be saved to both tags. If the song is playing, a question comes first: it is paused, or
nothing is edited. The player closes the file before it changes. Play then goes on from the same time.
The new file replaces the song as a whole, so a power cut leaves the old one or the new one. A song that
is there only as `NAME.mp3.bak`, with its `NAME.mp3.new` beside it, was cut in an older firmware's save.
It gets its name back when Files lists the folder. So does a file of an app's that is there only as
`NAME.~fw`, a replacement (`fw89_file_replace`) that a power cut interrupted, except on a read-only drive.
When a folder can't be read to its end, the entries read stay listed and a dialog says what went wrong.
Music also plays iMelody (.imy). Picture Viewer displays Siemens BMX strips of four stacked
BMP frames.

<a id="drives"></a>

The icons use stable numbers. Phone is 0, Cache 1, Config 2, Apps 3 and Memory card 4.
In the drive list its number opens a drive, as Centre does.

**The order of the drives** is the same wherever they are listed: Phone, Cache, Config, Apps, Memory
card, without those that the phone doesn't have or the list has no use for. A further drive goes before
Apps. It is `enum fw89_drive` in `fw89/fs.h` for Files, Disk usage and the pickers, and `enum
platform_drive` in `platform/paths.h` for the disks a PC sees over USB and the OBEX folders; a host test
compares the two.

<a id="predictive-text-t9"></a>

#### Selecting several entries

*Select* in the options marks the entry in focus, *Select all* every entry of the folder, and `0` marks
or unmarks the one in focus and advances. On the last item the cursor stays there. While entries are being
marked, Centre marks and unmarks, folders too; a check mark takes the place of a marked entry's icon,
and the title says how many there are, with their size when it is known: no folder among them, and
the sizes of rows not shown yet read within 60 ms. *Done* (right softkey) ends it and stays in the folder.

| Options for the marked entries | Offered |
|---|---|
| Install | when all are `.jar` files, or their `.jad` files with them, outside the Java folders ([below](#installing-java-programs)) |
| Copy, Info | always |
| Move, Delete, Extra → Create ZIP | on a drive that can be written |
| Send via Bluetooth | without a folder among them |
| Select all, Select none | |

- One entry or a thousand is one operation (`fop_start_list`): one progress with the totals of all,
  one *Cancel*, one result. Entries are finished one after the other; a move deletes an entry's
  original before the next begins.
- Space, names the destination doesn't take, a folder going into itself and two entries that get
  the same name there are found out before anything is written. What only moves within its drive needs
  no space.
- When a name is taken there, the sheet of a [single copy](#copying-onto-something-that-is-there) asks
  while the operation runs, with *Skip* added; for a folder it is *Write into*, *Replace*, *Skip* and
  *Keep both*. An answer for all holds for every further entry and for the files inside the folders;
  folders and files are answered for separately.
- An entry that fails doesn't stop the others, unless they would fail too: the drive is full or
  gone. A dialog then says how many of how many are done and what went wrong with the first of the others.
  What isn't done stays marked; what is done isn't, and without a mark left the selection ends.
- *Delete* asks once, with the number of entries, their files and size, and whether some are
  write-protected. It deletes the entries it asked about, whatever the folder lists by then.
- *Create ZIP* asks for a filename and compression level. Over Bluetooth the files go one after the
  other to one recipient ([bluetooth.md](../bluetooth.md)); the first that isn't taken ends it.
- Marks stay when the folder is read again (a PC or another program changed it); entries that are gone
  lose theirs. Without the card they are lost.

Goldens `files-select-*` (`test/ui/files-select.walk`, host, on the two drives of `disk_model.c`);
`apps.test_fop` has the operations on lists, with every file system call failing in turn.

#### Installing Java programs

*Install* on a `.jar`, or on a `.jad` with its jar beside it, that isn't in a folder where Apps finds
Java programs (`apps/files/install.c`, [java-games.md](../java-games.md#installing-a-game)). Centre
goes on running it where it is.

- With a card in a sheet asks *Phone* or *Memory card*, unless the program is installed already: it is
  replaced where it is.
- The question has the program's name and version, its size and the free space there; for one that
  is installed its version and that the saved data stays, and that it will be closed when it runs. The
  left softkey says *Install* or *Replace*.
- *Installed* offers *Run*. A jar that Java can't run where it is asks the same question when it is
  opened, goes to the phone and runs then.
- Several marked ones have one question, one progress and one result, which says how many of how many
  are installed and what is wrong with the first of the others; those stay marked.

Goldens `files-install-*` (`test/ui/files-install.walk`, host); `apps.jarinst` has the files.

#### Copying onto something that is there

A copy or a move never overwrites without asking, and never says it is done when it isn't
(`apps/files/fop.c`, [fop.h](../../sdk/include/fw89/system/fop.h)). *Already there: Trips* is a sheet:

| Copied | There already | Choices |
|---|---|---|
| folder | folder | *Write into*, *Replace*, *Cancel* |
| file | file | *Replace*, *Keep both*, *Cancel* |
| file | folder, or the other way round | *Keep both*, *Cancel* |
| anything | the folder it is in, of the same name | *Keep both*, *Cancel* |

- *Write into* adds to the folder there; what only the old one has stays. For each file that is in both
  a sheet asks *Replace*, *Skip* or *Keep both*, and while more of them are to come also *Replace all*,
  *Skip all*, *Keep both for all*. Where one is a file and the other a folder, *Replace* isn't offered,
  and *Replace all* keeps both. *Back* stops the copy.
- *Keep both* gives the new one a number: "Trips (2)". A name too long for that is cut.
- *Replace* brings the new one whole under a free name beside the old one; then the two change places,
  and only then is the old one deleted. A failure before that leaves the old one as it was. When there
  is room only without the old one, a dialog says so before anything is deleted, and *Replace* there
  deletes it first.
- Into its own folder, a copy gets a number without a question and a move says "It is already here". A
  folder doesn't go into itself. Paths are compared as the drives do, without regard to case.
- A name with a character that FAT refuses is named before anything is copied to the card.
- **When it fails or is stopped,** a new copy is removed again. Written into a folder, the files that
  were brought whole stay, and a dialog says how many of how many, and where the originals are. A
  move to the other drive deletes originals only after everything is copied; one that can't delete
  them all says that everything is copied and the originals are still there.
- A cut of the power during a replace can leave both under their numbered names; nothing is lost.

Goldens `files-onto-*` (`test/ui/files-onto.walk`, host, on the two drives of `disk_model.c`);
`test_fop.c` fails every call of a merge and a replace in turn. `test/emu/files.walk` does both on the
phone's own file systems.

### Predictive text (T9)

Prediction is optional for message bodies and the other prose editors (Notes,
Calendar). In Settings → Language → Text input, turn on T9 prediction, or choose a `T9` mode with `#`
in the editor: both set the same switch, which later editors start with. Learning has a switch of its
own, on by default.

Flash builds include the English (`t9en.pkg89`) and Russian (`t9ru.pkg89`) dictionaries
by default. You can remove either package independently. The editor uses multi-tap
for that language until you reinstall its package. Your personal words and pairs
survive removal.

`assets/t9/build.py` generates version 3 dictionaries for core 0.104 and later. Four-digit
buckets keep their frequency order. A three-bit length of 7 introduces an extended length.
A value of 31 there selects a six-bit Russian suffix and another length field. Otherwise
Russian suffixes encode я in the five-bit slot for ъ. Words containing ъ in the suffix
use the wide form. The 15 commonest ending lists have four-bit codes, and all lists
refer to a shared pool of endings. The editor accepts v2 dictionaries independently
for each language, including while only one package has been updated.

The keys give the stock's results; [stock-t9.md](stock-t9.md) has every key (D139).
`ui/textinput/t9word.c` holds the word, without any drawing.

- *Header:* the pill shows `T9` before the case (`T9Abc`, `T9абв`).
- *Strip:* the candidate's number (`2/12`) and the next ones. An ellipsis marks a prefix and stays out
  of the text.
- *Softkeys:* the left one is *Next* while a word is open. The right one is *Clear*, or *Spell* on the
  blank after the last candidate. A spelled word also goes to My dictionary. Centre saves the text.
- At the end of the text, after a space or a new line and in an empty text, the strip offers a next word
  (`↓ 1/5 how →`): Down steps through them, Right takes one with a space and offers the next. Any other
  key does what it does without them. A mark typed straight after a taken word (`. , ! ? : ;` or `)`, with
  `0` or from the symbol table) stands in place of that space; a space that was typed stays. Right held
  takes nothing. In the middle of the text and while text is marked nothing is offered: Down and Right
  move the cursor there.
- What is offered follows the text alone (`t9w_before`), however it was written: typed with or without
  T9, pasted, or there when the editor opened. It goes by the word before the cursor, whatever its
  case, also with an apostrophe (*I'm*, *don't*): first the pairs learned, then the dictionary's
  (`assets/t9/next.txt`, `en.pairs`, `ru.pairs`: about 2,200 English and 2,400 Russian words, which make
  up 85 % and 72 % of the words in running text). After any other word, a digit or a sign come the
  commonest words of the input language; at the start of a sentence and after a comma, those most
  frequent there. `test/ui/next-word.walk` has every case.
- After `0` the word gets a full stop, an apostrophe or a hyphen: English offers the common endings
  (`'s 't 'm 'd 'll 're 've`), then a new word after a stop or a hyphen. The stock's own list may differ.
- The words and their order come from FW89's dictionaries, so the same keys can show another word first
  than the stock's.
- Learning remembers confirmed words (without a mark that ends them) and pairs of words with only
  spaces or new lines between them, on the phone alone and even if the message is never sent. They are
  saved when the editor leaves the display and when the phone switches off. The words of a contact's name
  are learned when it is saved with a new one, not at an import (`fw89_t9_learn_name`). Turning
  learning off keeps earlier entries. My dictionary lets you add and delete words, or delete all words
  and pairs. Reset settings keeps the dictionary.

**For a password** (`fw89_secret_push`) the multi-tap editor shows asterisks, except for
the letter still being picked. It starts with small Latin letters in every language, and neither T9
nor its learning sees the text.

### Multi-tap editor

Rename, new folder, a web address and the other one-line fields, and every prose editor
without T9. The keys give the stock's results ([stock-t9.md](stock-t9.md)).
- *Header:* the title and the input-mode pill: `Abc`, `abc`, `ABC`, `123` (Russian letters:
  `Абв`, `абв`, `АБВ`).
- *Field:* three lines (two on the square screens), accent border. The name has a blinking cursor;
  the letter being chosen is underlined on a tinted background. Renaming a file starts with the
  cursor before the extension, which can be changed like the rest of the name.
- *Below the field:* the alphabet (`EN`/`RU`) and a length counter out of 255 (FAT long names), red while
  the text is longer than its use allows. A key that finds no room gives the notice *Text too long*, in a
  phone number *Number too long*.
- *Candidate strip:* while a key is cycling, all its characters, with the current one
  highlighted: one row, or two even ones when they don't fit (key 0's fifteen on both screens).
  Otherwise a key legend in two columns: `#` with the mode that is on now, always the pill's text, `*`
  Symbols, `0` `.,!?`, `1` Space, and the holds with an underlined key: hold `#` *Modes*, hold `*`
  *Options*. In `123` the hints of `0` and `1` are left out, as the keys type their digits. A field where
  `#` changes nothing (numbers) has no hint for it. With T9 the legend stays below the candidates; the
  small screen leaves out `0` and `1` there. The 130 × 130 screen has room for four keys: among letters
  without a T9 word it leaves out the held ones, and while candidates or a key's letters show, the
  alphabet and the counter are hidden.
- *Softkeys:* Done, the check icon; while a field that opened empty is empty, *Cancel* and the X, with
  which both the left softkey and centre leave it (unless it may stay empty, as the name in the SIM's fixed
  dialling). On the right *Clear*, *Cancel* while the cursor is at the start of the text (it leaves without
  a change; not in a prose editor), or *Back* when the field is empty.
- *Keys:*
  - 2–9: letters. A press within 1 s cycles to the next one; a pause or another key commits.
  - 0: the punctuation `.,?!'"0+-()@/:_`. 1: space, newline (prose only), `1`. Hold a digit key: the
    digit itself.
  - `#`: abc → Abc → 123, with the T9 modes between them where there is T9. `Abc` is one capital, also in
    the middle of a sentence; `#` straight after a capital is `ABC`. Hold `#`: the list of modes.
  - A contact's name (`fw89_name_push`) starts every word with a capital, also after a hyphen or a full
    stop, as on the stock; the access point's name and user none; the other fields only a sentence.
  - A held key acts only if it was pressed in the editor: the key that closed a menu or a call does
    nothing more until its next press.
  - `*`: the symbol table. Hold `*`: Options, with *Input language*: *Automatic* (the interface's),
    English or Russian, for every editor until the phone restarts. In a one-line field that is the
    only option, in a phone number *Paste* is: it takes the digits of the copied text and a `+` before them.
  - Right softkey: erase the character before the cursor (a letter still cycling goes first); held, the
    word before it, and another every 1.2 s. With the field empty, it goes back without saving.
  - Left/Right: move the cursor (and commit); held, by words. Up/Down: a line in prose, else to the
    start or end. While text is being marked they move the same way with T9: no word opens again.
  - Left softkey or centre: save. END held: back without saving. END: the idle screen, the
    editor kept as it was.
- *Letters* (the stock EL71's cycles, from its tables; each key's digit is in its cycle, the
  accented letters after it):
  - English: 2 `abc2äàæåç`, 3 `def3éè`, 4 `ghi4ì`, 5 `jkl5`, 6 `mno6öøòñ`, 7 `pqrs7ß`, 8 `tuv8üù`,
    9 `wxyz9`.
  - Russian: 2 `абвг2abc`, 3 `деёжзє3def`, 4 `ийкл4ghiї`, 5 `мно5jkl`, 6 `прс6mno`, 7 `туфх7pqrs`,
    8 `цчшщъ8tuv`, 9 `ыьэюя9wxyz`: the stock's Cyrillic table, which carries the Latin letters
    after the digit (and the Ukrainian `є ї`).
  - *Stock facts* (EL71v45, Ghidra `es89/EL71`): each language has two tables of twelve
    `(length, pointer)` pairs in UTF-16, keys `0`–`9`, `*`, `#`, without terminators. The default
    (Latin) language: lower case at `0xa0c76990`, upper case at `0xa0c76930` (keys `0` and `1`
    are the same in both; `*` and `#` are empty). `FUN_a0af7e70` (`0xa0af7e70`) picks the entry
    for (language, case, key code), `FUN_a0af7f8c` (`0xa0af7f8c`) makes the editor's candidate
    string from it. Cyrillic is language 7: lower case at `0xa0c76c30`, upper case at `0xa0c76bd0`
    (`АБВГABC`, `ДЕЁЖЗЄDEF`, …). The stock's upper-case tables
    differ from its lower-case ones in what they list: the Latin ones other accents (`ABC2ÄÆÅ`,
    `DEF3É`, `MNO6ÖØÑ`, `TUV8Ü`), the Cyrillic one no digit; FW89 derives the upper case from the lower-case table instead (`mt_upper`), so
    every accented letter exists in both cases. The numeric mode is the stock's language `0x23`
    (case 0, `0xa0c772f0`): digits only, `*` = `.e`, `#` = `-`; FW89 keeps `*` for the symbol
    table there.
- *Symbols* (`*`): the stock's table of the screen's size, then a row with `№ « »`. What a field refuses
  is dimmed and keeps its place.
- *Phone numbers* (a message's recipient, a contact's number, speed dial; `fw89_number_push`): digits
  only, and a held `0` at the start is `+`, as in the dialler. Where a number may have tones (a contact, the
  speed dial, a shortcut) a held `0` further on is a [pause](#pauses-and-tones). `#` does nothing, the symbol table offers
  only `+ * #`, and the legend shows `*` *Symbols*, hold `*` *Options* and hold `0`: `+` while the field is
  empty, then *Pause*.
- *Sentence case:* a sentence starts with `Abc`; a password doesn't.
- *FAT names:* the 0 key leaves out, and the symbol table dims, the characters FAT forbids
  (`\ / : * ? " < > |`). Saving refuses an empty name and a name already in the folder,
  ignoring case.

### Letter keyboard

The SK65's letter keys type in every editor above, beside the number keys (`ui/textinput/qwerty.c`).
The layouts are the stock's ([hw/sgold-sk65.md](../hw/sgold-sk65.md) facts 11-13).
- *Letters* follow the editor's alphabet and its case. With T9 a letter ends the word being chosen.
- *Shift:* a tap is one capital (`Abc`), a second all capitals (`ABC`), a third none; where a sentence
  starts with a capital, the first tap takes that back. Held, the letters typed meanwhile are capitals.
- *Alt:* English or Russian, for every editor until the phone restarts, as *Input language*.
- *The symbol key:* the next key types its symbol, and the pill shows `@#&`; held, every key does.
- *Held letter:* in Russian `е` `ё`, `ш` `щ`, `х` and `ь` `ъ`, `ж` `э`; the symbol `!` `?`.
- *Backspace:* as Clear, but it never leaves the editor. *Enter:* a new line in prose, else it saves.
- *Keycaps:* Settings → Keyboard → *Letter keycaps* says whether the phone has the Russian ones, whose
  lowest row lies elsewhere: the phone can't tell. On the Latin ones Russian has `б` on the comma, `ю` on
  the dot and `ж` on `?`, and the symbol key gives the comma and the dot.

### Folder picker

`fw89_folder_pick` (`ui/sdk/folder_pick.c`) is the SDK's screen for choosing a folder,
for any app: Settings → Storage → Screenshots and the Camera's *Save location* use it. Files'
copy destination picker offers Phone and Memory card. Files can also browse Cache and Config
as sources.

| Id | Screen | Keys |
|---|---|---|
| `folder-pick` | The caller's title; the path line (*Choose a drive*, or the folder as *Phone/A/B*). Drives: an optional reset row (*Default*, with what it means below it), Phone with its free space, Memory card while one is in. A folder: *Up one level*, *New folder* (if the caller offers it), its sub-folders by name (hidden ones left out). It opens in the folder in use; one that is missing opens at what is left of it | Centre opens a drive or folder. Right opens a folder within a drive. Left goes up. Left softkey (in a folder): *Save here*, the folder that is open, whatever row is focused, or the caller's own label. Right softkey: Cancel. *New folder* opens the multi-tap editor (FAT names; the phone's name limit); the new folder opens, ready to be chosen. A card put in or taken out shows at once, and the picker leaves the folder of a card that went for the drives. A folder removed meanwhile: back to the nearest one left when the list is next made |

`fw89_file_pick` is the same screen for choosing a file: the files come after the
folders, with the icon of their kind, and Centre or Right on one chooses it. There is no *Select*,
*New folder* or reset row. `fw89_picture_pick` leaves out the files that aren't pictures.

`fw89_folder_display` gives a path as the picker shows it (*Phone/A*, *Memory card/DCIM*).
Goldens `folder-pick-*` (`test/ui/folder-pick.walk`, host and emulator; in the emulator it makes
a folder, chooses it for screenshots and takes one).

### Pictures

The viewer Files opens pictures in (`apps/pictures`; not in the main menu): JPEG, PNG,
GIF (animated), WebP (not animated), BMP, four-frame BMX, WBMP, TGA, PNM and ICO. The walk is
`test/ui/pictures.walk`.

| Id | Screen | Keys |
|---|---|---|
| `picture` | The picture between the bars on black, fitted and centred (never enlarged in Fit), a transparent one over white; the title is the file's name (data) with a pill: the position in the folder (`2/4`) or the zoom (`100%`). Full screen: the picture alone on the whole screen, decoded for it (until then the one from between the bars shows, enlarged; a turn does the same). A JPEG is turned as its Exif orientation says; an animated GIF plays. A progressive JPEG too large to decode shows its Exif thumbnail with the toast *Too large to show: its preview instead*. A camera's photo shows its Exif thumbnail at once, then the picture in its place. While a picture without one decodes, the progress dialog *Opening* (after 1 s; Cancel). The pictures before and after are decoded while the viewer is idle and a few are kept (640 KB at most), so stepping to them and back shows them at once; a file replaced since (another size or date) is decoded again. A zoom shows the picture enlarged at once and sharpens it when its sharper copy is decoded (the whole picture, or for a large one a window of 1.5 screens around the view, decoded again when a pan leaves it). A picture that can't be shown: the empty state *Can't show the picture* and why (*Picture too large*, *Not enough memory*, *The file is damaged or incomplete*, *This kind of WebP isn't supported*, *Not a picture*) | Centre (the centre softkey: a magnifier with + or −): from Fit to 1:1 (2:1 for a picture that fits the screen), from any zoom back to Fit. `7` / `*`: zoom in / out a step (Fit, doublings of it, 1:1, 2:1; a picture that fits: 1:1, 2:1, 4:1; beyond 1:1 its pixels are hard squares). Joystick or `2`/`4`/`6`/`8` while zoomed: pan a quarter of the screen. Left/Right or Up/Down in Fit, `1`/`3` always: the previous/next picture in the folder (by name, wrapping). `0`: a quarter turn clockwise about the middle of the screen. `5`: Info. `#` or `9`: full screen on/off. Left softkey: Options. Right softkey, END held: back to Files. The volume keys stay the volume's (media keys work everywhere) |
| `picture+sheet` | Options: Full screen, Zoom in, Zoom out, Rotate, Info, Set as wallpaper (a toast: *Wallpaper set*), Send by Bluetooth, Show in Files, Delete ([Gallery](#gallery)). A picture that can't be shown has Info and the last three | as options sheets |
| `picture-info` | Name, format and its kind (*JPEG, progressive*; *GIF, animated*; *WebP, lossless*), picture size (*320 × 240*), *Shown: Its preview* when the Exif thumbnail is shown, frames for an animation, file size, modified | scroll; Back |

### Video

The player Files opens videos in (`apps/video`, [../video.md](../video.md); not in the main
menu): 3GP, MP4, M4V, MOV, AVI, FLV, MKV and WebM. The walk is `test/ui/video.walk`.

| Id | Screen | Keys |
|---|---|---|
| `video` | The picture between the bars on black, fitted and centred (letterboxed), the title the file's name (data). It plays on opening. While paused, scrubbing and for 3 s after a key, a band over the picture's bottom shows a progress bar and the time (`0:02/0:04`), with a pause sign when paused. Full screen keeps portrait clips upright and shows landscape clips turned a quarter counter-clockwise (its top at the screen's left, as the stock player) and alone; the band along the bottom of the picture shows only while scrubbing and for 2 s after a seek, scrub, play or pause. A sound the player can't decode: the toast *No sound: MP2* (the codec), and the picture plays. A video that can't play: the empty state *Can't play the video* and why (*Video too large*, *Not enough memory*, *The file is damaged or not a video*, *This video's picture format isn't supported*, *Can't read the file*). The screen stays on while it plays (`fw89_app_keep_screen_on`); a call pauses it. Leaving the app saves the position and closes the decoder to make room for other apps. Returning reopens the clip paused at the nearest available seek point; a video chosen in Files opens alone, not after it | Centre (the centre softkey: Play or Pause): play/pause; at the end, again from the start. Left/Right held: scrub back/forward (2 s steps, 5 s after 3 s, 10 s after 6 s), one seek at the release; pressed: the previous/next video in the folder (by name, wrapping). Up/Down and the volume keys: the volume (the HUD). `#` (released before it is held): full screen on/off. `*`: the technical overlay on/off (at the picture's top left the file's name, a long one with its middle left out and its extension kept, and four lines: frames shown a second against the file's rate and the drops, coded and drawn size, the picture's codec, profile, level and bit rate, the sound's; [../video.md](../video.md)). `5`: Info. Left softkey: Options. Right softkey, END held: back to Files |
| `video+sheet` | Rotate, Info, Smoother video / Full detail, Compact view / Fit to screen (also `0`), Start full screen / Start with bars, and on S75 Direct LCD (test) / Normal display; then Send by Bluetooth, Show in Files, Delete ([Gallery](#gallery)). A video that can't play has only Start full screen and the last three | as options sheets |
| `video-info` | Name, format (*3GP*), picture (*H.263, 176 × 144*, *shown at half size or less* when decoded smaller), picture profile (*High, level 4.1*; *Advanced Simple, level 5*; where known), pixel format (*yuv420p*), shown size (*240 × 180*, as drawn now), frame rate, picture bit rate, sound (*AAC, 16 kHz, mono*; *None*; *Vorbis (not played)*), sound profile (*LC*, *HE-AAC*, *HE-AACv2*; AAC), sound bit rate, duration, dropped frames (*3 of 120*), file size. Opening it pauses the video | scroll; Back |

### Documents

Files uses the extension associations declared by ready UI packages
([SDK guide](../../sdk/guide.md)). When none matches, Files opens PDFs in PDF Viewer
(`pdfviewer`) and archives in Archive Manager (`archives`). Both apps are hidden from the Apps
menu. Each can be installed or removed independently. Back returns to the folder. *Open as text*
and *Open as hex* remain available.

- **PDF Viewer** fits the current page to the screen. When a page also has readable text,
  Centre switches between the page and scrolling text. Up and Down scroll the text.
  Left and Right turn pages. *Pages* offers the first page, last page and *Go to page*.
  Enter the page number with the keypad, erase a digit with the right softkey and confirm
  with Centre.
  The page preview uses the crop or media box and page rotation. It draws positioned
  text with the phone's fonts, basic filled and stroked paths, JPEGs, grayscale and RGB
  images, and nested forms. It reads literal and hex strings, simple ToUnicode mappings,
  plain, ASCII85, LZW and Flate streams and compressed objects. Font metrics and colours
  are approximate. Clipping paths, transparency, inline images, CCITT, JPEG 2000 and
  encrypted PDFs are unsupported. Text can still be read when a preview is unavailable.
  Limits are 6 MiB per file, 32768 objects, 2048 pages, 512 KiB per decoded stream
  (up to 2 MiB for Flate or LZW images and 8 MiB for one-bit images when memory permits),
  2 MiB of expanded object streams and about 32 KiB of reflowed UTF-8 per page. Complex pages can render partially.
  Under *Cannot read this file* the phone says when the PDF is over the limit, the memory isn't enough,
  the file is gone or the card was removed.
- **Archive Manager** lists relative names and sizes where known. Centre extracts the selected
  entry. In ZIP folders the left softkey opens Options, including Extract all. In the flat
  list it extracts all entries directly. Extraction opens a folder picker beside the archive.
  Press Left to go up to the drives, Centre to enter a folder, then the left softkey to
  extract into a new folder named after the archive with `.out1`, `.out2`, etc. Every folder but
  the phone's own `fw89var` can be chosen. Choose
  Phone for a read-only card. After an error, *Extract to* reopens the drive list.
  In names that go to the card, `_` takes the place of `?`, `*`, `"`, `<`, `>` and `|`, which FAT refuses.
  Two entries with the same name end the extraction; the first one stays. Preview takes files up to 4 MiB.
  While an archive is extracted or a ZIP is created, another one isn't opened: the running job stays in
  front with *Still working on this archive*, and *Cancel* ends it.
  Selecting a directory includes its contents. ZIP, RAR and RAR5, TAR, CPIO,
  gzip, Zstandard, bzip2 and Unix compress are supported, including compressed TAR files,
  bzip2-compressed ZIP entries, CBZ and CBR. Support depends on the compression method and
  available memory. Encrypted archives (the phone says that they have a password), split volumes,
  links, special files and unsafe paths are unsupported.
- **Create ZIP** in Files prompts for a compression level and archive name. Archive Manager
  compresses the focused entry, several marked entries or the clipboard into one ZIP
  in the active folder and shows its contents. Level 0 stores files unchanged and levels 1–9 use
  Deflate. Existing files are never replaced. The limits are 2048 entries, 128 MiB of
  uncompressed data per operation, 511 bytes per path and 16 levels of recursion when creating.
  Under *Cannot create ZIP* the phone says why: a limit, a full or read-only drive, or a file that is gone.
  Cancelled, creating removes the unfinished ZIP and closes Archive Manager.
  Extraction shows a progress dialog. Cancelled, it removes
  the new folder with what it wrote; after an error the completed files remain, and the
  folder goes if there are none. A damaged file of a ZIP or RAR is left out and the others follow: *Extraction
  incomplete* tells how many are missing and names the first. The checksum of a gzip, bzip2 or Zstandard archive comes at
  its end: if it is wrong, *Extraction incomplete* appears after the files are out, and any of them
  can be damaged. The list doesn't check it.

Host tests are in `test/host/apps/documents.py`. The EL71 walk in `test/emu/viewer.walk`
opens a two-page PDF, creates a ZIP, lists another ZIP and extracts it to a writable card.

### Viewer

The viewer Files opens a file of no known type in, and any file with *Open as text* or *Open as
hex* in its options (`apps/viewer`; not in the main menu). The walks are
`test/ui/viewer.walk` (host) and `test/emu/viewer.walk` (emulator, EL71).

| Id | Screen | Keys |
|---|---|---|
| `viewer` | The file's name as the title (data) and a pill with how far the screen reaches (`38%`). **Text:** the lines in the caption type, wrapped to the width at a space (a word longer than the line is cut), CR LF, LF, a lone CR and FF ending lines, tabs to stops four spaces apart; control characters and bytes that aren't the encoding show as `?`. **Hex:** rows of the offset (hex, 4 to 8 digits as the file's size needs, dimmed), the bytes (`46 57 38 39`) and the same bytes as characters (ASCII, `.` for the rest, secondary colour), in the caption's font with every character one cell wide (`FW89_TEXT_MONO`); the bytes per row are the most of 16, 8, 4, 2, 1 that fit: 4 on the EL71 and the S75. Empty states: *The file is empty*, *Can't open the file*, *Can't read the file*, and why the card is away, as in Files | Up/Down: a line (a row). 3/9: a page up/down. Left/Right: a page too, or sideways by a third of the screen while lines don't wrap. Left softkey: options. Right softkey, END held: back to Files |
| `viewer+sheet` | Options, titled with the encoding the text is shown in (*Options · Windows-1251*): Show as hex (Show as text), Encoding, Go to start, Go to end, Go to offset, and for text Don't wrap lines (Wrap lines), which is kept | as options sheets |
| `viewer+encoding` | Encoding: *Auto (UTF-8)* (what the file was found to be), UTF-8, Windows-1251, UTF-16 (little-endian unless the BOM says otherwise). Choosing one shows the file as text | as options sheets |
| `editor` | Go to offset: the multi-tap editor; `1000` (decimal), `0x3e8` or `3e8` (hex: with `0x` or a letter a-f), `50%`; anything else keeps the editor open with *Type a number, 0x1F or 50%*. The line (row) with that byte comes to the top, or the last screen | as every editor |

- **Text or hex:** from the first 4 KB. A BOM says UTF-8, UTF-16LE or UTF-16BE. Otherwise a NUL
  byte means binary; text that is well-formed UTF-8 (a sequence cut by the 4 KB's end counts) is
  UTF-8 when at most one byte in 64 is a control character other than tab, CR, LF and FF; text
  that isn't UTF-8 is Windows-1251 when it has no such control character at all; the rest is
  binary and opens as hex. UTF-16 without a BOM has NULs, so it shows as hex; Encoding › UTF-16
  shows it.
- **Big files:** only the lines on the screen are laid out, from an 8 KB window of the file read
  as needed. Lines are found going back as well as forward from at most 4 KB away: text with no
  line end for more than 2 KB is also cut at the first character boundary after every 2 KB of
  the file (`apps/viewer/tv.h`); other text only wraps. *Go to end* reads only the last few
  KB. Switching text and hex or the encoding keeps the place (the line or row with the top's
  byte).
- **A file on the card** is closed when the card goes, to a PC over USB too, and opens again at the
  same place when the card is back. If its size or time is different, it shows from its start with
  the toast *The file has changed*. If it is gone, the screen says so.
- **Without wrapping:** a line of the file is one row, cut at the screen's edge, up to 2 KB of the
  file; longer ones go on in the next row.
- **Memory:** about 11 KB of heap while it runs (the 8 KB window, the 1 KB width cache, the
  lines on screen), the same for any file size, plus the LVGL objects of the lines on screen (a
  label each; three per hex row).

In text mode **Options** changes the font size or cycles through the theme’s text,
accent and secondary colors. **Next chapter** scans for lines beginning with Chapter,
Глава, their uppercase forms or a Markdown level-one heading. **Search** finds exact text
from the current position. Submit the same query to continue. Any navigation key stops a
scan. The reader keeps up to 32 positions by path, file size and modification time.

**Edit** checks the file in blocks and opens the system editor at the top of the visible text.
The section starts with about 768 UTF-8 bytes or less, leaving room to type up to 1,023 bytes.
The cursor stands at its start, at the line that was being read.
Move through the file to edit other sections. Text must have consistent line endings and
round-trip in the chosen encoding. Hex is read-only.

Viewer streams the result to a sibling `.tmp` file, so the drive needs room for the new file.
It preserves the BOM, line endings and untouched bytes, checks for external changes and
refuses to overwrite an existing `.tmp`. Cancel a save to keep working on the draft. A save that fails
leaves the file as it was, and the error says when the drive is full or the card is away.
**Undo save**, in the options once something was saved, restores the previous section while the file stays open. Viewer keeps only
the replaced bytes, in the app's folder on the card or without a card in the phone, and removes them on
undo or when the file closes.

Another file opened from elsewhere closes the editor. If its text was changed, Viewer first asks
over it: Save and Discard go on to the other file, and Back stays with this one. A text that can't be saved
stays in its editor too.

### Apps

The installed FW89 apps and the Java programs in one list (`apps/apps`), and, for Settings → Apps,
every installed package. The walks are `test/ui/apps.walk` (host) and `test/emu/java-icons.walk`
(emulator).

| Id | Screen | Keys |
|---|---|---|
| `apps` | One line each, sorted together by name (`fw89_collate`): the apps with their icon (an icon pack's where it has one), dimmed while they wait for a library or a rebuild; the Java programs of the phone and the card ([../java.md](../java.md#the-programs-on-the-phone)) with the suite's own icon, else a cup. A Java program is called by its `.jad`'s `MIDlet-Name`, else its manifest's, else its file; two of one name are both called by their files. The first frame has all of them; only while the Java folders were never read (the first start, another card) it says "Reading…" instead. The list follows the card, installs and removals, and the focus stays on its entry and its place on the screen (`fw89_list_follow()`). While packages are installed or removed it stays as it was, or says so when it was opened only then | Centre opens it; Back from it returns here. Left softkey: `apps+sheet` |
| `apps+sheet` | Options: Information; Program settings (a MIDlet); Uninstall (Remove for an app that is only in memory) | as options sheets |
| `package` | A package's version, total size, kind, who uses it (a shared one), state, each of its parts with its size when it has several, ID, the RAM and code of all of them, and what it needs from others | Left softkey: Uninstall, all that is its own |
| `program` | A Java program's name, vendor, version, kind with its class, size (jar and `.jad`), saved data, location and file; "–" for what neither the `.jad` nor the manifest says | Left softkey: Uninstall |
| `midlet-options` | A MIDlet's Centre on screen (Automatic, On, Off), Scale to screen (Fit, Smooth, Whole steps only, Fill, Off), Game size (128x128 … 176x220) and Phone name (As the game asks, FW89, Siemens) | as lists |
| `packages` | Settings → Apps, titled *Installed apps*; Apps in the menu shows `apps` also when this was left open. Every package as [one entry](../apps-store.md#one-entry-a-package) with its version and total size, or what it waits for; then what only others need, with its size and *system* (codecs, fonts, T9, icon packs), *for Video* or *not used* | Centre: `package` |

**Uninstalling a Java program** asks first, in the danger tone, with its name and folder. It deletes
the jar, its `.jad`, its record stores and options, and the folder of its own when nothing else is
in it. When another listed program has the same file name, and so the same saved data, that data
stays and the question says so. A program that runs is closed first, which the question says too.
While the jar itself can't be deleted (a read-only or pulled card, a program that doesn't stop),
nothing else is.

### Java

One screen (`apps/j2me`), opened with a program by Apps or Files; Back closes Java and returns
there. The walk is `test/ui/j2me-output.walk` (host).

| Id | Screen | Keys |
|---|---|---|
| `run` | A MIDlet's frame, full screen, or a CLDC program's output. A MIDlet that ended before it drew anything says why in one sentence. The next run uses the same screen; another program asks *Stop the program?* first. Opened with none, or with a file that can't run, it says so | every key is the MIDlet's; END goes to the idle screen, the MIDlet still running; END held goes back (and ends it). Left softkey under output: stops the program; with no program: Apps; for a MIDlet that ended before it drew: *Details*, its output, from which Back returns |
| `run+dialog` | *Open this web page?* or *Open the dialler?*, with the address or number, when a MIDlet asks for it ([../java.md](../java.md#platformrequest)) | Left softkey: the browser, or the dialler with the number typed, not called. Cancel: back to the MIDlet |

### Settings

The settings, the theme included, are files in `/data/fw89var/settings`. While one can't be read it
is left alone: its defaults apply and changes to it are refused until the next start. A change that
can't be saved isn't applied, and an error says so: "The phone's memory is full." or "Can't save
setting".

| Id | Screen | Keys |
|---|---|---|
| `settings-list` | Bluetooth (where supported), Appearance, Display, Sound, Apps, Storage, Keyboard, Processor, Date and time, Battery (voltage and level), Language, SIM and network (not in the SGOLD RAM image), Reset settings | Centre or 1–9 for the first nine visible rows |
| `keyboard` | [Keypad lock](#keypad-lock), [Speed dial](#speed-dial), [Idle screen and Main menu](#idle-screen-and-main-menu-keys), [Keys](#keys), on the SK65 [Letter keycaps](#letter-keyboard) | Centre or a digit opens a page; on *Letter keycaps* it changes them |
| `bluetooth` | The radio's switch, Add device (the search), My device and the known devices. While a link is up: the device and the service, *Disconnect*, the IP addresses and, on a network link, the SSH server ([../bluetooth.md](../bluetooth.md#pair-and-select-a-service)) | Bluetooth is first on supported phones. Centre on the switch turns the radio on or off; on *Cancel*, *Disconnect* or a failed link it cancels, disconnects or retries. In the search, the left softkey stops it or searches again |
| `bt-device`, `bt-ssh`, `bt-pad` | One device's modes and options, after *Mode* the headset's *Audio codec*, which shows the codec, sample rate and bitrate while connected; the SSH server's access; the phone as a gamepad | as lists; the gamepad: joystick and 1–8 |
| `bt-incoming`, `bt-paired` | A device's request to connect or pair, with the PIN (1–16 digits, shown as typed), and the result; over whatever is on screen | centre confirms, Clear erases a digit, END rejects |
| `phone` | *SIM and network* (`apps/settings/phone.c`, `network.c`): Network ›, Access point ›, Answer automatically (toggle, off by default: a wired headset answers after 11 s of ringing), SIM codes ›, Fixed dialling ›; [below](#sim-and-network) | centre opens or toggles; 1–5 |
| `settings-scrolled` | The same list scrolled to the end (scroll bar and counter) | – |
| `sound` | Profile ›, Ringtone › and Message tone › ([Sound profiles](#sound-profiles)), Call vibration, Message vibration, Media volume and Tones (15-step bars), Key clicks (toggle), Equalizer › (the presets, as in Music), Pause on unplug (toggle). The volume keys and a headset's change Media from anywhere, also on the open page | Up/Down choose, Left/Right change, centre toggles |
| `display` | Brightness and Backlight | Left/Right adjusts brightness. Centre opens Backlight |
| `appearance` | [Color scheme](themes.md), [Icons](icon-packs.md), Fonts, Wallpaper, Status bar, Idle widgets, 3×3 menu and Task Switcher | Centre opens a page or toggles 3×3; on Wallpaper it asks: Choose picture (the [file picker](#folder-picker)) or Default, the scheme's |
| `status-bar` | CPU Freq and %, Free RAM and Battery % ([status bar](#status-bar)) | Centre toggles a reading or opens Battery % |
| `settings/switcher` | Task Switcher in Appearance sets the [switcher's look](#running-apps-and-the-switcher) | Centre selects Cards or List |
| `fonts` | System font, Bold font, Clock font, Install TTF, Restore defaults and Remove font | Centre opens the selected action |
| `font-preview` | A sample of the selected file at UI and clock sizes. A font without Latin and Cyrillic letters is refused instead | Install starts conversion. Cancel leaves the previous selection intact |
| `theme` | Light variant (toggle) and the colour schemes; Options: Install from file, and for an installed scheme Information, Export, Delete | centre applies; an installed scheme goes through `theme-keep` |
| `theme-install`, `theme-info` | A scheme's name, author, version, licence, variants, parent and warnings | left softkey installs or replaces |
| `theme-keep` | *Keep this theme?*, shown in the new colours with the seconds left of 15 | left softkey or centre keeps; Cancel, END or the time brings the old scheme back |
| `icons` | Applications, System icons, Status bar, each with the pack in use | centre opens |
| `icon-packs` | FW89 and the group's packs, below them some icons of the focused one; Options: Install from file, and for a pack Information, Export, Delete | centre applies |
| `icon-pack-install`, `icon-pack-info` | A pack's name, group, author, version, licence and number of pictures | left softkey installs or replaces, with a progress dialog |
| `backlight` | 10 s, 15 s, 30 s, 1 min, 2 min, 5 min | centre chooses |
| `date-time` | Automatic time (toggle), Date ›, Time ›, 24-hour clock (toggle), Time zone (the region with its UTC offset now, or the offset alone) ›, Internet time | centre edits, toggles, updates or opens the regions; Left/Right on time zone: an offset without a region, ±30 min; [below](#date-and-time) |
| `time-zone` | *Without summer time*, then 83 cities from west to east with their offsets now; the focus is on the one in use, else on the first with the present offset | centre chooses |
| `date`, `time` | Field editors: the focused field is in the accent colour with carets above and below; the weekday follows the date; a day the month lacks becomes its last once the year is typed or the date is set | Up/Down change, Left/Right move between fields, digits type a field; the right softkey is *Clear* while digits are being typed (erases the last one) and *Back* otherwise; left softkey or centre sets |
| `language` | Interface: English, Русский (switches at once). Tags without encoding: Latin-1 or Windows-1251 (mediad's legacy-encoding setting). Text input: T9 prediction and learning (toggles), My dictionary ([above](#predictive-text-t9)) | centre chooses |
| `keypad-lock` | Lock automatically: Never, after 30 s, 1, 2 or 5 min; EL71 and SL65: *When closing the slider*: Do nothing, Lock on the idle screen, Always lock ([Keypad lock](#keypad-lock)); the slider's "Sounds" (a tone at each end, at the key tones' level, off by default) | centre chooses |
| `storage` | Phone memory and Memory card (phones with a slot): free space with a usage bar; Rescan music (mediad); Screenshots: where screenshots go, *Default* or the folder, chosen in the [folder picker](#folder-picker) (*Default* there: Screenshots on the card or the phone); Format card on phones with a slot: a question, then *Formatting the card* with the percentage, which goes on behind Hide, and a toast or the reason it failed ([storage.md](../storage.md#formatting-a-card)); Drive sizes on installed images: the sizes of the application area and the drive, ←→ changes them, Next, then # moves the border and keeps the files (D155), with the same progress as Erase drives and *Moving 3 of 12* blocks; a size the files or the applications don't fit brings the choice back with the reason; Erase drives on installed images: a full-screen question, Next, then # erases. While it erases, formats and checks: *Erasing storage. Keep power connected.*, a progress bar, *Erasing 12 of 157* blocks and, once three blocks have been timed, the time left from their average (*About 3 min left*, *Less than a minute left*), then *Formatting…* and *Checking…*, updated every 250 ms (`ui/port/sgold_format.c`, `erase_eta.c`); the screen stays lit at the normal level meanwhile (powerd's inhibit), and the done or failed screen times out as usual. The S66's setup at start uses the same screens. At the first start with a blank data region the UI formats it without a question: *Preparing the phone's memory. This can take some minutes. Keep the battery in.* and the same progress. While a drive's last format was interrupted, a *Finish format* row asks about it again: the same full-screen question the UI shows once a boot when it is up, *The last format of drive /cache was interrupted, e.g. by a power loss. It is read-only for now. Formatting makes it usable but erases whatever it holds.*, Format or Not now; Format shows that text and progress too, then *Drive /cache is formatted and ready to use.* (or that it could not) and OK | centre on Rescan, Screenshots, Format card, Erase drives or Finish format |
| `processor` | Top speed: 208 MHz "Fastest (default)", 104 MHz "Saves battery" or 52 MHz "Saves the most" (the running clock's cap, `FW89_SYS_CPU_MAX_MHZ`; applied at once and at every start); the list row shows "Up to N MHz". SGOLD phones also list 26 MHz "Saves the most", with 52 MHz as "Best effort"; their RAM boot has 104 MHz as its default. On S66 RAM, Processor is row 4 and the choice lasts until power-off. Holding `*` while switching on starts that one boot at 104 MHz on every phone (`cpu: * held at power-on, 104 MHz this boot`); the saved choice stays and applies again at the next start, and the held `*` is no key press until released. An SGOLD phone whose memory is too full to keep the mark that guards a start at 208 MHz starts at 104 MHz; a line under that speed says so until one is chosen | centre chooses |
| `reset` | Settings' dialog: every setting back to its default, the sound profiles, the launcher and the screenshot folder too; files, music, alarms, the time and its zone stay. A toast confirms | left softkey resets |
| `about` | Logo and the build's commit; device (the phone and its chip), IMEI, hardware ID, the build's date, the SIM's phone number or what is in place of it, free space on the phone's drive and, with a slot, the card. An app of its own (`apps/about`), opened from Other | scroll |
| `battery-history` | Battery in Settings (`apps/settings/battery.c`): the level over the last 1, 6 or 24 hours. Green marks external power. Each point represents five minutes and the rightmost point shows the latest reading. The graph and usage counters survive a reboot. | Left/Right (←→ beside the range) change the time range, centre or Details opens statistics |
| `power-statistics` | Estimated time left, CPU idle (deep sleep included) and active time, and estimated shares of observed battery drain by activity. Then the deep sleep since the start: its share of the time and how long, what forbids it now (USB, a data cable), a line if it went wrong and is off until the next start, and what kept the idle phone awake, with the time each took ([sleep.md](../sleep.md)) | Up/Down scroll, Refresh updates the values |

### Running apps

| Id | Screen | Keys |
|---|---|---|
| `switcher` | Opened from a folder in Files with Music and Settings running: the cards Files, the idle screen (focused: it came in front between Music and Files), Music, Settings | see [above](#running-apps-and-the-switcher) |
| `switcher-idle` | Opened on the idle screen: the idle screen's card first, Files (the most recent app) focused, Music beside it | as above |
| `switcher-empty` | No app running: "No apps running" | Right softkey, END held: back; END: the idle screen |

### Power

| Id | Screen | Keys |
|---|---|---|
| `power-menu` | The Phone menu: an options sheet titled "Phone" over the idle screen with *Switch off*, *Restart*, *GSM*, *Profile: Normal* (the [sound profile](#sound-profiles) in use; its name alone where both don't fit) and, on the EL71 and S75, *Flashlight* (*Light* on the S75). Each row has an icon and, at its end, the digit that chooses it. *GSM* and *Flashlight* show their state now and the one after choosing them, *On → Off*; while on, the state and the filled icon are green. The GSM icon is a mast, or the airplane while GSM is off; the profile's is a bell, or the status bar's icon of a profile without sound. The SGOLD phones' RAM image has no *Restart* and no GSM row. Opened by a short END on the unlocked idle screen, always on *Switch off*: it closes when another screen covers it or the display goes off | Up/Down, centre or left softkey chooses, 1–4 and 5 where available. *Switch off*: the `shutdown` screen at once (the menu is the question). *Restart*: the same screen with "Restarting…", then the phone restarts (a RAM boot: into the stock firmware). Both, and END held on the idle screen, ask first when an app shows the progress of its work, as Files does while it copies: *Switch off?*, what runs, and that it will be cancelled. While packages are installed or removed they only say to wait. *GSM*: services/telephony's radio off or on (kept over restarts), a toast "GSM is off" / "GSM is on" with the airplane. *Profile*: a sheet of the four profiles. Right softkey (Back), END: close |
| `shutdown` | The boot image, "Switching off…" (or "Restarting…"), the current step (Saving files, Stopping audio). Shown after *Switch off* or *Restart* in the Phone menu, or when powerd switches off by itself. Work on files that runs is cancelled and waited for ([powerd.md](../powerd.md#alerts-and-switch-off)) | – |
| `charging` | Phone off, charger in: clock, battery with the level in green, percent, "Charging" or "Charged", "Hold ⏻ to switch on" | Hold END: switch on; centre: `charge-diag` |
| `charge-diag` | Charging diagnostics ([powerd.md](../powerd.md) "Charging diagnostics"), on the charging screen's black: the title, then labelled lines refreshed every 5 s (state and reason, path, code and duty, battery min/max mV, board and battery temperature, timer, last fault, the last six changes), "Back" at the bottom right; longer than the screen, it scrolls | Up/Down scroll; right softkey, centre or END: back to `charging` (charge-only mode) or to what was shown; opened with the phone on by `*#2427#` in the dialler |
| `low-battery` | Dialog at 10 %: "Battery low. 8 % left. Connect the charger." | Right softkey or centre: OK |
| `battery-empty` | Dialog at the cut-off voltage (powerd's empty alert): "Switching off in N s", counting down, then shutdown; the charger, or powerd's alert clearing, cancels it | – |
| `keypad-locked` | Keypad-lock overlay with the unlock hint; under a closed slider END and then the question ([Keypad lock](#keypad-lock)) | Hold `#`: unlock; left softkey answers the question |

- `boot` is on from the moment powerd has brought the display up until the services have started
  (at least 1.5 s), also after switching on from `charging`.
- `shutdown` shows the steps in the order they happen: "Stopping audio" (only with something
  playing or paused; the UI stops audiod) then "Saving files" (powerd syncs).
- `charging` pulses the level (opacity 55–100 %, `chargePulseMs` 2.4 s), only
  while the screen is lit.
- `low-battery` appears at 10 % or below and once more after five minutes if still low.
  An alert that comes during the boot screen waits for it to close.

### Status bar

From left to right:
- the signal: four bars (2 px wide on the EL71, 1 px on 132 × 176), as many lit as the level (0 to 4), the
  rest in the secondary text colour. Without service it is an empty triangle in the text colour, exactly as
  large as the bars, so that nothing beside it moves when the phone registers: without a SIM, from the start until a network
  has registered the phone, while it searches and in the rests between searches, after a network is lost, and
  on a cell camped on without a registration (limited service, or a phone that may not transmit, D38). It
  doesn't move, so it costs nothing. A build without GSM shows nothing here. With GSM turned off in the Phone menu, the airplane
  (`airplane`, fill) in their place;
- the clock. On the idle screen the network name follows while the phone is registered
  or roaming, up to 24 characters, cut with an ellipsis where the icons begin. Camped on a cell without a
  registration, the idle screen names the state instead, in the secondary colour: *Registering…*
  while the location update goes on, *Limited service* once one failed or was rejected (emergency
  calls only), *Transmit off* when the session may not transmit (D38). The stock firmware does
  the same: its operator line reads *Network search* on a camp it may not register on, never the
  cell's name (stock EL71 v45 in the emulator, a forbidden network);
- the CPU and free RAM readings enabled under Settings › Appearance › Status bar (below);
- a phone (`device-mobile`) in the accent colour while a call runs or is held, in front or behind another
  screen;
- the Bluetooth symbol while Bluetooth is on, in the accent colour while a device is connected;
- the USB symbol while a PC uses the phone as a drive, until everything is saved (below);
- play or pause while something is queued;
- an envelope once a message came, until the list in Messages was in front; red while a message waits
  for room in the mailbox;
- a tape (`voicemail`, fill) while something waits in one of the network's mailboxes, whatever its
  kind, until the network says that they are empty;
- an alarm clock while an alarm is on or snoozed;
- a crossed bell or a vibrating phone for a profile that makes no sound
  ([Sound profiles](#sound-profiles));
- a lock while the keypad is locked;
- the memory card while one is inserted;
- the battery, drawn on the pixel grid (`ui/chrome/chrome.c`), red at 20 % and below, green with a bolt beside
  it while charging. Settings → Appearance → Status bar → *Battery %* (`FW89_SYS_BATTERY_PERCENT`) puts the percentage
  - *in the icon* (the default on every phone): 23 × 13 px on 240 × 320 and 13 × 9 on 132 × 176, with FW89's
    own digits (6 × 9 and 3 × 5 px, drawn from tables there, not a font). The fill, in proportion to the
    charge, is soft and the digits solid over both parts: inverted digits can't be read where the fill's edge
    crosses them;
  - *beside the icon*, or, where the bar has no room for that, in it;
  - or nowhere (*Off*).

  Without the number in it the battery is 17 × 10 or 13 × 8 px and its fill solid, a step per pixel of its
  inside (13 or 9), and an icon pack that has battery icons shows its own, which know five levels (10, 25, 50,
  80 %). Either way the fill is empty only at 0 % and full only from 95 %. In a bar too full for everything the
  bolt goes first, then AM or PM, then the icons that tell least (card, playback, USB, alarm, sound profile,
  voicemail), so that the clock isn't cut. A network name of which only a few letters would be left isn't
  shown. On a phone whose battery can't be read (`FW89_BATTERY_UNKNOWN`) there is neither battery nor number,
  unless it charges, and Battery in Settings says *Unknown*.

**The CPU widget** (off by default; `FW89_SYS_CPU_WIDGET`, kept in the UI's "system"
namespace) shows what the CPU did over the last second, in the caption font and the secondary
text colour, right-aligned in a label of fixed width: the **average clock** in MHz and the **load**,
the share of the time not waiting for an interrupt (platform/cpu's counters): `13 3%` idle
(3 % running at 208 MHz, the waits at 6.5 MHz), `105 34%` with audiod's 52 MHz floor, `208 100%`
busy, `6.5 0%` (one decimal below 10 MHz). The average is the running clock weighted by the
running time plus each wait's level weighted by its time, so it shows both how busy the CPU is
and how deep it idles; with the governor off every wait is at the running clock, so it shows the
running clock. **Space:** the clock (or the network's name) and the icons come first; when the
widest text (every digit as the widest) doesn't fit in what they leave, the MHz go (`34%`), and
when that doesn't fit either, the widget. With Free RAM off, the EL71 fits the CPU widget with
every icon and a 12-hour clock. On the S75, S68 and C81 the MHz go with the 12-hour clock, play,
the lock and the card.
**Cost:** no thread or timer of its own: the UI loop's tick (the one that checks the clock's
minute) takes a snapshot of the counters at most once a second, only while it is on and the
screen is lit, and the label is set only when its text changes; while the screen is dark nothing
is sampled, and the first tick after it lights shows the average over the dark time. In the emulator
(EL71) it costs about 1.3 ms of CPU a second (0.13 %).

**Free RAM** (`FW89_SYS_RAM_WIDGET`, off by default) shows the total free heap space reported
by `fw89 heap`. Below 1000 KiB it shows whole KiB (`100k`). From 1000 KiB it shows MiB to
one decimal place (`1.5M`). The UI reads the heap at most once a second while the screen is lit
and the reading fits. It shares the CPU widget's fixed-width label, with CPU first. When space
is tight the bar drops MHz first, then CPU load if only free RAM fits. The clock, network name
and icons always take priority.

### Date and time

- **Automatic time** (on by default) takes the time and the zone that the mobile network sends when
  the phone registers. Not every network sends them. The clock moves only when it is off by two
  seconds or more. A time before FW89's build date is refused, and its zone with it.
- A date or time typed by hand must be whole and exist: 31.02, a month 13 or a year of three digits is
  refused with an error, and neither the clock nor Automatic time changes. Two digits of a year are
  20xx.
- A time set by hand starts at its full minute; with the hour and the minute unchanged, setting the
  date leaves the seconds running.
- Setting the date, the time or the UTC offset by hand turns Automatic time off. So does a region that
  the network's last word contradicts. Turning it on again applies what the network said last.
- **Time zone** is a region or a plain offset. A region (`lib/zones`, a city) begins and ends summer time
  by itself: the clock changes at the minute of the change, or at the next start when the phone was off,
  and the alarms keep their local time ([Alarm](#alarm)). The rules come from the build host's IANA
  tzdata and hold until an update brings others. A plain offset never changes by itself.
- **The network's offset has summer time in it already**, so nothing is ever added to it
  (`ui/sdk/zone.h`). With a region set:
  - An offset that the region has at the time the network told it changes nothing. For a day before and
    after a change the region's other offset counts as agreement too, for a network that is early or
    late.
  - Any other offset means that the phone is abroad or that the rules are out of date: the network's
    offset holds, without the region's rules, and the region waits. It is in force again as soon as the
    network agrees with it.
  - Without a region the network's offset is simply taken over.
- At FW89's first start the stock's region or offset is taken over
  ([../hw/alarm-stock.md](../hw/alarm-stock.md#between-the-stock-and-fw89)).
- A time set by hand that summer time skips is moved on by the hour (02:30 is 03:30); of an hour that
  comes twice, the first is meant.
- Times of files are shown with the offset of their own day, also those on the memory card
  ([../storage.md](../storage.md)).
- **Internet time** asks `pool.ntp.org` once, over the data connection, and says *Clock updated* or
  what failed. It never runs by itself, because it costs data. It sets the clock, not the zone, and
  leaves Automatic time as it is.
- A clock the user sets while the server is asked stays: the answer is dropped without a message.
- Every change of the clock is made in `ui/sdk/clock.c` (`ui_clock_set()` for the user's), which sets
  the RTC and publishes `TIMED_EVT_CLOCK` on `BUS_TOPIC_TIME` with the seconds the clock moved by (0 when only
  the zone changed). Whatever waits for a time of day must work it out again then. A profile
  for some hours doesn't need the event: it takes the clock's moves together with the time
  (`ui_clock_now()`), and so ends as many hours later as before.

### SIM and network

Settings → SIM and network, `test/ui/phone.walk` (goldens `phone-*`, on the stand-in
`test/host/ui/phone_model.c`). The errors of the network and the SIM are in
[../gsm.md](../gsm.md#registering-and-choosing-a-network).

- **Network** (`network`): *Automatic* or *By hand*. *By hand* searches at once (`network-search`:
  *Looking for networks*, then the list with each network's signal, or *Refused this SIM before*). Centre
  on a network connects to it (*Connecting to …*). *Cancel* goes back to the network that the phone had,
  and so do END during the search or its list and three minutes without a choice. END while connecting
  lets it go on. The search and the list also go on while a call or a notice covers them and while
  another app is in front. Without a SIM, or before its PIN is entered, an error says so and nothing is
  searched.
- **How it ended** is told over any screen, as it may come after Settings was left
  (`ui/appmgr/network.c`): a toast *Connected to …*, or an error that says what went wrong (nothing
  found, can't be reached, does not accept this SIM, a call is on, no SIM) and what the phone does now:
  it goes back to the network it had, or chooses by itself.
- **Access point** (`access-point`): name, user and password, each used as soon as it is typed; a
  running data session starts again with them. The password is never shown: a kept one is changed or
  deleted. *Use the default* asks first.
- **SIM codes** (`sim-codes`): *Ask for the PIN*, *Change PIN*, *Change PIN2* and *Unblock PIN2*, with the
  tries left. The codes are asked for one after the other, as stars; Back goes to the code before.
  Wrong lengths and two different new codes are told before anything goes to the SIM. A code goes there
  once.
- **Fixed dialling** (`fixed-dialling`): the switch, the numbers of the SIM's list, whether it is on or
  not, and *Add number*. Options: *Edit*, *Delete*, *Add number*. The SIM is asked without PIN2 first,
  because it remembers a right one until it is reset; it costs no try. If it wants PIN2 the phone asks for
  it, and after a wrong one again, with what was entered kept. Switching it on with an empty list warns
  that only emergency calls will be possible. Whether it is on is known only after the PIN.

### SIM PIN

When the SIM asks for its PIN (the registration is `PIN_REQUIRED`: at boot with a
locked card, or after the card is swapped for one), the **Enter PIN** dialog comes up over
whatever is on screen, above running apps, and the status bar shows neither a network nor signal
bars until the card is unlocked. The dialog is a card like the power warnings (icon
`sim-card`, accent tone): the title **Enter PIN**, the digits typed so far as stars (headline
type, centred: `*`, `**`, …, up to eight), then a message line in the secondary colour.

- Number keys type a digit (multi-tap letters are not offered: a PIN is digits); `*` deletes
  the last one; the field never scrolls.
- **OK** (left softkey, or the centre key) sends the PIN; with fewer than four digits the message
  reads *At least 4 digits.*
- While the card checks: *Checking…*, and OK is hidden (Cancel stays).
- A wrong PIN: the field clears and the message reads *Wrong PIN. 2 tries left.* in the danger colour (the
  card's own count, from its STATUS; *Wrong PIN.* when it gives none). A card that already lost
  tries says so before the first digit. A card that did not answer may have counted
  the PIN: *The SIM did not answer. 2 tries left.*, read from the card again, or *The tries left are
  unknown.* when it stays silent. A blocked card (no try left, also from an earlier start) asks for
  its PUK, below.
- A good PIN: the dialog closes as the registration moves on (searching, then the network).
- **Cancel** (right softkey, or END held; END goes to the idle screen) closes it; the phone runs
  without the network, and the first row of the main menu's *Other* is then **Enter PIN**, or **Enter
  PUK** for a blocked card (icon `sim-card`), until the card is unlocked. The dialog comes back by itself when the SIM asks again.
  The keypad does not auto-lock under it.

**A blocked SIM** needs the PUK from its operator. The same dialog, its icon in the danger tone,
asks for three things in turn; OK or the centre key goes on:

1. **Enter PUK**: *The SIM is blocked. 10 tries left, then it is blocked for good.* The digits are
   shown as typed, since a mistyped PUK costs one of the card's ten tries for good. With fewer than
   eight digits: *The PUK has 8 digits.*
2. **New PIN**: 4 to 8 digits, as stars.
3. **Repeat PIN**: when it differs, *The PINs differ. Type the new PIN once more.*, back at step 2.
   No try is counted.

Only then does the card get the PUK and the new PIN, once: FW89 never repeats an unblock by itself.
Nor does it repeat a PIN whose result it doesn't know.

- Right: the dialog closes, *SIM unblocked, PIN changed* shows, and the phone looks for its network.
- Wrong: back at step 1 with *Wrong PUK. 9 tries left, then the SIM is blocked for good.*
- No answer: back at step 1 with *The SIM did not answer. 9 tries left, then it is blocked for good.*
  (or *The tries left are unknown.*). When the card took the PUK all the same, **Enter PIN** follows,
  for the new PIN.
- No try left: **SIM blocked**, *No PUK try is left. This SIM can't be used any more: ask the operator
  for a new one.*, and only OK remains.
- Leaving the dialog forgets what was typed.

### Calls

Two screens, both system screens without a header, so the number gets the whole width:

| Id | Screen | Keys |
|---|---|---|
| `dial` | **Dialler:** the number in the headline type, on as many lines as it needs, with *Type a number* in its place while it is empty; the wallpaper behind | 0–9, `*`, `#` type; a held 0 is `+`, and after the first digit a [pause](#pauses-and-tones) `p`; Down opens [Contacts](#contacts), or saves the number typed (a line at the bottom says which). The contact with the number typed is named above it |
| `call` | **Call:** the state in a caption (*Calling…*, *Ringing…*, *Incoming call*, *On hold*, *Reconnecting…*, *Call ending*, *Call ended*), the other party in the headline type (the contact's name with the number below it, else the number, the longest on three lines; *Unknown number* when the network hid it), the cause in a caption once it ended, and the time in the display type once connected (*0:05*; kept after the call) | see below |

- **Call waiting** shows the second caller's number when the network provides it.
  Reject or End declines that offer and returns to the original call.
  Answer first holds the active call. If the network confirms hold, the
  phone answers the waiting caller. When one party is held, Swap requests
  a hold of the active party followed by retrieval of the other. Ending
  the active call leaves the other on hold. Use Resume to return to it.
  The time is that of the party shown; a line above it says who is on hold.
- **Hold, Swap and Resume** wait for the network. Without its consent within 5 s a toast says that it
  didn't work, and the calls stay as they are. The stack doesn't report a refusal.
- **A second number:** while the only call is on hold, its screen says how to call another. A digit,
  `*` or `#` opens the dialler with it, Down opens Contacts and the Send key the
  [dialled calls](#call-lists), over whatever app the call covers. Leaving them without calling leads
  back to the held call; the volume keys and a headset's button still mean the call. The second call
  shows *Calling…* and *Ringing…* with *First call on hold*, and End gives it up. Once it is
  answered, Swap, joining and End work as with a waiting caller. When it can't be reached the held
  call is in front again with the reason (*Busy.*), without one with *Call ended*. While a call is
  active the digits are its tones: hold it first. A number dialled from elsewhere meanwhile is refused
  with *Put the call on hold first.* (`test/ui/second-call.walk`).
- **Answer automatically** ([SIM and network](#sim-and-network), off at first): a call is answered after
  11 s of ringing when a wired headset is plugged in at that moment. Not a second caller, not with a
  Bluetooth headset, and not in a profile whose ring tone is off, as the
  [stock's](../hw/gsm-call.md#automatic-answer). The stock follows it with a short tone, FW89
  doesn't (`test/ui/auto-answer.walk`).
- **Call ending:** the network ended the call and plays its announcement; the cause is shown and only
  End works.
- **Reconnecting…:** the call lost its radio link and the phone looks for a cell to go on in, for about
  half a minute at most ([../gsm.md](../gsm.md)). A tone at the profile's level (none in a silent one)
  and a vibration tell of it, the time runs on, and only End works. It ends every call, a held one too.
- **Conference** is available with one active and one held party.
  Centre asks the network to join the calls. The phone displays
  *Joining…* while it waits and *Conference* on confirmation. End
  clears both legs of a confirmed conference. If the request fails,
  the two calls stay separate.
- **Without GSM** (the SGOLD phones' RAM image) the dialler has no Call, and there are no call lists; digits still
  open the dialler for the codes below and to keep a number in Contacts.
- **Starting a call:** a digit or `*` typed on the idle screen opens the dialler with it; the Send
  key opens the [dialled calls](#call-lists). Hold the first 0 for an international + prefix. **Call** (left softkey, centre
  or Send) dials the number; the softkeys are *Clear* while there is a number and *Back* when there
  is none, *Clear* held empties the number, and END held clears a digit or goes back; END closes the
  dialler and drops the number, as it goes to the idle screen. Signs without a digit are no number: there
  is no *Call* yet. A number half typed when a call comes is still there after it. Without a
  network the dial is refused at once with an error over the dialler, the number kept: without a SIM,
  *No SIM card.*; camped without a registration, *Not registered with the network.
  Emergency calls only.*, or *GSM transmit is off, so the phone can't register.* when the session
  may not transmit (as in RAM boot, D38); searching, the stack off or `fw89 radio off`, *No
  network.* (the stock says *Netw. blocked* on a forbidden network). Emergency numbers still go out
  on a camp without a registration. With GSM turned off in the Phone menu the dialler refuses it
  itself, with *GSM is off.* and the airplane; emergency numbers too (a phone in flight mode makes
  no calls). With fixed dialling on (the SIM decides) a number that isn't on the SIM's list gives
  *Fixed dialling is on: the SIM allows only the numbers of its own list.*, a USSD code and an SMS
  likewise. A call the stack took but hasn't reported within 10 s goes back to the dialler with
  *The call could not be made.*; until then END ends it at once.
- **USSD:** Send, Centre or the left softkey submits a code such as `*100#` to the network.
  Up and Down scroll the response. When the network asks for a reply, a digit or *Reply* opens the
  editor (Latin letters after `#`; up to 182 characters of the GSM alphabet); Send, Centre or Done
  sends, Back returns to the question, Cancel or END ends the request. Done or Centre dismisses a
  completed response. A session that the network opens (*Network message*) comes to the front over
  any app with the message sound. During a call its text is a notice, and a question waits for the
  end of the call. When the network ends the session first, the screen says that a reply is no
  longer possible.
- **The SIM's codes** (TS 22.030 6.6.2) are the phone's and hold a PIN, so whatever begins with
  `**04` or `**05`, right or wrong in form, is neither sent to the network nor dialled, from an app
  or a contact either:

  | Typed | What it does |
  |---|---|
  | `**04*PIN*new PIN*new PIN#` | changes the PIN |
  | `**042*PIN2*new PIN2*new PIN2#` | changes PIN2 |
  | `**05*PUK*new PIN*new PIN#` | unblocks the PIN, only while it is blocked |
  | `**052*PUK2*new PIN2*new PIN2#` | unblocks PIN2 |

  A complete code goes to the SIM once, at its last `#` or with Call; the dialler closes, *Checking…*
  shows, then *PIN changed* or an error with the tries left. A code that is incomplete, has a wrong
  length or two different new PINs costs no try: an error says how to type it, and the number stays.
  The PIN's last try spent here opens the PUK dialog (`test/ui/simcode.walk`,
  `test/emu/sim_code_test.py`).
- **`*#06#`** (the GSM code for the IMEI) opens About as soon as its last `#` is typed, without
  Call, in every build (no network needed); the dialler closes and drops the code, so Back from
  About leads to the idle screen, or to the call held meanwhile, and the next digit starts a new number
  (`test/ui/imei.walk`, `test/emu/imei_test.py`).
- The **call screen** comes in front of whatever ran, apps included, when a call is dialled,
  rings in, or connects, and stays until the call is over and the user is done with it.
  - Outgoing, alerting or active: the centre icon is `x` and the right softkey *End call*; either
    ends the call. END (short) does the same here, not "back". The time (*0:05*) shows once the
    call connected and counts while it runs.
  - From the dialling on, Up switches the loudspeaker and Down the microphone; two lines above the
    time say what each key does next, in the accent colour while the loudspeaker is on or the
    microphone off. A headset plugged in takes the call from the loudspeaker.
  - Right and Left set the call's volume, as the volume keys do. Several SGOLD phones have no volume keys.
  - During an active call, press a digit, * or # to send a tone. The left softkey requests
    *Hold*, then *Resume* when the network confirms the hold. End works while held too.
  - **Incoming:** *Answer* (left softkey, centre or Send) and *Reject* (right softkey or END).
    The incoming call lights the screen without unlocking it.
    The call screen takes its keys with the keypad locked and with a system dialog up too: the
    low-battery, SIM PIN and charging-details dialogs hide behind the call and show again after
    it. A battery alert during a call shows a toast. The battery-empty countdown stays in front
    except while the phone rings, but the keys are the call's.
  - **Ended:** *Call ended* and, when the network said why, the cause (*Busy.*, *No answer.*,
    *Number not in use.*, …); the time is the call's length if it connected. *Done* (right
    softkey, centre or END) closes the screen, back to what it covered (not to the number called). With the
    idle screen or a number half typed behind it, a digit, `*` or `#` closes it and goes on there, and
    Send opens the dialled calls of the idle screen (`test/ui/call-keys.walk`).
  - **Missed:** a call that ended before it was answered or rejected closes the screen, back to what
    it covered, and leaves the notice *Missed call* until the user has read it: the caller's name
    and number, the time and the date, and with several calls how many (the last caller's name and
    number). *Show* opens the list of missed calls. A second caller who gave up is told of after
    the running call. An unread notice is there again after a restart ([Missed](#missed)).
  - **Volume:** the volume keys set the call's own volume, five levels as on the stock, apart from
    the media volume and kept over restarts. Before the first change it is level 3 on the EL71 and
    E71 and 4 on the S75 ([../audiod.md](../audiod.md), "Calls"). While it rings they silence
    the ringing. Play/pause does nothing while a call is on.

### Sound profiles

*Settings → Sound → Profile*, or *Profile* in the Phone menu. `ui/sdk/sounds.c` keeps them, in the
`sounds` settings, and does the ringing; the sound itself is audiod's ([audiod.md](../audiod.md#ringing)).

| Profile | Ringtone | Messages | Vibrates |
|---|---|---|---|
| Normal | 11 of 15 | 9 | yes |
| Meeting | off | off | yes |
| Outdoors | 15 | 15 | yes |
| Silent | off | off | no |

- **Options → Change** sets a profile's two volumes, vibration and *Start quietly* (the ringtone rises
  from quiet). **Use for 1, 2, 4 or 8 hours** returns to the profile before when the time is over, also
  after a restart.
- **A profile that neither sounds nor vibrates says so**, in Settings and in the Phone menu's list: a stock
  phone's *Silent* vibrates, FW89's doesn't. *Meeting* has no beep, only vibration.
- **Held `*` on the idle screen** switches all ringtones off, or on again, with a notice: calls, messages
  and the key tones, whatever the profile. Vibration stays as the profile has it, and alarms ring. Choosing
  a profile or a restart switches them on, as on the stock
  ([hw/stock-organizer.md](../hw/stock-organizer.md)). In a profile without ringtones the notice for "on" says
  what it does instead: "Meeting, vibration only".
- **Ringtones** belong to the phone, not to a profile: one for calls, one for messages, one for alarms,
  each a built-in tone, one of the stock's own ("Phone tone 1" to 42, on phones whose image has them)
  or any sound file the player plays.
- **Vibration patterns** are the stock's own: one for calls and one for SMS in *Settings → Sound*, one for
  alarms and reminders in the alarm's settings (`ui/sdk/vibration_pick.c`). The EL71, E71, S75, S68 and C81 have
  six; an SGOLD phone has the one its stock rings with, and others only if they are no harder on the motor
  ([hw/vibra.md](../hw/vibra.md#choosing-in-fw89)). The pattern under the focus plays once, 0.3 s after the
  focus stops, and once more when it is chosen. Leaving the list, moving on and a call end it. With a charger
  or a cable in nothing vibrates, as on the stock, and the list says so.
- **A call** rings and vibrates in its pattern until it is answered or gone, with the screen lit,
  over the paused music. A volume key silences it and the call waits on. A second call during a call
  vibrates once, and two short tones sound in the call every 4 s while it waits.
- **The tones of a call** (the other phone rings, busy, congestion, a lost connection, a failed call)
  come from the phone when the network doesn't send them ([audiod.md](../audiod.md#call-tones)).
- **An alarm or a reminder in a call** vibrates once, sounds one short tone in a connected call, as on the stock
  ([hw/alarm-stock.md](../hw/alarm-stock.md) fact 15), and comes back later. It is as loud as a second caller's
  tone.
- **A message** rings once, for at most 10 s if its tone is a longer file, and vibrates in its pattern for
  5 s (SGOLD: 2.3 s), as on the stock; any key
  ends both and does what it always does. Messages within 5 s of another don't ring, as the
  network hands over the ones it kept together.
- **A tone on trial** (in the list of ringtones, a volume) also plays for 10 s at most, and ends when
  its screen or app is left. In the list of ringtones it is as loud as the current profile rings (9 of 15 in one
  that doesn't), or as the alarm. From then on, until that screen is left, the volume keys change that volume,
  not the music's; in a profile that doesn't ring they change only the trial.
- **When the sound is taken** (a call, a recording), a profile that would ring vibrates
  instead. A call or an alarm that a recording kept quiet sounds as soon as the recording ends.
- The status bar shows a crossed bell for a profile without sound or vibration, a vibrating phone for
  one that only vibrates, and an envelope from a message's arrival until Messages is opened.

### Alarm

The Alarm app (`apps/alarm`) edits up to ten alarms: a time, the weekdays (none: it rings once and is
off then) and a label. Left/Right on the time moves it by a minute; Centre types it. *Back* asks before it
drops a change, and deleting an alarm asks too. The list is sorted by time. A snoozed alarm is shown on,
with the time it rings again; Centre ends its snooze first and leaves the alarm as it is. *Alarm settings*
has the volume, the snooze time (9 minutes at first), *Repeat unanswered* (off at first), the tone,
vibration, its pattern and *Start quietly*, for all alarms.

The UI rings them (`ui/sdk/alarm.c`), whether the app runs or not, over any screen and with the keypad
locked:

- **Keys:** the right softkey and END stop it, any other key snoozes. The volume keys, Play/Pause and the
  music key snooze when released after a short press and stop it when held. The slider does nothing.
- **Unanswered** it stops after a minute, and is told as a [missed](#missed) alarm. With *Repeat
  unanswered* it comes back after the snooze time, twice, before that.
- **Several alarms:** each has its own snooze. Changing, switching off or deleting an alarm ends its
  snooze and no other. Alarms due at the same time ring as one, with both labels; one that is due while
  another rings follows it.
- **The profile doesn't matter,** nor a headset, wired or Bluetooth: it rings on the loudspeaker at the
  alarm volume. Music and a video go on after it where they were heard before, but stay paused if that
  headset is gone by then.
- **A call comes first:** the alarm is snoozed, with a vibration, the screen lit and a toast if it was
  due in the call. A call that has ended and only shows how is no call: the alarm rings over it.
- **A clock that is set** past an alarm doesn't make it ring; a step of up to ten minutes does, so a
  correction by the network loses none.
- **In a phone that is off** it rings too: the next alarm, or a snoozed one, is always armed in the RTC
  ([../hw/rtc.md](../hw/rtc.md#fw89)), which starts the phone. The phone then only rings
  ([../powerd.md](../powerd.md), "Start mode"): no PIN, no radio, no idle screen. After *Stop* it asks
  *Switch on the phone?* for a minute; *No* or no answer switches it off again. END stops the alarm
  and switches the phone on without the question. Snoozed or unanswered, the phone goes off and the
  RTC starts it for the next time; a missed alarm is told at the next normal start.
- **On the charging screen** it rings in the same way, and the charging goes on afterwards.
- **With an empty battery** the phone goes off again without a sound; the alarm is told as
  [missed](#missed) at the next start.

The alarms are in one checked file (`alarm/list`), replaced as a whole. A damaged one is kept as
`alarm/list.bad`, and the list starts empty. Stopping a repeating alarm in the minute it was due
stores that minute there, so a phone restarted within it doesn't ring again; one that was still
ringing at the restart does.

### Missed

A missed call, alarm or reminder is a notice that stays until OK. What wasn't read yet is kept in one
small checked file (`missed/unseen`, `ui/sdk/missed.c`) and told again at every start until it is, as the
stock keeps a mark beside each missed call that wasn't seen. All calls are one notice; alarms and
reminders come one after the other. The file has room for 16 of them; the last notice says how many more
there were, and what is missed while it is up comes after it. It is written when something is missed and when a notice is closed, before the next frame
shows, so one that was read doesn't come back after a power cut. A phone that only rings or charges
keeps what it missed there for the next normal start.

**Without power.** An alarm or a reminder that was due while the battery was empty or out is told as
missed at the next start, up to three days back (a weekend), of a repeating one the last time only.
`alarm/told` holds the minute up to which everything rang, showed or was told. It is written after
something was due, or when an alarm or appointment is entered whose time that day is past, not while
the phone just runs. What the clock is set over is not missed. If the clock itself was lost with the battery, the
phone looks back when the network or the user has set it.

Tests: `test/ui/missed.walk` and the two walks
after it, which start with its files, the `test/ui/missed-more*.walk`, and `test/host/ui/test_alarm_restart.c`.

### Reminders

An appointment's reminder and a contact's birthday come up over whatever is on the screen, with the
keypad locked too, as on the stock ([hw/stock-organizer.md](../hw/stock-organizer.md)). The dialog has
the title, the appointment's day and time (or *Birthday* with the date of birth) and the time of a snooze.

- **When:** Calendar offers off, at the start, 5 or 15 minutes, 1 hour and 1 day before; for an all-day
  event 9:00 of that day or of the day before. A birthday has its own time, 9:00 at first.
- **Sound:** the alarm's tone, but with the volume and vibration of the current profile: nothing sounds
  in *Silent* or with the ringtones off.
- **Keys:** *Snooze* (or Centre) for the time shown, *Close* (or END). Left and Right choose among
  5 min, 15 min, 1 h, 12 h and 1 day; a birthday starts at 1 day. Any other key only ends the sound.
- **Nobody answers** for 45 s: it closes and is told as a missed reminder, with its day and time.
- **During a call** it is a short vibration with a notice, and it comes again 5 minutes later. A call
  that comes while it shows does the same.
- **Several at once** come one after the other; an alarm comes first, and the reminder after it. Up to
  eight wait or are snoozed; more are told as [missed](#missed).
- **A snoozed one** goes when its appointment is deleted, renamed or moved, or when its contact or the
  birthday is gone. When the clock is set, by hand or by the network, it keeps its distance.
- **A phone that is off** starts for a reminder as it does for an alarm ([Alarm](#alarm)), snoozed ones
  included, only to show it. Answered or not, it goes off again without the question whether to switch
  on; one that nobody answered is told at the next normal start.

`ui/sdk/reminder.c` does this, beside the alarms and with their clock and RTC alarm. Calendar hands its
appointments over with `fw89_reminders_set` (`calendar/reminders`); the birthdays are looked up in the
contacts. `calendar/reminded` holds what is snoozed or waits. After a power cut, the UI recovers a
complete temporary copy of either file. New appointment lists end with a record count so an interrupted
write cannot look like a shorter list. Older saved lists still load. Neither names nor titles go into the log.
Tests: `test/ui/reminder.walk`, `test/host/ui/test_reminder_time.c`, `test_alarm_restart.c`,
`test/emu/reminder_test.py`.

To test on a phone: an appointment a few minutes ahead with the phone switched off, once closed and once
snoozed; and one while the phone sleeps with its screen off.

### Messages

**Options → Links and numbers** lists the addresses (`http://`, `https://`, `www.`) and the numbers in a
message as they are written. Choose a value, then Copy or Open, and for a number Copy, Call, *Send message*
or *Add to contacts*. Opening a web link requires Agave.
A phone number may be written in groups, parted by a space, a hyphen or parentheses: from `+` or a Russian
8 on, with the area code in parentheses, or as `495 123-45-67` and `123-45-67`. The digits of dates, times
and sums stay in pieces.

- A row shows the name or number and, for a received message, when it came (the time today, the date
  before that) and how its text begins; for a sent one its state and time. An unread one has the
  filled circle. A message shows its date and time above the text, an outgoing one also its state.
- The left softkey of the list offers *Delete all*, which asks first. It deletes the messages that were there
  when it asked: one that comes meanwhile stays, unread, and so does one that is being sent. After a
  single message is deleted the focus is on the next one.
- Names from the contacts stand in place of their numbers in the list, a message, the recipient and
  the notice of a new message. With contacts in the phone the recipient is chosen *From contacts* or
  typed. *Add to contacts* in a message's options keeps an unknown number. *Send message* in
  Contacts opens the draft with that recipient, and asks before it replaces another draft.
- The first row starts a text SMS or resumes the draft. Centre edits the phone number or text.
  Hold `0` for a leading `+`. The number allows 20 characters including the sign.
- Centre on the third row toggles Delivery report for this draft. It starts off.
  The network may return a separate report for each part. Reports show the recipient,
  reference and status code. They can be read and deleted. Reply is unavailable.
- The counter shows GSM 7-bit units out of 160, or UCS-2 characters out of 70 for text such as
  Cyrillic. Some GSM symbols take two units. Longer texts use up to 152 GSM units or 66
  UCS-2 characters per part, within 480 UTF-8 bytes: 480 Latin or 240 Cyrillic letters, which the
  counter takes into account. A two-unit symbol stays in one part.
- The left softkey or green Send opens a confirmation showing the destination
  and, for multipart texts, the number of SMS. Each part can incur a charge. Cancel keeps
  the draft. If transmission is disabled, the warning leaves the composer open. Back keeps
  the draft. It is written to the phone's memory (`messages/draft`) when the
  composer or Messages is left, with what is typed in an open editor, and only if it changed; it is there
  after a restart and goes when it is sent or emptied. A text that is too long to send is kept as well, up
  to the editor's 1,023 bytes. Reply, Forward and Send again ask before replacing a draft.
- Phone messages appear newest first; the parts of a long message that is incomplete or
  [too long to join](../sms-dat.md#editing-and-recovery) in reading order. Opening a received message marks it read. Centre or Options
  offers Reply (New SMS for outgoing messages) and Delete, and first Send again for a message that
  failed, which fills in its recipient and text. *Forward* fills in the text alone, and *Copy text* copies
  it; both refuse one longer than the editor's 1,023 bytes. A sender name, including one made
  entirely of digits, has no reply address. Deletion requires confirmation. Sent means the SMS
  centre accepted the message. Only a Delivered report confirms receipt by the destination phone. A
  failure stops the sequence. Earlier parts may already have arrived. An interrupted send is never
  retried on restart.
- A message that fails while it is sent gives the notice *Send failed* with the recipient, with the
  message tone; *Show* opens Messages. During a call it waits for the call's end. The list, when it is
  in front, shows the failure itself.
- While the SIM waits for a code, sending says *The SIM waits for its PIN or PUK.* Calling names the one it
  needs: *Enter the PIN first.*, *Enter PUK*, or that no PUK try is left.
- The notice of a new message names the contact, else the number or the name the sender gave. A long
  message has one, when all its parts are here, or a minute after the last one if some are missing. The
  envelope in the status bar stays until the list was in front, over a restart too.
- Without room for a message that comes, the notice *SMS storage full* asks to delete some, once until
  a message is deleted, with the message tone; the envelope is red meanwhile. The network keeps the
  message and sends it again after a delete ([../gsm.md](../gsm.md#messages)).
- A message that couldn't be saved for another reason gives the notice *SMS not saved*, with the message
  tone, once until a message is saved again: the network repeats it many times.
- For a complete saved text, Options → Copy to SIM asks for confirmation.
  The original stays on the phone. A multipart text needs a free record
  for each part. An interrupted copy can leave some parts on the SIM.
  Check SIM messages before trying again.
- SIM messages opens the card mailbox. Next or Centre advances past empty slots. Back returns to the
  phone mailbox. Complete multipart texts appear together. Missing or duplicate parts stay separate.
  Reading leaves unread flags unchanged. The screen offers no edit or delete.
- Cell broadcast opens the topic list. Add topic accepts a decimal topic ID.
  Select a saved ID to remove it after confirmation. The phone keeps up to
  eight topics for the current session. Latest message waits for a complete
  broadcast. Next or Centre advances through its pages. Broadcasts stay
  separate from the phone and SIM mailboxes.

## Look

- **Theme:** dark by default, light as a variant; both are in `tokens.json`. One accent, a coral
  (`#FF6A3D` dark, `#D2461F` light). Other colour schemes are built in or installed from files
  ([themes.md](themes.md)).
- **Focus:** a full-width accent bar with `onAccent` text and icons. Secondary text on it is 78 %
  opaque.
- **Wallpaper:** the idle screen's is a dark gradient with a coral glow and faint rings in the
  bottom left corner. In the firmware it is an image, not drawn: packed in the
  flash, and unpacked into RAM while it is used. A picture of the user's (JPEG or
  PNG, `fw89_wallpaper_set`) replaces it: mediad's decoders fit it to the screen, cropping the
  middle, once, and the result is kept as RGB565 in `/data/fw89var/settings/wallpaper`. Over it the idle screen's
  texts have an outline of 1 px in the scheme's background colour, so a light picture can't hide them.
- **Covers:** songs without art get a neutral placeholder with a note icon.
- **Type:** two densities, `compact` and `regular`:

  | Style | compact | regular |
  |---|---|---|
  | caption | 10/12 (CJK 12) | 13/16 |
  | body | 12/15 | 16/20 |
  | title | 13/16 | 17/22 |
  | headline | 16/19 | 22/27 |
  | clock | 34, condensed | 60, condensed |

  **Regular (EL71):** Noto Sans; bold styles are SemiBold 600. CJK falls back to Noto Sans JP at
  the text size. **Compact (S75):** pixel fonts at their native size, 1 bit per pixel (see
  [Fonts on the S75](#fonts-on-the-s75-pixel-fonts)): the sizes and lines above stay, the
  strong styles are Ark Pixel with a 1 px bold except captionStrong (softkeys), which stays
  regular so labels such as "Switch off" fit. CJK comes from a 12 px pixel font in every style,
  also in 10 px captions (`cjkSize`). CJK is never smaller than 12 px on either phone.
- **Sizes:** status bar 14/20, header 18/28, softkey bar 16/26. List rows 21/35 (one line) and
  32/49 (two lines); these fill the list area exactly (6 or 4 rows on the S75, 7 or 5 on the
  EL71). Icons 10–32 and 14–56. Boot image 120 and 216 (`bootImage`). The rest is in
  `tokens.json`.

## Boot image

The boot and shutdown screens show the Viktor89 snowflake, an owner-supplied asset (512×512 RGBA
WebP, transparent background) in [assets/images/boot/](../../assets/images/boot/) with its
`PROVENANCE`.
- **Size:** scaled to 120 px on the S75 and 216 px on the EL71, centred, with the version in
  caption text below it.
- **Background:** the theme background. On the dark background the cut-out photo in the image's
  centre shows a 1 px light rim. The dark theme therefore puts a pale
  radial glow (`bootGlow` `#C8D6E4`) behind the image, fading out to `bg`. The rim then blends
  in as it does on white, and the image itself is not changed. In the light theme `bootGlow` is
  white, so there is no glow.
- **Storage:** `tools/ui/gen_images.py` scales the image at build time and stores it once,
  with its alpha, for both themes (raw deflate of RGB565 plus A8). The boot and shutdown screens
  draw the glow in code and put the snowflake on it, into the heap, freed when the screen goes
  (`boot_image()` in `ui/chrome/layer.c`).

## Icons

The two densities draw the same 89 icons (`assets/icons/phosphor/ICONS`, the names and numbers
of `sdk/include/fw89/icons.h`) in two weights, bold and fill: the EL71 (`iconSource`
`phosphor` in `tokens.json`) as Phosphor vectors converted to 4 bpp, the S75 (`iconSource`
`pixel`) as FW89's own pixel art at 1 bpp.

### Pixel-art icons on the S75 (MIT)

Drawn by FW89 pixel by pixel at each compact icon size (status 10, inline 12, list 14, menu 18,
hero 32), never scaled. The source is
[assets/icons/pixel/](../../assets/icons/pixel/)`<size>.txt`, one text grid per icon: a block
`== name` (both weights) or `== name bold` and `== name fill`, then `<size>` rows of `#` (ink)
and `.`. `tools/ui/gen_pixel_icons.py` turns them into the 1 bpp icon fonts (`--check`
validates the grids; a host test runs it). LVGL tints the glyphs with the text colour, so an
icon takes the colour of its text, as with Phosphor.

Drawing rules, so that new icons match:
- Strokes are 1 px at 10, 12 and 14 px, 2 px at 18 and 3 px at 32. A shape with an odd stroke
  in an even box is drawn in the box less its last row and column, so it has a centre pixel.
- Fill: the shape filled; line symbols (check, x, info, power, plus, asterisk, list) are
  knocked out of a filled disc or rounded square, as in Phosphor's fill weight. Where the
  knocked-out symbol would be lost at 10–12 px, fill keeps the outline (power).
- Battery levels keep a 1 px gap between the frame and the level bar.

## Icons on the EL71: Phosphor (MIT)

[Phosphor Icons](https://github.com/phosphor-icons/core) 2.1.1, MIT. FW89 uses two weights:
`bold` for line icons (lists, softkeys, empty states) and `fill` for status icons, transport
controls, folder icons and focused tiles. The icons in use are vendored in
`assets/icons/phosphor/` with their license and `PROVENANCE`.

Phosphor ships plain SVGs in six weights of the same shapes, so lines and fills match. Outline sets
with a 2 px stroke at 24 px (Tabler, Lucide) become grey and fuzzy hairlines at these sizes.
Phosphor has no SD-card icon: the `sim-card` shape (a card with a cut corner) stands for the memory
card.

## The apps' pictures: Vinyl

Every app of FW89 has a picture of its own on both densities: a symbol on a record, FW89's pixel art (MIT). It shows in
the main menu, *Other*, the switcher, *Search* and *Apps*, in the colour of the text, unless an
[icon pack](icon-packs.md) is chosen for the applications. A package without one shows the icon it names or brings.

[assets/icons/vinyl/apps/](../../assets/icons/vinyl/apps/) has one text grid per app in a file for each size (12, 14, 16,
20, 24 and 40), drawn one by one and never scaled: a line `== name`, the app's name in icon packs, then rows of `.`
for none, `#` for the full colour and `1` to `e` for an opacity of 1 to 14 fifteenths. A place shows the largest drawing
that fits, in its middle. `tools/ui/gen_app_icons.py` turns the files into 4 bpp fonts (`--check`, a host test, finds a
missing or broken drawing).

## Installing TrueType fonts

Open a `.ttf` file in Files or choose **Settings → Appearance → Fonts → Install TTF**.
Review the sample and press **Install**. The phone converts the font once. You can then
delete the original or remove the card. Under **Fonts**, choose **System font** to set
normal and bold text together. **Bold font** overrides the strong styles and **Clock font**
sets the large digits independently. **Restore defaults** keeps the installed fonts.
Removing an active font switches its roles to the built-in faces.

The phone accepts up to eight distinct filenames and Unicode TrueType outlines up to
4 MiB per input file. FreeType draws the default face without bytecode hinting. A regular
face gets synthetic weight for bold text. Conversion covers printable ASCII, Latin-1
supplement, Latin Extended-A, Cyrillic U+0400–04FF and clock symbols; a font with none of them
can't be installed. Missing or oversized
glyphs use the original fallback chain. Logs, fixed-width cells and the SDK's
`fw89_text_glyph` keep the built-in faces. Custom fonts preserve line heights. Wider faces
may wrap or truncate earlier.

`ui/theme/fonts.c` stores packed glyphs under `/data/fw89var/settings/fonts` at 4 bits per
pixel on regular screens and 1 bit on compact screens. Each distinct selected file stays in
RAM once, up to 384 KiB or 128 KiB respectively. The UI checks the format, checksum and
glyph bounds when loading a selection and uses the built-in font if it cannot load the file.
Files contain bitmap data and metrics only. The converter runs in cancellable batches.

## Fonts on the S75: pixel fonts

`tools/fonts/build_pixel_fonts.py` converts each type style from bitmap fonts at their native
size, 1 bit per pixel, no kerning, no scaling (`fontSource` `pixel` in `tokens.json`; the faces
are in `tools/fonts/pixel.toml`, the sources in
[assets/fonts/pixel/](../../assets/fonts/pixel/) with `PROVENANCE`).

| Style (size/line) | Face |
|---|---|
| Terminal output and command line (8/8) | misc-fixed 5×8, with the caption font for missing characters |
| caption, captionStrong (10/12) | Ark Pixel 10 px, regular in both |
| body (12/15) | Ark Pixel 12 px |
| bodyStrong (12/15), title (13/16) | Ark Pixel 12 px with a 1 px bold (each ink pixel doubled to the right) |
| headline (16/19) | Ark Pixel 16 px with a 1 px bold |
| display, the clock (34/36) | FW89 Clock: FW89's own digits, `0-9 : A M P`, 13×24 with 3 px strokes |
| CJK, kana, Hangul, arrows (every style but headline and the clock) | Fusion Pixel 12 px (Japanese forms; Korean for Hangul) |
| Hebrew | misc-fixed 6×12 |
| Arabic | misc-fixed 9×15, ten presentation forms from GNU Unifont |

- **Licences:** Ark Pixel and Fusion Pixel (TakWolf), SIL OFL 1.1, no Reserved Font Name;
  misc-fixed, public domain; Unifont, OFL 1.1 (of its dual licence); FW89 Clock, MIT. FW89's 28
  additions to Ark Pixel (soft hyphen, spacing accents, `Ђ Љ Њ Ћ ђ љ њ`, the Kazakh `Ғ ғ Қ қ Ң ң`,
  `‹ › ⁄ € ₽ −`) are composed from Ark Pixel's own glyphs, so they are OFL like it.
- **Coverage:** every enabled range of `tools/fonts/fonts.toml`, the same 6522 characters as the
  EL71; `tools/fonts/check_glyphs.py` checks the UI's strings against both densities.
- **Baseline:** the capital height centred in the style's line, as the browser puts Noto. LVGL
  draws a fallback glyph on the line of the style's own font, so one 12 px CJK font serves the
  12, 15 and 16 px lines.
- **Known overhangs:** in 10/12 caption lines some accented capitals (`Å`) reach 1 px above the
  line and descenders such as `ç ą` 1 px below; Arabic from 9×15 reaches 2 px past caption lines.
- **No blending:** `test/host/ui/noblend.c` (host test `ui.noblend.s75`) draws every glyph of
  every compact font and icon font in the theme's text colours and fails on any pixel that is
  neither the text nor the background colour.
- **Regenerating:** `tools/fonts/subset.py --pixel` cuts the pinned upstream BDFs to the enabled
  ranges (after changing `fonts.toml`); FW89's own BDFs (`fw89-*.bdf`) are edited by hand.

## Fonts on the EL71: Noto (OFL-1.1)

| Font | Use | Source | Subset in the mockup page |
|---|---|---|---|
| Noto Sans (variable, weight 400–700, width 75–100) | All text. Width 75 (Condensed) only for the idle clock | google/fonts `ofl/notosans/NotoSans[wdth,wght].ttf`, commit `8b0a1d0f5983c89bc2b93f1b5fb55f9e252744b5`, SHA-256 `bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d` | Latin, Latin-1, Latin Extended-A, Greek, Cyrillic, general punctuation, arrows, `€ № ™ −`: 78 KB WOFF2 |
| Noto Sans JP (variable, weight 400–700) | CJK fallback for tags and file names. The page declares it twice: as itself, and as "Noto Sans JP Caption" with `size-adjust: 120%` for the S75's 10 px captions | google/fonts `ofl/notosansjp/NotoSansJP[wght].ttf`, commit `66a36c8c94b1a5d992ee4e7f392fccfe4945767c`, SHA-256 `c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f` | only the 23 CJK characters of the sample content: 7 KB |

The license texts are in [mockups/licenses/](mockups/licenses/) (Noto Sans: Copyright 2022 The
Noto Project Authors; Noto Sans JP: Copyright 2014-2021 Adobe, Reserved Font Name "Source",
which FW89 does not use).

### Glyphs and CJK

- The UI needs these glyphs beyond letters: `← → ↑ ↓` (editor hints), `« » № €` (symbol table),
  `…`, `–`, `·`, `×`. The power symbol in "Hold ⏻ to switch on" is the `power` icon, not a glyph.
- A caption is 10 px, but its CJK fallback is a 12 px font in the same 12 px line: the ideographs'
  em box is 12 px tall, so the line height leaves no spare room.
- CJK glyphs are in the removable `cjkfont` package of an installed image
  ([../apps-store.md](../apps-store.md)). RAM-boot payloads have none.
- CJK legibility on the S75's LCD at 12 px is **unverified**: nobody who reads CJK has judged it. A
  larger CJK line would change row heights.
- The condensed clock font needs only digits, `:`, `AM`, `PM` and the SIM PIN's `*`.
