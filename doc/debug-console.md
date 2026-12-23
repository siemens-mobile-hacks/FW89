# The debug console and the logs

What FW89 prints on the serial console, the commands a debug build takes there, and the logs and
other files it keeps on the phone. Building and running images is in
[development.md](development.md), the emulator driver that talks to this console in
[testing.md](testing.md#emulator-driver).

## Serial lines and the boot test

| Line | From |
|---|---|
| `FW89 <git id>[-dirty] board=<b> hwid=<n> cpu=<MHz> os=nuttx` | the chip, before NuttX starts |
| `fw89_main: start board=<b> build=<release\|debug>` | `fw89_main`, first thing |
| `fw89_main: bus OK` | a lib/bus call between two threads over NuttX's message queues worked |
| `fw89_main: bus FAIL <step> <errno>` | it didn't (`open`, `thread`, `call` or `reply`) |
| `storaged: no card answered (cd <high\|low>)`, `storaged: card <blocks> blocks <MiB> MiB <sdsc\|sdhc> clock <Hz> cid <mid> <oid> <pnm> (cd …)`, `storaged: mounted /card` | storaged's probe at start, before `bus OK`, and after each card-detect edge (`storaged: cd edge, level …`); also `card unusable <errno>`, `mount failed <errno>`, `card still there`, `card stopped answering (cd …)` (platform/sd's `sd: card stopped answering after …` before it), `probe again after the loss (<n>)`, `removed /card (<reason>)` (`services/storaged/include/storaged/storaged.h`); platform/sd's error lines (`sd: … failed …`, `sd: clock … after an error`) are limited to 8 per 10 s, then `sd: <n> more error lines in 10 s not shown` |
| `dsp: booted mask 0x<id> stream <bytes> bytes sha256 <8 hex digits> in <us> us` or `dsp: refused: <reason>`, then `fw89_main: dsp <0\|-errno>` | the DSP's start from the image's own copy of the stream; a refused stream leaves the rest running |
| `display: <panel> <w>x<h>`, then `fw89_main: ui <0\|-errno>` | the UI started (`ui_start()`) |
| `input: END held at start, ignored until released`, `input: END released` | END, held since power-on, was let go. While END is down, the keys on its input line (KP_IN0: NAV_UP and SEND) are hidden too ([hw/keypad.md](hw/keypad.md) fact 6), so tests that press keys wait for the second line |

`test/emu/nuttx_nsh.py --board B [--config nsh|fw89] [--debug]` builds with `fw89.py`, makes a
flash, boots it and checks the banner, then the NSH prompt (`nsh`) or the two `fw89_main`
lines and `fw89_main: ui 0` within `--main-timeout` seconds (`fw89`, default 30), a single boot, the
PMIC watchdog toggles and `fw89img verify`. `--uptime S`, `--ostest` and `--idle S` add longer checks:

```sh
FW89_FULLFLASH_EL71=… python3 test/emu/nuttx_nsh.py --board el71 --uptime 60 --ostest --idle 600
FW89_FULLFLASH_S75=… python3 test/emu/nuttx_nsh.py --board s75 --config fw89 --debug --idle 5
```

## Debug commands

Debug builds read commands from the serial console after `fw89_main: bus OK`, one per line:
`fw89 <command> [args]` (the `fw89 ` is optional). They print `<command>: …` lines. The table is in
`services/init/src/debug_cmd.c`, the UI's commands in `ui/appmgr/core.c`, and an app can have one of
its own (`struct fw89_app_def.command`); `fw89 help` lists them all. Release images have no console:
obexd only serves AT and OBEX there.

