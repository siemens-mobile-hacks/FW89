# Logs and crash reports

What FW89 keeps about its own running on the phone: the system log, crash reports and the turn-off
reason, how they are written, and how to use them to find out why a phone stopped. The commands and
the serial lines are in [debug-console.md](debug-console.md), the charging log in
[powerd.md](powerd.md#charging-log). Rules in force: [D101 and D143](decisions.md).

Everything is under `/data/fw89var/logs` (`PLATFORM_LOG_DIR`, `platform/logs.h`):

| File | What | Kept |
|---|---|---|
| `dmesg.log`, `dmesg.old.log` | the system log | 2 × 128 KiB |
| `crash-<n>.log` | one report of a crash or a hang, 10 to 30 KiB | the last 4 |
| `exit.sav`, `exit-old.sav` | EXIT's records while it is rewritten; those a cut kept from going back (below) | – |
| `powerd-charge.log`, `powerd-charge.old.log` | the charging log | 2 × 64 KiB |
| `camera-jpeg.bin` | the last JPEG data of the S75's display chip that FW89 refused ([camera.md](camera.md#checking-an-s75)); only while logging is on | the last one |
| `sim-<date>-<time>.txt` | Developer → SIM card, saved by the user; the card's numbers whole only if chosen | until deleted |
| `off` | the switch: while it exists, the system and charging logs aren't written | – |

Release and debug images log the same way; a release image prints less, so it logs less. The folder
is made only when `/data` is a mounted sieffs: a `mkdir` on an unmounted `/data` would make a node
in NuttX's pseudo file system that blocks the next mount.

On phones with the App store, [Upload logs](market.md#upload-logs) sends a ZIP of this folder.

## The system log

**In it:** what the serial console shows: syslog and `hal_log` lines from any context, the early
UART lines (banner, `board:`, `imei:`, `boot:`), and what services print, also while OBEX mutes the
console. **Not in it:** the replies of the debug console's command thread (`cat dmesg.log` must not
feed itself), the OBEX/AT link's bytes, and lines written with `platform_log_console()`, which only
the emulator's tests read. A key's `ui-stats:` line is logged only from 300 ms between scan and
frame.

Each line is stamped `YYYY-MM-DD HH:MM:SS up=S.mmm ` (wall clock UTC, uptime). Uptime is the one to
order events by: the clock may not be set.

**Path of a line.** The console's three output paths copy it into a 16 KiB RAM ring with interrupts
off for the copy only, so logging works from interrupts, with locks held, before the OS runs and in
a panic. The ring is pure C (`platform/logs/logring.c`); the glue is
`os/nuttx/boards/pmb887x/src/fw89_logs.c`. The kernel thread `logs` (priority 60, below the
services) appends it to the file:

| When | |
|---|---|
| 4 KiB wait, or the oldest waiting line is 30 s old, and the last key was 3 s ago (or 12 KiB wait) | normal running |
| 12 KiB wait | while a video plays (`platform_log_quiet()`): programming the flash took 3–4 % of the ARM in the emulator |
| `platform_log_flush()` | switch-off, restart, before and after `/data` goes to a PC, `fw89 logs flush` |
| `platform_log_last_words()` | the watchdog is about to give up: the thread rises above every hung thread (219) and saves the ring at once |

It opens, appends and closes each time, so it never holds a file across an unmount. Lines from
before the mount wait in the ring. If it overflows, the oldest are lost and the file says
`[logs: N bytes lost]`. A write refused because a PC holds `/data` is kept and tried again. Without
a mounted `/data`, or while `/data` takes no writes, the log goes to `/card/fw89var/logs`.

**Wear.** A start writes about 14 KiB (S75 debug). Idle in the emulator writes about 0.2 KiB a
minute, at most two appends a minute, or about 0.3 MB a day: about one block erase a day, spread
over `/data`, against 100,000 cycles a block. Idle hasn't been measured for longer than seconds, nor
on a phone.

**The switch** is Developer → Logging (`FW89_SYS_LOGGING`, on by default, back on with Reset
settings). It is a file, not a setting, because the log starts before the settings do. Crash reports
are written all the same.

## Crashes

**A crash stops the phone; FW89 never restarts by itself after one** ([D83](decisions.md)). A
restart would also be unsafe on the EL71, which must first switch off VBOOST (it feeds the flash
LED) over the PMIC's locked I2C, and a panic can't do that.

**First, a panic switches off what must not go on by itself** (`hal/src/crash`, called by
`fw89_crash_stop.c` before every other panic notifier; the stock does the same,
[hw/exit-crashlog.md](hw/exit-crashlog.md) facts 26–28):

1. **The transmitter.** With interrupts off, layer 1 publishes no new window, and the TPU would run the
   last one, perhaps a transmit one, again every frame until the PMIC cuts the power. From the next
   frame on only the group that closes a window runs, and the TPU's fade-out unit is on. A burst that is
   on the air ends as its window says.
2. **The SIM's contacts,** in order: UART, reset, clock, I/O line. The supply goes with the PMIC. Between
   two commands the card's clock and the SIM module's are stopped: the module gets its clock back first,
   and if that doesn't come within 100 reads its other registers stay untouched.
3. **The charge gate** (PM_CHARGE_UC) low, so a crash in a charge pulse doesn't leave the current on
   without regulation. It stays low until the reset, whatever charging asks for.

A hang whose report finds no place in EXIT lets the phone run on until the PMIC switches it off, so that the log may
still reach `/data`. A panic in that time stops all three again and has a report of its own.
Its dump may lack the end: the hang had the PMIC's last lease, and the switch-off isn't put off again.

It needs no driver, thread or interrupt to run, touches nothing the drivers haven't used, and logs `crash: stopped
radio=<0|1> sim=<0|1> charge=<0|1>`, what was on, into the report (radio: the TPU ran). An assertion in
an ordinary thread isn't a panic: layer 1 goes on in its interrupts, and the charge pulses at their
last duty, until the watchdog switches off.

| What happens | Report | How the phone stops |
|---|---|---|
| A panic: a CPU fault, an assertion in an interrupt or a kernel thread | written to flash at once, copied to `crash-<n>.log` at the next start | the PMIC watchdog switches it off |
| An assertion in an ordinary thread (`assert`, `DEBUGASSERT`, `hal_panic`) | `crash-<n>.log` within a second: NuttX ends only that task (all of `fw89_main`), and `logs` lives on | the watchdog switches it off |
| A hang: a watched thread stops answering, the watchdog's thread gets no turn, interrupts stay masked | the same as a panic's, of the thread that hangs ([hw/watchdog.md](hw/watchdog.md#fw89s-policy)) | the same |
| A fault while a report is made | the report goes on behind the section it was in | the same |
| A deep sleep that doesn't end | one line in the turn-off's record and in `dmesg.log`: the mark, below | the PMIC watchdog switches it off |
| The CPU stops altogether: a bus access that never ends, FIQ masked too, the RAM gone | the mark alone, which says "awake"; up to 30 s of log are lost | the PMIC watchdog switches it off |
| The battery contact opens, or its voltage collapses | nothing; up to 30 s of log are lost | at once |
| A panic or a hang in a RAM boot | none in flash: a panic's is kept in SRAM and lost with the power, a hang has only its `wdt:` line; read the console | the PMIC watchdog |

Whatever ended a run, the next start says so. The `logs` thread reads the end of `dmesg.log` before
it writes the first line of its own, and a run that didn't end with powerd's `powerd: sync` gets

```
logs: the last run ended without a switch-off, its last line is from up=<s> and up to 30 s after it are lost
```

next to the `pmic:` line with the PMIC's reason. A run that died before its first line reached the
file leaves nothing to find.

### What a report holds

`os/nuttx/boards/pmb887x/src/fw89_crash.c` makes it section by section, the most useful first, and
writes each piece as it is made:

1. the time, the kind, the task, `file:line` and message (a hang: which client, and for how long);
   the registers, 128 words of stack from sp, and `calls:`, the return addresses on the whole stack
   (`arm-none-eabi-addr2line -fe <elf>` names them);
2. for a hang, what the thread waits for, and for a lock who holds it, what that thread waits for,
   and so on, four deep, each with its calls;
3. the last 2 KiB of the log;
4. a table of all threads: priority, state (`lock:<pid>` waits for a lock that pid holds), pc, lr, sp,
   the most stack used;
5. the lines before those 2 KiB that `dmesg.log` doesn't have yet, so nothing of the last 30 s is lost;
6. what the console printed after the crash, NuttX's own dump of a panic.

It runs on a stack of its own with IRQ and FIQ masked, uses no lock and no malloc, and serves the
PMIC watchdog for 10 s at most; the flash writer gives up after 8. A fault in a section leaves
`[a fault in <section>: pc … lr …]` there and the next section follows. A thread's stack pointer that
points nowhere gets another stack before NuttX's handlers push to it (`pmb887x_fault_stack()`). The
report's first 7 KiB are in `.sram_noinit` too, for an assertion that ended only its thread.

### The mark: where the phone was when nothing could be written

FW89 keeps one word in the RTC's alarm register, the one free register that outlives a turn-off
([hw/rtc.md](hw/rtc.md), "The mark"): awake, in deep sleep (its number, the frames asked for, GSM on or
off), writing a report, or switching off as asked. The sleep's routine adds the step at which a wait
found no end ([sleep.md](sleep.md#the-sccu-sleep)). Without a step it did not wake, or the CPU stopped
on a bus access inside the routine, which leaves no time to write. The next start puts the mark into
the turn-off's EXIT record, where Exit log shows it as `before it:`, and logs it unless the phone was
switched off:

```
logs: the phone went off in deep sleep 12 of 475 frames, GSM off: the PLL did not lock (mark fea9db0c)
```

A `watchdog-max` turn-off with `before it: switching off as asked` is a switch-off whose request the
PMIC didn't take. There is no mark while the time was never set (after the battery was out, until it
is set).

### Where a panic writes

| Phones | Place |
|---|---|
| EL71, E71, S68, S75, C81 | the stock's own EXIT region, in the stock's format ([hw/exit-crashlog.md](hw/exit-crashlog.md)) |
| SGOLD phones | a crash log sector of FW89's, not the stock's EXIT ([hw/sgold-flash.md](hw/sgold-flash.md#crash-log)) |

The format is read and written by **siesexit** (`third_party/siesexit`), the policy is in
`platform/logs/exitlog.c`, the flash side in `exitflash.c` and `hal/src/cfi/cfi_crash.c`. Rules:

- Every write is one the stock accepts and leaves at least 0xFDC bytes free, so a stock firmware
  installed later keeps the log.
- **A report is never dropped for its size.** It goes out in parts of 1856 bytes, each with its own
  CRC-32; when the region or the limit (24 KiB, a quarter of the region at most) is full, it ends
  there and its last line says how many bytes were cut. A part that was damaged is named, the others
  are read.
- **The panic-time writer never erases.** It uses no malloc and no lock, runs its program steps from
  SRAM with interrupts masked, and refuses any address outside the region. EEFULL, which shares the
  S75's last bank, is never touched. If the panic interrupted a flash operation, it waits up to 1 s
  (2 s on a Spansion flash, whose erase takes one). A crash inside one of the flash driver's command
  sequences is no obstacle: the writer first ends the sequence without changing a cell.
- **A Spansion S75:** the writer clears the volatile protection bit of the 32 KiB sector around each
  write and sets it again ([D38](decisions.md)). A flash it doesn't know gets no crash log, and each
  start says `logs: EXIT: no crash log on this flash`.
- **At the next start** the `logs` thread copies each unread crash to `crash-<n>.log` and marks it
  read. It doesn't wait for a `/data` that can't be mounted.
- **A turn-off gets a record only when it was a fault** (`exitlog_turnoff_fault()`): the PMIC's
  watchdog, a regulator's undervoltage or an overvoltage, or a run whose mark says that it wasn't
  switching off when POWEROFF came. A switch-off as asked, an empty battery and one taken out leave
  none, unlike in the stock, and neither does the turn-off after a crash that was copied. `dmesg.log` has
  every reason. A start after a restart records none either, as in the stock: the PMIC ran on, and its
  register still has the turn-off before it ([hw/watchdog.md](hw/watchdog.md) fact 35).
- **Then it rewrites the region if it is damaged or filling up.** Damaged is what a stock crash would
  erase the region for: a written byte behind the last record, a broken header, a status byte outside the
  accepted set; the records in front of the damage stay. Filling up is less room than one and a half of
  the longest report (on the S75, below 43 KiB free of 128). The erase holds `/data`'s MTD lock, because
  the region shares a read-while-write partition with the end of `/data`. In this order
  ([D180](decisions.md)):
  1. **After every start the longest report fits,** whatever `/data` and the heap do.
  2. **The newest records stay, unread crashes first,** each with its report and firmware info. Read ones
     get a third of the region and 24 KiB at most; unread ones up to 54 KiB, on the EL71 family 42: at
     least the two newest with the longest report. An older unread one that no longer fits is dropped,
     and the log says how many. Older read ones keep their records without the reports, which are in
     `/data`, as far as there is room.
  3. **A power cut loses nothing.** The records that stay are in `exit.sav` from before the erase until
     they are back and read back right; after a cut the next start writes them back from it. If a crash
     was written after the cut, before that start got there, the region stays and the file becomes
     `exit-old.sav`: four words (magic, bytes of records, bytes of blobs, CRC-32) and the records in the
     stock's format.
- **Without `exit.sav`** the rewrite waits until the longest report no longer fits, then goes from RAM
  alone, where a cut in those seconds loses the records. That is so when `/data` is full, read-only or
  missing, a crash couldn't be copied, `exit.sav` can't be read or memory is short. With no memory at all,
  1 KiB of static memory keeps the newest crash's record.
- A RAM-boot image contains none of this code (`tools/ramboot/check_flash_writes.py`).

Lines:

```
crash: report written to EXIT, seq <n>, <n> bytes in <us> us (…)[, cut], stopped
crash: report not written to EXIT: <why>
crash: the rest not written to EXIT: <why>
logs: crash report /data/fw89var/logs/crash-<n>.log from EXIT seq <n>: <FILE> pc <pc> <ExitString>
logs: EXIT <n> crash(es) copied, turn-off <reason> recorded|not recorded|not recorded after a restart (<n>), firmware info …, <way>, … bytes free
logs: EXIT damaged (flags 0x<siesexit's SIESEXIT_F_*>)
logs: EXIT: the power went while it was rewritten, its records are back (1)
logs: EXIT: <n> crash(es) not copied to /data, <n> dropped for room
logs: EXIT not compacted: <error> (flash: …)
```

`<way>` is `compacted` (with `exit.sav`), `compacted from RAM`, `not compacted without its file yet` (the
longest report still fits), `not compacted` (no need) or `compaction failed` (the flash).

**Crash sound.** After a fatal panic an SGOLD2 flash image plays the nine-note Moscow Metro
turnstile melody on the [PMIC ringer](hw/pmic.md#crash-sound). `fw89 crash-beep` previews the
sound without a crash. RAM boots skip it.

## Why did the phone go off?

1. Read `dmesg.log` around the last start. `last turn-off 0x<mask> <name>` is the PMIC's
   TURNOFF_REASON, a bit mask ([hw/pmic.md](hw/pmic.md)). `0x02 watchdog-max` means nobody served
   the PMIC watchdog: a crash, a hang, or a CPU that stopped.
2. Look for `logs: crash report`: a crash. Read that file.
   Its `kind:` says whether it was a crash or a hang, and of what.
3. Without one, look at the last lines before that start. A `wdt:` line names the thread that hung.
4. If the log just ends (`logs: the last run ended without a switch-off`), the CPU stopped, or the
   battery's contact opened. The end of the log is up to 30 s before the end of the session.
5. Developer → Exit log shows the records on the phone, the newest 100: FW89's and the stock's, without
   the stock's ordinary turn-offs. A turn-off's record is written at the start after it and has that
   start's time. RAM boots don't have the page's data.
6. For a phone that can't start, read EXIT from a flash dump:
   `third_party/siesexit/build/siesexit-dump <flash.bin> <EXIT address> a|c --kind 0x89`
   (`a` for the EL71, E71, S68 and C81, `c` for the S75).

Lines that look bad and aren't: `sim: no ATR` without a SIM, and a clock at 1970 or 00:00 after the
battery was out.

## Open

- **Unexplained watchdog turn-offs on the owner's S75.** In a log of 30 starts, nine report
  `watchdog-max`.
  - Six were on build 0690e914, whose USB worker listed files at powerd's priority for longer than
    powerd's 10 s heartbeat. That fits, and the worker now runs below; one start since isn't enough
    to call it confirmed.
  - **Two followed a requested switch-off.** The last line is `powerd: sync`, the PMIC didn't get
    POWEROFF, and the phone went off about 3 s late. Every wait between the two is bounded and the
    watchdog's thread runs through them, so the CPU stopped; where is unknown.
  - **One** (build e1af041a) had no charger at the start and no known cause.
- `light: wake error` was seen once on that phone: the backlight level read back 0x20 for 0x28 while
  lit. Only a warning; the cause is unknown.
- Bluetooth `link phase 3 error -71` was seen three times there. Refusals without channel ids and
  "pending" answers were taken for protocol errors; that is the likely cause, not a proven one. The
  line now names the check that failed.
- What bit 3 of TURNOFF_REASON records on the S75.
- What TURNOFF_REASON says on a real SGOLD phone, and whether it keeps the value over a restart there:
  the `pmic:` line and `powerd: reset status` of a tester's log tell.
- To test on a phone: a crash during a call or while registering. `crash: stopped radio=1` must come
  first, and the phone must not warm up or disturb a speaker nearby while it stands still.
- To test on a phone: a crash on the idle screen with a SIM in, its clock stopped. The line must say
  `sim=1`, and the SIM must work after the next start.

## To test on a phone

Developer → Crash now crashes the phone from the menu.

- `fw89 hang loop` and `fw89 hang masked` (debug image, serial console): the phone goes off within
  about 15 s; after the next start Developer → Restarts and crashes shows the report with
  `hang-loop` or `hang-masked` as its task. The emulator has the timer and the FIQ behind the second;
  no phone has run them yet.
- `fw89 hang sleep`, then take the cable off with GSM and the light off: the phone stops in its next
  deep sleep. After the next start Exit log's newest entry has to say `before it: in deep sleep … the
  PLL did not lock`: then the register does keep the mark over the PMIC's cut.
- `fw89 hang off`: the phone goes off about 3 s after `power: off`, by the PMIC's watchdog, and the next
  start records that turn-off as a fault.
- How long a report takes on the real flash: `in <us> us` of the `crash:` line, or the difference
  between its time and the last line's.

## Tests

`test/emu/hang_test.py` (`hang` and `hang-spansion` in `scripts/check.sh`, each in five parts that run
side by side): every way `fw89 hang` knows to hang or crash the phone, and a stack overflow. After the
next start each report must name the kind and the thread, lead to the function that was made to fail,
hold the log's last line and have a whole report's size; Exit log must show it, and no older record may
be gone. For a deep sleep that doesn't end it is the mark, and for a switch-off that hangs in its last steps that
the PMIC ends it with no request and no mark of a switch-off as asked. The command is in debug images only, and
`tools/fw89.py` refuses a release image that holds it. `test_exitlog` starts a phone 200 times that
crashes at every start: no erase in the crash, a compaction every seventh start, each report whole.
With `/data` full, read-only or missing, `exit.sav` unreadable or little memory, a full and a damaged
region must each take the longest report after the start, and 50 crashes in a row the two newest whole.
It also cuts the power during a start with a full region and with each kind of damage, at the file, the
erase and along the write-back, then again in the next start or with a crash before it: every crash
must still be there with its report.

`test/emu/crash_now_test.py` (Developer → Crash now, the sound, the exit log after it),
`test/emu/logs_test.py` (crash, stop, reports after a power cycle, a full and a damaged region, a full one without `/data`; `--spansion`: the S75 with a
Spansion flash, its sectors protected), `test/emu/logging_test.py` (the switch), `test/host` `test_logring` and
`test_exitlog`, `flashmap.cfi_amd_installed` (the crash writer on a model of the Spansion flash), and siesexit's own `make test` (a power cut at every program and erase).
