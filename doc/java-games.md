# Java games on FW89

How to put J2ME games and programs (`.jar`, with or without a `.jad`) on a phone running FW89,
and how they are shown. The design and its measurements are in [java.md](java.md).

## Where to put games

Copy the `.jar` (and its `.jad`, if it came with one) into one of these folders. Java lists
every suite it finds there, in name order.

| Drive | Folder | In Files |
|---|---|---|
| Phone | `Games` | `/data/Games` |
| Phone | `Applications` | `/data/Applications` |
| Memory card | `Games` | `/card/Games` |
| Memory card | `Applications` | `/card/Applications` |
| Memory card | `java` | `/card/java` |
| Phone | `java` (FW89's own folder) | `/data/java` |

- A jar can sit in the folder itself (`Games/Tetris.jar`) or in a folder of its own there
  (`Games/Tetris/Tetris.jar`), which is how the stock Siemens firmware keeps its Java games.
  Deeper folders are not searched.
- Folder names are matched without regard to case: `Games`, `games` and `GAMES` are the same
  folder, and so are `/data/java` and `/data/Java`.
- The `.jad` goes beside the jar under the same name (`Tetris.jad` for `Tetris.jar`). Most
  games run without one; a few need the attributes it carries.
- The phone's `Games`, `Applications` and `java` folders are made at the first start when they
  are missing. The card's `Games` folder is made when Java is opened with a card in.
- `/data/java` also holds FW89's own data for Java (`rms` for the games' saved data, `options`
  for each game's settings); leave those two folders alone.
- Java shows up to 128 suites. A jar's file name may have up to 39 bytes (without `.jar`).

A phone that was used with the stock firmware already has its games in `/data/Games` and
`/data/Applications`: Java lists them as they are.

On the S65-family phones (the S66), the stock firmware keeps its games in `Java/jam/Games` and
`Java/jam/Applications` on the phone (`/data/Java/jam/...`): put new games there. FW89 lists
those folders too and does not add `Games` or `Applications` at the top of the phone's drive.

## Running a jar from anywhere

In Files, open any `.jar` to run it, wherever it is. Opening a `.jad` runs the jar it names:
the file name at the end of its `MIDlet-Jar-URL` line (a download's address or a plain name),
looked for beside the `.jad`, or else the jar of the same name as the `.jad`. A jar whose name
is too long to run where it is can be installed into `/data/java` from Files.

## A game's options

In Java's list, select a game and press Options (left soft key).

- **Centre on screen**: Automatic (the default) shows a game written for a smaller phone at
  its own size in the middle of the screen; On fixes the game's size (Game size); Off gives the
  game the whole screen from the top left.
- **Scale to screen**: how a game for a smaller phone is enlarged. Fit, keep aspect (the
  default) makes it as large as the screen allows without stretching it; Whole steps only
  doubles or triples its pixels when that fits, for the sharpest picture; Fill the screen
  stretches it over the whole screen; Off shows it at its own size. Scaling costs time on
  every frame: for a game that runs slowly, try Whole steps only or Off.
