# Terminal

Open **Terminal** just above Settings in the main menu. This is a local command interpreter
built into FW89. It starts in `/data` and keeps its own working directory. Commands are
lowercase. Double quotes group spaces, for example `play "/card/My Music/song.mp3"`.
There are no pipelines, redirections, scripts or external executables.

| Key | Action |
| --- | --- |
| 2–9 | Multi-tap letters, hold for a digit |
| 1, 0 | Space, punctuation |
| # | Cycle case, hold to switch alphabet |
| * | Symbols, hold to complete a command or path |
| Left, Right | Move the cursor |
| Up, Down | Scroll output by three lines |
| Centre | Run the line |
| Left softkey | Recall one of the last ten distinct commands for editing |
| Right softkey | Erase a character, or leave when the line is empty |

For a quick test press 7, 9, hold * to complete `pw` to `pwd`, then press Centre.
Type `help` for the list or `help cd` for just one command. The optional `fw89` prefix
works with any Terminal command. Try `fw89 uptime`, `fw89 help` for the short list, or
`fw89 help cd` for one command. The debug serial console has its own `fw89 help` list.

- `pwd`, `cd [dir]`, `ls [dir]`, `df [dir]`, `cat file`. The virtual root lists
  `/data` and `/card`. With no argument `cd` returns to `/data`.
- `mkdir dir`, `rmdir dir`, `rm file`. Removal is immediate. There is no recursive removal.
- `date`, `uptime`, `battery`, `sys`, `ps`, `free`. The last two require procfs.
- `apps`, `open id [arg]`. Use the app ID from the first column.
- `play [file]`, `pause`, `stop`, `prev`, `next`, `now`, `vol [0-15]`.
  Without a file, `play` toggles playback.
- `echo [text ...]`, `clear`, `exit`.

The screen keeps up to 8 KiB of output while open. Lines accept 120 characters and
16 words including the command. Paths are limited to 255 UTF-8 bytes. To keep work on
the UI thread bounded, `cat` previews up to 4 KiB of text and `ls` shows up to 128 entries.
