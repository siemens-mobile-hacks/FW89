# PC file access over the data cable (OBEX)

FW89 answers a PC on the data cable the way a Siemens phone does: AT commands, then the Siemens
"FlexMem" OBEX file service, so that the PC tools made for the stock phones (sieobex,
node-sie-serial, obexftp, SiMoCo and the like) can browse, read and write the phone's files.
Decision: [D71](decisions.md). Everything below was measured on the stock EL71v45 and S75v40 in
the emulator (pmb887x-emu) unless it says otherwise.

| Part | Where |
|---|---|
| OBEX packets, the FlexMem server, BFB framing, the AT interpreter and mode switches | lib/obex (POSIX only, host-tested by test/host/lib/test_obex.c) |
| The port, termios, the console's log, the debug console's lines, the last failure | services/obexd |
| The console gate (`platform_console_mute()`) | platform/include/platform/console.h, os/nuttx/arch/pmb887x/pmb887x_serial.c, os/nuttx/boards/pmb887x/src/fw89_syslog.c |
| Emulator test with sieobex, also against the stock firmware | test/emu/obex_test.py |

## Transport

The cable's serial port only (USART0, 115200 baud, the debug console's port). Bluetooth and IrDA
are not covered: FW89 has neither driver.

## One port, three users

The UART is shared by the debug console, the system's log and a PC tool:

