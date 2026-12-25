# Terminal

Open **Terminal** from Other (key \*) in the main menu. This is a local command interpreter built into FW89.
It starts in `/data` and keeps its own working directory. Commands are lowercase. Double quotes
group spaces, for example `play "/card/My Music/song.mp3"`. There are no pipelines, redirections or
scripts. Besides the commands below it runs console programs and apps built with the
[SDK](../../sdk/guide.md).

| Key | Action |
| --- | --- |
| 2–9 | Multi-tap letters, hold for a digit |
| 1, 0 | Space, punctuation |
| # | Cycle case, hold to switch alphabet |
| * | Symbols, hold to complete a command or path |
| Left, Right | Move the cursor |
| Up, Down | Scroll output by three lines |
| Centre | Run the line |
| Left softkey | Recall one of the last ten distinct commands for editing; Ctrl-C while a program runs |
| Right softkey | Erase a character, or leave when the line is empty |

While the keys give anything but small Latin letters, their mode stands before the prompt (`абв>`,
`ABC>`, `123>`).

For a quick test press 7, 9, hold * to complete `pw` to `pwd`, then press Centre.

- `help` lists the commands, `help cd` just one.
- In debug firmware `fw89 help` shows the serial console's commands. Hold * after a prefix such as
  `fw89 pow` to see matches. They run the same handlers with the same arguments and effects as on
  serial: `fw89 poweroff` shuts down immediately. Commands that take over the display or wait for
  serial input may need a serial connection to finish. The host preview and release builds have no
  debug console.

## Commands

- `pwd`, `cd [dir]`, `ls [dir]`, `df [dir]`, `cat file`. The virtual root lists `/data`, `/card`
  and, on an installed image, `/app` (the packages' files, read-only). Without an argument `cd`
  returns to `/data`.
- `mkdir dir`, `rmdir dir`, `rm file`. Removal is immediate. There is no recursive removal.
- `date`, `uptime`, `battery`, `sys`, `ps`, `free`. The last two need procfs.
- `apps`, `open id [arg]`. The app ID is the first column of `apps`.
- `packages`, `install file`, `uninstall name`: the installed packages
  ([apps-store.md](../../doc/apps-store.md)).
- `play [file]`, `pause`, `stop`, `prev`, `next`, `now`, `vol [0-15]`. Without a file, `play`
  toggles playback.
- `echo [text ...]`, `clear`, `exit`.

**Programs.** A path (`./hello`, `/card/hello.elf`), a name ending in `.elf`, or the name of an
installed program or app in `/app/bin` starts it, with the arguments that follow. A built-in command
of the same name wins. While a console program runs, each line goes to its standard input, and
leaving the terminal stops it.

## Limits

The screen keeps up to 8 KiB of output while open. A line has up to 120 characters and 16 words,
the command included. Paths are limited to 255 UTF-8 bytes. To keep work on the UI thread bounded,
`cat` shows up to 4 KiB of text and `ls` up to 128 entries.
