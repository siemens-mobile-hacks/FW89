# Java games on FW89

How to put J2ME games and programs (`.jar`, with or without a `.jad`) on a phone running FW89,
and how they are shown. The design and its measurements are in [java.md](java.md).

## Where to put games

Make a folder for each game in the `Java` folder, and copy the game's `.jar` and `.jad` into
it. Apps (key 7 in the main menu) lists every game it finds, among the phone's apps by name.

| Drive | Folder | Example |
|---|---|---|
| Phone | `Java` | `/data/Java/Tetris/Tetris.jar` |
| Memory card | `Java` | `/card/Java/Tetris/Tetris.jar` |

- The phone's `Java` folder is made at the first start when it is missing. The card's is made
  when Apps is opened with a card in. FW89 makes no other folders for games.
- The `.jad` goes beside the jar under the same name (`Tetris.jad` for `Tetris.jar`). Most
  games run without one; a few need the attributes it carries.
- A jar right in `Java` (`Java/Tetris.jar`) is listed too. Deeper folders are not searched.
- Folder names are matched without regard to case: `Java`, `java` and `JAVA` are the same
  folder.
- Apps shows up to 512 games on the phone and 512 on the card. A jar's file name may have up to 39 bytes, `.jar` included.
- A game's saved data and settings are kept elsewhere (in `/data/fw89var/java`, FW89's own
  folder): the `Java` folder holds only your games.

### Games installed by the stock firmware

A phone that was used with the stock firmware keeps its games where they were, and Apps lists
them there too:

- EL71, S75 and the other SGOLD2 phones: `Games/<Name>/` and `Applications/<Name>/` on the
  phone (`/data/Games`, `/data/Applications`), and the same folders on the card.
- S66 and the other SGOLD phones: `Java/jam/Games/<Name>/` and `Java/jam/Applications/<Name>/`
  on the phone (`/data/Java/jam/...`).

## Running a jar from anywhere

In Files, open any `.jar` to run it, wherever it is. Opening a `.jad` runs the jar it names:
the file name at the end of its `MIDlet-Jar-URL` line (a download's address or a plain name),
looked for beside the `.jad`, or else the jar of the same name as the `.jad`. A jar whose name
is too long to run where it is can be installed from Files: Files copies it, and its `.jad`,
into a folder of its own in the phone's `Java` folder, named after the game (`MIDlet-Name` in
the `.jad`, or else the jar's name), and runs it from there.

## Information and uninstalling

In Apps, select a game and press Options (left soft key). **Information** shows its vendor, version
and size, where it is and how much space its saved data takes. **Uninstall** deletes the `.jar` and
`.jad`, the game's saved data and settings, and its folder if nothing else is in it. Two games whose
jars have the same file name share their saved data: it stays until the last of them is uninstalled. A game
that is running is closed first.

## A game's options

In Apps, select a game, press Options (left soft key) and choose Program settings.

- **Centre on screen**: Automatic (the default) shows a game written for a smaller phone at
  its own size in the middle of the screen; On fixes the game's size (Game size); Off gives the
  game the whole screen from the top left.
- **Game size**: 128x128, 128x160, 132x176 or 176x220. Choosing one turns Centre on screen to On.
- **Scale to screen**: how a game for a smaller phone is enlarged. Fit, keep aspect (the
  default) makes it as large as the screen allows without stretching it, repeating some of
  its pixels, which costs next to nothing; Smooth makes it the same size and blends the pixels
  where they meet, for a softer picture at a cost on every frame (try it on slow-paced games);
  Whole steps only doubles or triples its pixels when that fits, for the sharpest picture;
  Fill the screen stretches it over the whole screen; Off shows it at its own size.
- **Phone name**: what the game is told about the phone. As the game asks (the default) says FW89
  unless the game's `.jad` or manifest asks for the Siemens name; FW89 and Siemens fix it.