- **/dev/ttyS0 is the port, /dev/console a gate in front of it** (`CONFIG_PMB887X_CONSOLE_GATE`,
  set in FW89's configs, not in NSH's). stdio writes through the gate; while it is muted the
  output is dropped. syslog (hal_log, NuttX's messages) writes /dev/ttyS0 itself and checks
  `platform_console_muted()`: a second file layer under every line overflowed the small kernel
  threads that log (the watchdog's 1 KiB stack). Panic and early boot output (`up_putc`) bypass
  both.
- **obexd reads every byte.** At start (fw89_main, after the services) it switches the port to raw
  input (no ICANON, ECHO, ISIG, ICRNL) and feeds lib/obex's link. The link echoes and edits the
  line itself (printable ASCII echoed, backspace) and decides per line:
  - a line starting with `AT` (after any non-alphanumeric bytes, as obexftp's `FF 00 08 CB ATZ`
    probe sends) is an AT command and answered on the port;
  - any other line goes to the debug command loop (debug builds, `obexd_readline()` in
    services/init/src/debug_cmd.c) or is dropped (release builds, obexd's own thread).
- **The log is muted** from the first AT command until 10 s after the last one, and for the whole
  of an OBEX session; a console line unmutes it at once. The mute starts as soon as a line is
  known to be an AT command (`obex_link_at_coming()`), before its echo: muted only after the
  answer, the first command's echo and answer had the log between them (the Osmocom stack's
  layer23 lines at start, which go to stderr, so through the gate, from a thread above obexd's
  priority). A tool's dialogue therefore sees only its
  answers, and a person typing `fw89 ...` sees the log as before.
- **Output:** in AT mode LF becomes CR LF on the way out (OPOST, ONLCR), so the link's CR LF is
  written as LF; in OBEX mode OPOST is off and the bytes go out untouched.
- **The receive buffer holds a whole OBEX request** (`CONFIG_UART0_RXBUFSIZE=9216`): with the
  256-byte default an 8 KiB PUT lost bytes whenever obexd was held off for 22 ms, and sieobex
  waited 15 s for an answer that never came.

The boot loader's use of the port is untouched: obexd starts long after the bootcore and the
RAM-boot loader have finished with it. The emulator tests that drive the console (`emu.py serial
--send 'fw89 ...\r'`) work as before: their lines are not AT commands.

## Entering and leaving OBEX

| Client sends | Stock | FW89 |
|---|---|---|
| `AT^SQWE=3` | OK, raw OBEX on the port | same |
| `AT^SQWE=0` | OK | same |
| `AT^SQWE?` / `=?` | `^SQWE: 2` / `^SQWE: (0-3,5)` | same |
| `AT^SBFB=?` / `?` | `^SBFB: (0-3,5)` / `^SBFB: 0` | same |
| `AT^SBFB=1` | OK, then BFC mode (neither AT nor BFB answers; only a restart got the emulated phone back) | OK, then **BFB**: OBEX in BFB frames (siefs, older obexftp), `at^sbfb=0` in an AT frame back to AT |
| `AT^SQWE=1` | OK, then BFC mode | ERROR |
| `+++` with ≥1 s silence before and after, in OBEX mode | back to AT, even inside a packet | same (guard 1 s) |
| OBEX DISCONNECT | A0, stays in OBEX mode | same |
| `AT` in OBEX mode, no session open | taken as the start of a packet of 0x540D bytes | **back to AT**, the line answered |
| No traffic for minutes | stays in OBEX mode | same |

node-sie-serial (sieobex) leaves with `+++` only when it can set DTR; on the emulator's pty it
can't, so it leaves the phone in OBEX mode. On the stock phone the next AT command is then lost
in a packet; on FW89 the next console line or AT command takes the port back (the row above).
A letter can't start an OBEX request, and with no session open no packet is expected.

## Folders

| OBEX root folder | FW89 | Listed when |
|---|---|---|
| Data | /data | always |
| Cache | /cache | mounted (RAM boot: the phone's FFS_1, D68) |
| Config | /config | mounted (RAM boot: FFS_2) |
| MMCard | /card | a card is mounted (storaged) |
| Apps | /app, read-only: the installed packages as .elf and .pkg89 files (D111) | the apps area is mounted |

The stock lists Cache, Config and Data always, and MMCard last when a card is in. Root entries
are `modified="19970101T000000" user-perm="W"` with `group-perm="W"` (MMCard: `"RW"`). Folders
below are `user-perm="RWD" group-perm=""`, files `RWD` (read-only files `RD`) with `group-perm=""`,
on the card `"R"`. Times are the phone's local time. Lines end in CR LF, entries in `" />`.

**Capacity and free space** (application parameter 0x32): `32 01 01` / `32 01 02` ask about Data;
the partitioned form (`32 len kind len "\Name"` in UTF-16) asks about that root folder, and a name
without a backslash or an unknown one about Data, as on the stock. A root that isn't mounted
answers 0 and FFFFFFFF, as the stock does for `\MMCard` without a card. FW89 counts through
`statfs()` using f_blocks × f_bsize and f_bavail × f_bsize. On sieffs these estimate writable
file data after the driver's reserves and per-piece costs, rounded down to whole KiB. The
stock firmware uses its own reserve and reports bytes (EL71 Data 17,573,880).

## Operations

| Operation | Behaviour (stock and FW89) |
|---|---|
| CONNECT | FlexMem target: A0, version 10, max packet EL71 0x200B / S75 0x2010 (S68 as EL71), Connection-Id 0x400 + 0x10000 per session left open, WHO = target. FBS and IRMC-SYNC targets are accepted the same way; no target: A0 without id or WHO. |
| Before CONNECT | C3 (Forbidden) for SETPATH, GET, PUT |
| Unknown opcode | D1 |
| ABORT | A0, the transfer ends; a PUT keeps what was written |
| SETPATH | down, up (flag 0x01), root (empty name), mkdir (flags without 0x02; an existing folder is entered). Missing folder C4; mkdir in the root C4. |
| GET listing | `x-obex/folder-listing`: 90 + LENGTH + BODY, then A0 with an empty END-OF-BODY |
| GET file | A0 + LENGTH + END-OF-BODY when it fits, else 90 packets of 8192 bytes of body. Offset parameter (0x37) starts later. Missing file C4, a folder C3. |
| GET without headers | A0 |
| GET of another type | C3 |
| PUT | creates or replaces; TIME ignored (the file gets the time of the PUT); an empty END-OF-BODY makes an empty file. No NAME: C3. A PUT whose write fails (E0 or any other error) removes what it wrote, so nothing cut short looks like a whole file; an ABORT keeps it (FW89's rule, 2026-12-11: the stock's for a failed write is not known) |
| Delete (PUT-final, NAME, no body) | file or empty folder A0; missing C4; non-empty folder CC; Data, Cache, Config, MMCard C4 |
| Move/copy (0x34 "move"/"copy", 0x35, 0x36) | absolute paths only (`/Data/...`, else C4); target exists C3; missing source C4; folders move; copy copies files; across volumes a move copies and deletes |
| Attributes (0x38) | A0 when the target exists, no effect |
| Names | UTF-16; `:` `/` `\` `..` and names over 120 characters C4 |

FW89 writes every BODY and END-OF-BODY fragment of a PUT in packet order. LENGTH is
optional. When supplied, it applies to the whole file. An overrun or a final byte count
that differs from LENGTH returns C0 (Bad Request). A malformed first packet leaves an
existing file untouched. A mismatch during an upload removes the partial file.

Errors map: ENOENT, ENOTDIR, ENAMETOOLONG, EINVAL → C4; ENOTEMPTY → CC; EEXIST, EACCES, EPERM,
EROFS, EISDIR, EBUSY → C3; ENOSPC, EFBIG → E0 (Database full); anything else D0. ENOMEM from
writing a file (a PUT, or the copy of a move or copy between volumes) is E0 as well: in a
RAM-boot image the phone's FFS keeps its changes in RAM (D68), and a write past that RAM gets
ENOMEM; the server's own allocations failing stay D0. A PUT with a LENGTH header larger than the
target volume's free space (`statfs`'s `f_bavail` × `f_bsize`, which in a RAM-boot image counts
the RAM left for changes) is answered E0 before the file is made, so no partial file is left; one without LENGTH that runs
out of room part-way is answered E0 and its file removed. A packet whose length doesn't match what arrived is C0; one longer
than the max packet is read to its end and answered CD. A packet that stops arriving is dropped
after 5 s.

**When a request fails** on the file system (an errno, or a file that ended early), obexd keeps
the operation, the path and the errno. The log is muted during the session, so the line comes when
it is unmuted (a console line, or 10 s after the last AT command):

```
obex: PUT /data/x failed: EIO (Internal Server Error)
```

The operation is GET, LIST, PUT, DELETE, MKDIR, SETPATH, MOVE or COPY; then the file system's
path, the errno's name (`no errno` when none says why) and the response's name in the OBEX
specification. A client's expected misses (a file or folder that isn't there) are not failures.
`fw89 obex last` on the debug console prints the last one again (`fw89: obex last none` before
any).

**AT commands:** `AT`, `ATE0/1`, `ATQ`, `ATV0/1`, `ATZ`, `AT&F`, `ATI`, `ATS…`, `AT+CGMI`/`+GMI`
(SIEMENS), `AT+CGMM`/`+GMM` (EL71, S75 or S68: tools pick the protocol by model), `AT+CGMR`
(FW89), `AT+CGSN` (ERROR: FW89 doesn't hand out the IMEI), `AT+CMEE`, `AT+CSCS`, `AT^SIFS`
(`^SIFS: WIRE`), `^SQWE`, `^SBFB`; several in one line with `;`. Everything else is ERROR.
The telephony side's AT commands (dialling, SMS, phone book) are not served.

## Compared with the stock firmware

The same sieobex run (test/emu/obex_test.py, `--stock` for the stock firmware) passes on both:
connect, status, ls, push of a tree (mkdir on the way), ls -l, pull and compare, rm refused for
a missing file and for a folder without -r, rm -r, a file to and from the card.

| | Stock EL71v45 / S75v40 | FW89 |
|---|---|---|
| Root folders | Cache, Config, Data (MMCard with a card) | Data and MMCard (Cache, Config in RAM boot) |
| Capacity | its own byte count (EL71 Data 16.8 MB, S75 25.8 MB) | `statfs` of /data in KiB (before sieffs `ce23537`, flash images reported EL71 36.5 MB and S75 37.0 MB) |
| Push speed, emulator | 10.9 KB/s | 11.1 KB/s |
| Hidden folders (Data/System) | `user-perm="WD"` | `RWD`: sieffs doesn't expose the hidden attribute |
| Names with `& < > " '` | written raw into the XML | escaped (`&amp;` …): the listing stays well-formed |
| GET with an offset past the end | negative LENGTH, endless 90 packets | an empty file |
| PUT of a file into the root | A0, the file lands in Data/Misc | C3 |
| `AT^SBFB=1` | BFC mode | BFB OBEX |
| `AT^SQWE=1` | BFC mode | ERROR |
| A letter in OBEX mode without a session | start of a packet | back to AT |
| Printable garbage before `AT` (`+++AT`) | not echoed | echoed |
| Attributes parameter | sets read-only | accepted, no effect |
| CONNECT with an unknown target | not tried on the stock | C3 |
| A PUT abandoned midway (DISCONNECT or the cable gone before the final packet) | the partial file stays (owner, 2026-12-12) | the same: the partial file stays, listed with the bytes received |

## Tests

```
cmake -S test/host -B build/host && cmake --build build/host --target test_obex
ctest --test-dir build/host -R lib.test_obex --output-on-failure
test/emu/obex_test.py --board el71              # FW89 (builds the debug image)
test/emu/obex_test.py --board el71 --stock      # the sieobex step on the stock firmware
```

test_obex covers the packet reader on truncated and inconsistent headers, UTF-16 names (bad
surrogates, embedded NUL), BFB framing (CRC-16/X.25 check value 0x906E, resync after noise, a bad
CRC, an oversize packet), the server over a temporary directory (every row of the operations
table above with the stock's response codes, a 255-byte peer), the link (the stock's AT echo and
answers, obexftp's probe, node-sie-serial's handshake, raw OBEX byte by byte, the escape's
timing, BFB ping, speed, acknowledgement, resend and leave) and 20,000 random requests and 3,000
random input bursts in every mode under ASan and UBSan. sieobex is the owner's client
(`$FW89_SIEOBEX`, default /workspace/sieobex); the emulator test needs Node.js.

## On the phone

With a debug or release image on the EL71 or S75, the data cable on a PC, 115200 baud:

1. `sieobex connect /dev/ttyUSB0`, then `sieobex status`: SIEMENS EL71 (or S75), capacity and
   free space of /data.
2. `sieobex ls /`, `sieobex ls /Data`, with a card `sieobex ls /MMCard`.
3. `sieobex push somefolder /Data/obextest`, `sieobex pull /Data/obextest back`, compare,
   `sieobex rm -r /Data/obextest`.
4. `sieobex disconnect` (the real cable sets DTR, so sieobex sends `+++`), then type `fw89 fs ls
   /data` in a terminal on the same port (debug image): it answers, and the log is back.

## Open

- **Matching stock capacity byte for byte** would require exposing `sieffs_obex_space` through
  the NuttX adapter and a platform call. The host tool's `obex-info` provides that figure for
  comparison.
- **Hidden and system attributes** of sieffs files aren't reported, so `WD` folders read as `RWD`.
- **Bluetooth, IrDA, USB**: no drivers.
- **The S68's max packet** is the EL71's until a stock S68 is measured.