**Shell.** Every other line goes to NuttX's shell, NSH: `ls /data`, `cat
/data/fw89var/logs/dmesg.log`, `cp`, `mv`, `rm`, `mkdir`, `rmdir`, `echo text > /tmp/f`, `hexdump FILE`
(`xd` for a short dump), `cmp`, `du`, `df`, `mount`, `ps`, `kill`, `uptime`, `date`, `dmesg`,
`ifconfig`, `env`, `set`, `cd` and `pwd`, pipes and redirections, `source FILE`; `nsh help` lists
them. A bare name that is also an FW89 command (`help`, `free`, `time`, …) stays FW89's; `nsh
LINE` sends a line to NSH anyway (`nsh free` for NuttX's heap table, `nsh time CMD`). NSH has no
`tail` or `head`: `cat` prints a whole file, `hexdump FILE skip=N count=M` a part of it, `ls -l`
gives the size. NSH prints no banner and no prompt. The console's line editing is the port's
(lib/obex's link): Backspace, Ctrl-C drops the line, the up arrow brings back the last line, the
down arrow clears it. A running command can't be interrupted, so NSH's endless commands (`top`,
`watch`) are not built; `exit`, `reboot`, `poweroff`, memory pokes and formatting aren't either
(`os/nuttx/boards/pmb887x/configs/common/shell.defconfig`). `cd` changes the working directory
of all of FW89, whose own paths are absolute. The phone's Terminal app takes FW89's commands only.

### Files, card and logs

| Command | Does |
|---|---|
| `fs write\|check PATH SIZE SEED` | writes a file of SIZE pseudo-random bytes from SEED, or compares a file with it (`fs: write … ok`, `fs: check PATH ok\|bad\|missing`) |
| `fs fill DIR N SIZE`, `fs rm PATH`, `fs ls DIR`, `fs df [PATH]` | N files `DIR/sNNN`; remove a file or a directory tree; list (`fs: ls NAME SIZE`, then `fs: ls done`); blocks used of `/data` or of PATH's file system (`fs: df blocks <n> used <n> bsize <bytes>`, then `fs: df avail <n>`: blocks a new file may take) |
| `fs stress F`, `fs verify F` | rewrites F files round-robin through lib/safefile and, after each, saves its version in the lib/settings namespace `/data/fw89var/test/stress/settings`, until reset, printing `fs: stress <version>` after each; after a restart, reads each file and the settings with recovery (`fs: verify <k> <version> [tmp]\|missing\|BAD`, `fs: verify settings <version> [tmp]\|default\|BAD`, `fs: verify done …`) |
| `fs rate SECONDS F` | the stress pattern in a fresh `/data/fw89var/test/rate` for SECONDS of phone time, printing the updates in each 5 s window (`fs: rate <s> <n>`, then `fs: rate done <n> in <ms>`) |
| `logs flush` | writes the system log's RAM ring to `dmesg.log` now (`logs: flush <ret>`, 0 when written) |
| `logs crash`, `logs assert` | `crash` stores to an unmapped address: a data abort, the panic, the report to the EXIT flash region, and the phone stops; `assert` fails an assertion in a task of its own, which only ends that task: `crash-<n>.log` a second later |
| `dmesg` | the system log's RAM ring as text, oldest line first (also with no `/data` and no card) |
| `card info` | storaged's state and platform/sd's counters: `card: info state <none\|mounted\|failed> error <e> blocks <n> sdhc <0\|1> clock <Hz> gen <n> cd <high\|low> probes <n> read <blocks> written <blocks> retries <n> errors <n> cd-events <n>` |
| `card sum PATH`, `card raw N` | CRC-32 (zlib's) of a file read in 32 KiB pieces, PATH may hold single spaces: `card: sum <size> <crc> us <us> kib/s <k>`; N blocks read from block 0 through platform/sd: `card: raw <n> us <us> kib/s <k>` (emulated time) |
| `card fault N` | the next N transfer commands and CMD13s time out without reaching the card (`sd_inject_silence`): 1 or 2 is a retried error, 4 or more a card that stopped answering, which storaged unmounts and mounts again: `card: fault <n>` |
| `card tree DIR` | every file under DIR (on `/card` or `/data`, single spaces allowed) with its size and CRC-32, and every folder: `card: tree <size> <crc> <path under DIR>`, `card: tree dir <path>`, then `card: tree done <files>` |
| `flash-refuse` | the write-refusal test (flash and RAM-boot images): the NOR driver is asked to program 0xFFFF words (which change nothing) at each board region outside the writable flash and, in a RAM boot, around each stock FFS volume's ends; `flash-refuse: 0x<addr>+<len> <err>` each, then `flash-refuse: OK <n>` when every one was refused (-11) or `flash-refuse: FAIL …` ([ramboot.md](ramboot.md), "Writing the FFS") |
| `rww [SECONDS] [HOLD_US]` | the read-while-write proof: `/data` writes for SECONDS (5) with every program and erase holding its partition busy for HOLD_US (15000), while the tick runs from flash; `rww: ops <n> at <lo>-<hi> … ticks <n> expected <n> OK\|FAIL` |
| `erase-delay MS` | installed images: Erase drives sleeps MS after each block it erases (0 off), so its progress screen can be watched; the sleep counts in the `storage: erase timing` line (its `delay_ms=`). `erase-delay: <ms> ms` |
| `obex last` | the last OBEX request that failed on the file system: `fw89: obex last PUT /data/x failed: EIO (Internal Server Error)`, or `fw89: obex last none` ([obex.md](obex.md), "When a request fails") |

### Audio, media and DSP

| Command | Does |
|---|---|
| `tone FREQ SECONDS [VOLUME [speaker\|headset]]` | plays a sine of FREQ Hz computed on the ARM at 44.1 kHz mono through platform/dsp, at volume step 1–16 (default: the board's starting step) on the loudspeaker or the headset: `tone: start freq=… seconds=… volume=… output=…`, then `tone: done blocks=<n> underruns=<n> silence=<n>` or `tone: FAIL <step> <errno>`. Debug builds also play `tone 440 3` on the headset when the play/pause key is held, for runs without a console |
| `play FILE [--backend NAME]`, `decode`, `audio`, `media status\|now\|rescan\|all N\|next\|prev\|resume\|stop` | audiod's player and decoders ([audiod.md](audiod.md), [audiod-decoders.md](audiod-decoders.md)) and mediad ([mediad.md](mediad.md)) |
| `mic [SECONDS]` | audiod's microphone capture: its level, pitch and continuity. A play request meanwhile must be refused (`-EBUSY`) |
| `dsp-info` | `dsp-info: state=<0\|-errno> mask=0x<id> personality=<name> volume=<step> power=<on\|gated\|pw_down>`, the stream line (bytes, records, words, source address, boot time, SHA-256, accepted), a line per pipe (sent, rejected, timeouts, longest µs) and the PCM counters |
| `dsp-power down\|wake` | PW_DOWN, or clock gating when the stream refuses it, and the wake-up: `dsp-power: <down\|wake> <0\|-errno>` |
| `dsp-hang` | the DSP stops answering (interrupts off in a loop over its idle loop's first words); the next DSP command or hold restarts it: `dsp-hang: <0\|-errno>` |
| `dsp-mem`, `dsp-bench` | the DSP's memory ([hw/dsp-memory-map.md](hw/dsp-memory-map.md)) and its codecs' speed ([dsp-phone-bench.md](dsp-phone-bench.md)) |
| `w2182-audio`, `w2182-dump`, `audio-watch` | the W2182's registers and audio path ([hw/w2182.md](hw/w2182.md)) |
| `ffbench FILE [RUNS]` | FFmpeg's decoding speed on a file (5 runs) |
| `camera-dump`, `camera-bench`, `camera-record` | images with the direct camera: the sensor and the camera path ([hw/camera-sensors.md](hw/camera-sensors.md)) |

### Telephony and network

| Command | Does |
|---|---|
| `call dial NUMBER\|answer\|hangup\|reject\|clear\|dtmf DIGITS\|hold\|retrieve` | calls as an app does (`fw89_telephony_dial` and friends): `call <op> <0\|-errno>`; the call's progress follows as `telephony: call dialing\|alerting\|incoming\|active\|held\|ended`. The emulator's built-in cell answers a call attempt with CM SERVICE REJECT, so a dialled call ends at once |
| `sim-pin PIN` | gives the SIM its PIN as an app does (`fw89_telephony_pin`): `sim-pin <0\|-errno>`; the card's answer follows as `telephony: pin ok\|wrong\|blocked` |
| `sim atr\|status\|lose N\|pmic-stock` | starts the card now and shows its ATR; its state only; loses the answer to the next N commands; the stock's PMIC values on the S68 and S75 ([hw/sim.md](hw/sim.md) fact 20) |
| `sms`, `cbch` | explicit message operations and the cell broadcast channel, for the two-phone tests ([gsm.md](gsm.md)) |
| `radio tx [on\|off]` | the bench's transmit switch: sets the setting `receive_only` (namespace `telephony`) for the next start: `telephony: transmit setting <on\|off> <0\|-errno> (from the next start)`, or for `on` `telephony: transmit setting refused (<why>, block <id>, <-errno>)` when the phone's IMEI wasn't read or its transmit calibration fails its check. Then `radio: tx <on\|off> now <ret>`: what this session may do. At every start `telephony: transmit <on\|off>` or `telephony: transmit refused (...)`. Test `test/emu/transmit_test.py` |
| `telephony report [SECONDS\|off]` | services/telephony's report: `telephony: heap <s> used=… grown=… free=… largest=…` (used: heap in use; grown: signed change since telephony started, on the shared heap), `telephony: l1 requests … \| indications …`, in debug images `telephony: cell blocks …` (and the packet channel's lines while it runs), in release images `telephony: stack used=…`, and last `telephony: l1ctl tx=…`. Alone it prints the report once; with SECONDS (1–86400) every SECONDS from now on, `off` or 0 stops that (`telephony: report off <0\|-errno>`; -ENOTCONN when the stack never started). The start-up `telephony: summary` lines at 1, 5 and 30 s, and the report after an event that matters (`telephony: event …` and `telephony: state …` first; each kind at most once every ten minutes), come by themselves |
| `cellmon` | the cell monitor ([gsm-cell-monitor.md](gsm-cell-monitor.md)): brings the app to the front and prints its lines, `cellmon: <label>: <value>` (`State`, `Cell`, `BSIC`, `PLMN`, `LAC`, `CI`, `RXLEV`, …, `NB 1` …) |
| `cell-scan` | SGOLD debug image, the CX70 only: one receive-only look at the GSM cells around, about 35 s (`cell:` lines, [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md); they tell where the phone is) |
| `net status` | the network devices of `/proc/net/<name>` and the routes of `/proc/net/route/ipv4`: `net: if NAME ADDRESS/BITS STATE mtu N` per device (`lo`, GPRS's `fw89tun0`), `net: route ...` per route, `net: routes N`, `net: dns ADDRESS` (the DNS client's servers, `-` when none), `net: OK` |
| `httpd [start [PORT]]\|stop\|status` | the test HTTP server on the loopback address with one built-in page (`httpd_page.h`): `httpd: listening 127.0.0.1:<port>` (PORT default 80), `httpd: running 127.0.0.1:<port> served <n>`, `httpd: stopped (<n> served)`, `httpd: FAIL ...` |
| `bt` | Bluetooth ([bluetooth.md](bluetooth.md)) |

### UI and apps

| Command | Does |
|---|---|
| `ui-state` | `ui-state: <path> keys <n>`: what the UI shows and how many key releases it has handled. The path is `home`, `menu`, `switcher` or `<app>/<screen>`, plus what is over it: `+sheet`, `+dialog`, `+progress`, `+symbols`, `+poweroff`, `+lowbattery`, `+batteryempty`, `+boot`, `+shutdown`, `+charging`, `+lock`, `+hud`, `+toast` |
| `test-cfg KEY=VALUE…` | UI test settings (`test-cfg: OK`): `trace=1` (prints `ui: key <type> <role>` per key, `ui: locked, key <code> blocked` per key press the keypad lock stops, and `ui: shown <path> keys <n>` whenever the screen has changed and is drawn), `noanim=1`, `hold=1`, `clock=HH:MM\|off`, `date=YYYY-MM-DD`, `lang=en\|ru`, `theme=dark\|light`, `build=fixed\|real` (About's commit and build date, for goldens) (`ui/appmgr/state.c`). The same `KEY=VALUE` lines are read at start from `/data/fw89var/fw89-test.cfg`, then `/card/fw89-test.cfg` |
| `ui-status KEY=VALUE…` | the status the services will publish, set by hand: `batt=0..100`, `charging`, `card`, `play=none\|paused\|playing`, `locked`, `h24`, `registration=off\|searching\|unregistered\|registered\|roaming\|pin` (pin: the Enter PIN dialog), `signal=0..4`, `operator=NAME`, `call=none\|dialing\|alerting\|incoming\|active\|held\|ended`, `number=TEXT` (the other party), `cause=N` ([ui/README.md](ui/README.md), "Calls") |
| `ui-alert low-battery N\|battery-empty N\|pin\|boot\|shutdown\|charging\|error TEXT\|none` | shows a system screen or dialog, or TEXT as an error (one word, `_` for a space) (`ui-alert: OK`) |
| `sys [reset]` | every phone setting as `fw89_sys_get` gives it, `-` where there is none (`sys: language=<n> clock_24h=<n> …`, then `sys: OK`); `reset` is `fw89_sys_reset` (`sys: OK` or `sys: FAIL <errno>`) |
| `wallpaper PATH\|default` | fits a JPEG or PNG to the screen and keeps it as the idle wallpaper (`/data/fw89var/settings/wallpaper`, the SDK's `fw89_wallpaper_set`), or goes back to the theme's: `wallpaper: OK` or `wallpaper: FAIL <errno>` |
| `browser fetch URL`, `browser` | starts the browser if need be and loads URL, ending with `browser: OK` (its arrival is `browser: loaded <url> status=<n> bytes=<n> links=<n>` or `browser: failed <url> <why>`); an address it can't take ends with `browser: FAIL <why>`; without `fetch`, `browser: idle\|loading <url>` then `browser: OK` |
| `java …`, `j2me list`, `j2me run JAR` | `java run JAR MAIN`, `stop` (`java: stop <ms> ms`, how long javad took to answer), `status`, `output`, and `jazelle …` ([java.md](java.md), "Jazelle"); `j2me run` brings the Java app to the front with the MIDlet |
| `key-log` | `key-log: on t=<ms> slider=<levels>`, then a line per `/dev/keys` event until `fw89 key-log off` (`key-log: off`): `key-log: <ms> <press\|release\|long> <key> <role>`, `key-log: <ms> repeat <key> <role> <n>`, `key-log: <ms> slider <levels>`. Keys have boardgen's (the bsp's) names, roles FW89's (`-` for none); slider levels are hex, bit n = `fw89_board_slider_gpio[n]` high |
| `ui-pause`, `ui-resume` | stop and restart the UI's drawing and key handling; `display-test` and `key-log` pause it first, and it stays paused until `ui-resume` |

### Display and graphics

| Command | Does |
|---|---|
| `display-test` | draws colour bars, a 1-pixel grid and gradients in separate windows (`display-test: patterns drawn`), waits up to 10 s for Enter, clears the screen, redraws it with 10 timed full-screen DMA updates (`display-test: full-screen update avg <us> us …`), switches the backlight off and on and the panel to sleep and back, and draws the windows again (`display-test: redrawn after the wake-up`, `display-test: done`) |
| `display-info` | the panel: `display: panel <name> <w>x<h> id 0x<id> <unread\|ok\|mismatch> strap <0xNN\|none> detected <name\|none> recoveries <n> vsync <h><l> present\|absent`; the strap is the module's ([hw/display.md](hw/display.md) facts 40, 68), recoveries the flush timeouts recovered (fact 74), vsync the stock's VD loopback check (fact 73) |
| `display-standby-test` | EL71, pauses the UI: the JBT6K71's stock deep standby, about 2 s, the stock wake-up without drawing, 5 s to look at what the panel kept, then the UI redraws: `display-standby-test: deep standby now`, `… awake, nothing redrawn: look for 5 s`, `… redrawing`, `… done` ([hw/display.md](hw/display.md), open questions) |
| `backlight-stress [N]` | switches the backlight N times and counts failures |
| `ui-bench` | `ui-bench: full-screen list render+update avg <us> us (<n> frames/s), list step avg <us> us` and `ui-bench: heap <bytes> bytes, used <n>, max used <n>, frag <n> %` (LVGL's heap) |
| `app-start-bench [ROUNDS]` | every packaged app and Files, Settings and Apps started ROUNDS times (default 3, the first round cold), each timed from the request to its first frame and to the UI taking keys again, with the package open's parts (record, data window, hot window); then the relink a new image brings. Lines `app-start: ...` on the console and in `/card/fw89var/logs/app-start.txt`. Without a console (the S66), a file `/card/fw89/app-start-bench.txt` holding ROUNDS starts it 10 s after start-up and is renamed to `.done` |
| `gfx-stats [reset]` | the graphics path's cost by stage since the last reset, by the STM: `gfx-stats: window <ms> ms frames <n> (<x.y>/s)`, then for each stage used `gfx-stats: <stage> n <n> total <us> avg <us> max <us> us px <pixels> load <n> permille`, `gfx-stats: done`. The stages are described in `platform/include/platform/gfxstats.h`; `test/emu/gfx_stats.py` runs scenarios |
| `gfx-proto [dma2d\|direct\|area\|yuv\|javalvgl on\|off]` | switches for display-path variants; all off unless the build had `FW89_GFX_PROTO=<mask>` in its environment (1 dma2d, 2 direct, 4 area, 8 yuv), for running the emulator tests with them on |
| `gfx-argb [rgb]` | pauses the UI: one full-screen ARGB8888 picture sent 5 times converted by the CPU and 5 times as ARGB through the DIF's converting bit map: `gfx-argb: <w>x<h> conv avg <us> rgb565 avg <us> argb avg <us> runs 5`; leaves the DIF's picture on the screen (with `rgb` the CPU's) |

### System, power and memory

| Command | Does |
|---|---|
| `board` | `board: <b> image=<image>, <what the detection found>` |
| `cpu-info`, `cpu max [208\|104\|52]`, `governor [on\|off]`, `wakeups [reset]`, `sleep [on\|off]` | the clocks, load and counters, the clock's cap and its governor, the OS's wake-ups by timer and interrupt, and the SCCU sleep with its counts ([powerd.md](powerd.md), [power-wakeups.md](power-wakeups.md), [hw/clocks.md](hw/clocks.md)) |
| `powerd status`, `powerd …` | powerd's state, and its test inputs (a vibration, a pretended battery voltage; `fw89 powerd` prints them) ([powerd.md](powerd.md)) |
| `power-info`, `power audit` | the battery, the temperature and the PMIC's registers ([hw/battery.md](hw/battery.md), [hw/pmic.md](hw/pmic.md)) |
| `crash-beep` | the PMIC's beep after a crash ([hw/pmic.md](hw/pmic.md)) |
| `wdt`, `wdt-hang` | the watchdog's state, and a hang that must end in a reset ([hw/watchdog.md](hw/watchdog.md)) |
| `time`, `poweroff`, `restart` | the clock; switches off; restarts |
| `heap`, `heap leave KIB`, `heap release` | the free heap and its largest block; holds memory until about KIB are free; frees it ([testing.md](testing.md#the-heap-block-by-block)) |
| `free` | the heap: `fw89: free heap <bytes> used <bytes> free <bytes> largest <bytes>` (NuttX's `mallinfo`; largest is the biggest free block), then `fw89: free midlet-heap <bytes>`, estimated MIDlet capacity before the frame and VM thread are allocated (3–6 MiB, then a 2 MiB fallback, zero if none fits). Debug images log the actual capacity as `javad: MIDlet heap <bytes> bytes` on successful startup |
| `paging`, `paging drop` | the RAM boot's demand paging: mode, page and frame counts, heap bytes returned, soft faults, card fills, evictions, retries, total and maximum fill time in microseconds and faults from locked code or with interrupts disabled. `drop` clears the cache for a cold run; use it only with the backing card inserted ([ramboot.md](ramboot.md#demand-paging)) |
| `stack`, `stack all`, `stack fill LEFT`, `stack overflow` | see [Stacks](#stacks) |
| `svc-test switch\|foreign` | the cost of a supervisor call round trip, and one that isn't NuttX's |

### Stacks

The commands run on their own thread with 32 KiB of stack. Every build colours every stack
(`CONFIG_STACK_COLORATION`): `/proc/<pid>/stack` gives a thread's high-water mark, and at every
switch away from a thread NuttX checks that the bottom bytes of its stack
(`CONFIG_STACKCHECK_MARGIN`: 256 in debug builds, 64 in release) were never touched. If they were,
`up_stack_overflow()` (`os/nuttx/arch/pmb887x/pmb887x_stack.c`, NuttX patch 0008) prints
`PANIC stack overflow: <thread> pid <n> stack <bottom>-<top> sp <sp>` to the UART and stops the
phone, so an overflow doesn't corrupt the stack or heap below it. Debug builds also assert on every
IRQ that the IRQ stack's margin is untouched.

- `stack` prints the command thread's high-water mark (`fw89: stack <used> of <size>`; `fw89: stack
  unknown` without stack colouring); `stack fill LEFT` first uses the stack down to about LEFT bytes
  above its bottom.
- `stack all` prints every thread's from procfs: `fw89: stack <pid> <name> <used> of <size>`, with
  ` NEAR` when less than 1 KiB of a stack more than half used stays unused, then `fw89: stack all
  done <threads> near <n>`.
- `stack overflow` starts a thread `stack-ovf` with a 2 KiB stack that writes 64 bytes past its
  bottom, which must stop the phone; `fw89: stack overflow not caught` if it doesn't
  (`test/emu/stack_guard_test.py`).
- A command that takes the command thread's high-water mark above 3/4 prints `fw89: stack high
  <command> <used> of <size>`; `test/emu/card_test.py`'s image steps fail on that line, and its
  `stack` step checks both mechanisms.

### Memory card by hand

The card is mounted at `/card` (vfat, long UTF-8 names) by storaged when it answers, at boot and
after every card-detect edge ([hw/mmci.md](hw/mmci.md)):

```sh
.venv/bin/python test/fixtures/card/gen.py dir tmp/card
python3 tools/fw89.py run --board el71 --debug --sdcard tmp/card/card --seconds 30 --keep
python3 tools/emu/emu.py serial <tree>-run-el71 --send 'fw89 fs ls /card\r' --expect 'fs: ls done'
python3 tools/emu/emu.py mon <tree>-run-el71 qom-set /machine/peripheral/SD_SLOT inserted false
python3 tools/emu/emu.py stop <tree>-run-el71
```

A directory becomes a 504 MB FAT16 card (QEMU's vvfat) that keeps nothing the phone writes; an
image (`gen.py image`, or any FAT image up to 1 GiB) is copied to `build/run/<name>/sdcard.img`
first, and the phone's writes stay in that copy until the instance starts again. `emu.py serial
--send` sends non-ASCII text as UTF-8, so Cyrillic and CJK paths can be typed.

## FW89's own files on the phone

Everything FW89 writes for itself is under `/data/fw89var` (`FW89_VAR` in
`platform/include/platform/paths.h`, `FW89_DIR_VAR` in the SDK's `fw89/fs.h`): `logs/`,
`settings/` (lib/settings' namespaces, the wallpaper, the PAN bond, the SSH files), `apps/` (the
SDK's per-app files, `files.pause`), `java/` (record stores `rms/`, suite `options/`, the switches
`nojit`, `jazelle`, `nojazelle`, `trace`, `fatal`, `hang`), `cache/mediad/` (the library index,
thumbnails, the play queue), `telephony/`, `sms/`, `test/` (the `fw89 fs` stress files), the debug
switches `fw89-test.cfg` and `powerd-test.cfg`, `.offline-charge` and `.restart`. Nothing of FW89's is
written elsewhere on `/data` nor on `/cache` or `/config`. Files shows the folder like any other.
To set a debug switch before `flash`, put it under `fw89var/` in the data directory
(`data/fw89var/fw89-test.cfg`). `scripts/lint.py` (rule `fw89var-path`) refuses the root spelled
out anywhere else in the firmware's code.

## Logs on the phone

Every image with `/data`, the SGOLD ones included, keeps in `/data/fw89var/logs` (the data drive's
`fw89var/logs` folder in Files and over OBEX):

| File | What |
|---|---|
| `dmesg.log`, `dmesg.old.log` | the system log: every line the serial console shows except the debug console's replies, stamped `YYYY-MM-DD HH:MM:SS up=S.mmm ` (wall clock UTC, uptime). At 128 KiB `dmesg.log` becomes `dmesg.old.log`. |
| `crash-<n>.log` | a panic's report (copied from the EXIT region at the start after it; flash images) or an assertion's: time, task, `file:line`, registers, up to 128 stack words from sp, the 2 KiB of log before it and NuttX's dump. The last 4 are kept. |
| `powerd-charge.log`, `powerd-charge.old.log` | the charging log ([powerd.md](powerd.md#charging-log)) |

What `dmesg.log` holds: syslog (hal_log, NuttX, `syslog()` from interrupts and before the console
exists), the early lines written straight to the UART (`FW89 …` banner, `board:`, `imei:`,
`boot: …`, `PANIC stack overflow`), and what services print on stdout/stderr. Not in it: what the
debug console's command thread prints (so `cat dmesg.log` doesn't feed itself), the OBEX/AT link's
bytes, and the lines only the emulator's tests read (`platform_log_console()`): a quick key's
`ui-stats: key`, most of charging's. Lines of different threads can be cut into each other as on
the serial port. Developer → Logging turns both logs off (the file `/data/fw89var/logs/off`); crash
reports are written all the same (`test/emu/logging_test.py`).

The lines go to a 16 KiB RAM ring first (`os/nuttx/boards/pmb887x/src/fw89_logs.c`); a thread at
priority 60 appends them every 30 s when there are any, at once at 4 KiB, and at switch-off or
restart (powerd). Lines from before `/data` mounts wait in the ring. If the ring overflows, the file
gets `[logs: N bytes lost]`. Two cases hold the lines back:

- While a PC holds `/data` over USB nothing can be appended. The USB worker appends the ring just
  before it hands `/data` over, so the PC sees the log up to then, and again on eject and unplug
  (`platform_log_flush()`).
- While a video plays (`platform_log_quiet()`, held by the video engine with its CPU level) the
  thread appends only once 12 KiB wait: programming the NOR took 3–4 % of the ARM during playback in
  the emulator.

While `/data` is not a mounted sieffs (an unknown layout, a damaged volume, a format) but the
card is mounted, the lines go to `/card/fw89var/logs/dmesg.log` instead, and back to `/data` once it
mounts; the log says so at each switch (`logs: /data is not mounted: dmesg.log goes to
/card/fw89var/logs until it is`, `logs: /data mounted: …`). With neither, the ring is still there:
`fw89 dmesg` prints it, and Developer's System log page shows its newest lines
(`fw89_system_log()`).

**Reading them:** `cat /data/fw89var/logs/dmesg.log` on the debug console; on a release image, which
has no console, copy them from the data drive with Files, USB or wired OBEX. In a Bluetooth Files
session the top-level `Logs` folder opens this directory; choose read/write mode to change or delete
files. NSH's own `dmesg` command is not this file (NuttX's RAM log isn't built).

**Crashes.** A panic (data abort, an assertion in an interrupt or kernel thread) stops the phone. A
flash image first writes the report to the stock's EXIT log and prints
`crash: report written to EXIT, seq <n>, …, stopped` (or `crash: report not written to EXIT:
<why>`); the PMIC watchdog then switches the phone off. At the next start the `logs` thread copies
it to `crash-<n>.log`, logs `logs: crash report /data/fw89var/logs/crash-<n>.log from EXIT seq
<n>: …` and marks the record checked; it also adds a turn-off record to EXIT at every start.
`third_party/siesexit/build/siesexit-dump <flash.bin> <EXIT address> a|c --kind 0x89` (`make -C
third_party/siesexit build/siesexit-dump`) lists EXIT the way the stock's Exit Info does.

- A RAM boot has no crash writer: its panic report is lost (`crash: report kept in SRAM (no crash
  writer in a RAM boot), stopped`); read the dump on the serial console.
- Nor have the SGOLD images (`… (no crash writer on SGOLD), stopped`): FW89 doesn't write their
  stock's EXIT log. An assertion's report still reaches `crash-<n>.log`.
- An assertion in an ordinary thread (`DEBUGASSERT`, `assert`, `hal_panic`) ends its task
  (`fw89_main`, with every service thread); the `logs` thread still writes `crash-<n>.log` within a
  second, then the watchdog switches the phone off.

`test/emu/logs_test.py` checks that the phone stops, and after two power cycles that
`crash-1.log` and `crash-2.log` exist.

## Key-to-screen latency

Every `ui-stats: key` line on the console (in `dmesg.log` only from 300 ms) ends with `queued X ms`,
the key's wait from its scan to the UI reading it.

Debug builds also print one line with the STM times (ms) of each step after Right or Left in Music's
Now playing, and after a gapless change to the next track (`platform/lagtrace.h`), from the key's
arrival at the UI thread (`auto`: from mediad's receipt of audiod's END) to the frame on the panel:

```
lag: next key 0.0 call 0.0 mediad 0.0 now_sent 0.3 reply 0.4 now_in 0.4 song 0.6 cover - update 1.0 draw 80.5 flushed 90.9 open 90.1 preload 378.9 playing 90.1 ring 359.3 ms rebuilds 0 frames 1
```

`call`/`reply`: the app's `fw89_media_next()`; `mediad`, `now_sent`: mediad took the request and
published the NOW event; `now_in`: the UI got it; `song`, `cover`: the reads of the index and the
thumbnail pack; `update`: Music changed the screen; `draw`, `flushed`: the first and the last area
of the next frame left for the panel; `open`, `preload`: mediad's two audiod opens returned;
`playing`: the UI got audiod's PLAYING state of the new track; `ring`: audiod's decoder found its
PCM ring full the first time. `rebuilds` counts full rebuilds of the screen, `frames` the frames
sent after the update. A step that didn't happen within 3 s is `-`. `test/emu/player_test.py
--only lag` checks the line.
