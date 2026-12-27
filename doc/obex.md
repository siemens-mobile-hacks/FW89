# PC file access over the data cable (OBEX)

FW89 answers a PC on the data cable the way a Siemens phone does: AT commands, then the Siemens
"FlexMem" OBEX file service, so that the PC tools made for the stock phones (sieobex,
node-sie-serial, obexftp, SiMoCo and the like) can browse, read and write the phone's files.
Everything below was measured on the stock EL71v45 and S75v40 in the emulator (pmb887x-emu) unless
it says otherwise.

| Part | Where |
|---|---|
| OBEX packets, the FlexMem server, BFB framing, the AT interpreter and mode switches | lib/obex (POSIX only, host-tested by test/host/lib/test_obex.c) |
| The port, termios, the console's log, the debug console's lines, the last failure | services/obexd |
| When a PC has the port to itself | services/obexd/src/session.c, host-tested by test/host/lib/test_obexd_session.c |
| The console gate (`platform_console_mute()`) | platform/include/platform/console.h, os/nuttx/arch/pmb887x/pmb887x_serial.c, os/nuttx/boards/pmb887x/src/fw89_syslog.c |
| Emulator test with sieobex, also against the stock firmware | test/emu/obex_test.py |
| Emulator test of whole sessions on a phone in use, with sleep allowed and keys pressed | test/emu/obex_session_test.py |
| The port's speed (`AT+IPR`, the BFB speed frame, the fallbacks) | lib/obex (the link), services/obexd (termios, the cable), os/nuttx/arch/pmb887x/pmb887x_serial.c (TCSETS), hal/src/usart; test/emu/obex_speed_test.py |

## Transport

The cable's serial port only (USART0, the debug console's port), at 115200 baud from the start; a
PC tool can ask for a faster speed for its session ([Speed](#speed)). Over Bluetooth the same
server (lib/obex) runs in services/bluetooth as a File Transfer server with its own rules
([bluetooth.md](bluetooth.md#pc-services)). IrDA is not covered: FW89 has no driver for it.

## One port, three users

The UART is shared by the debug console, the system's log and a PC tool:

- **/dev/ttyS0 is the port, /dev/console a gate in front of it** (`CONFIG_PMB887X_CONSOLE_GATE`,
  set in FW89's configs, not in NSH's). stdio writes through the gate; while it is muted the
  output is dropped. syslog (hal_log, NuttX's messages) writes /dev/ttyS0 itself between
  `platform_console_begin()` and `_end()`, which honour the mute: a second file layer under every line overflowed the small kernel
  threads that log (the watchdog's 1 KiB stack). Panic and early boot output (`up_putc`) bypass
  both.
- **obexd reads every byte.** At start (fw89_main, after the services) it switches the port to raw
  input (no ICANON, ECHO, ISIG, ICRNL) and feeds lib/obex's link. The link echoes and edits the
  line itself (printable ASCII echoed, backspace) and decides per line:
  - a line starting with `AT` (after any non-alphanumeric bytes, as obexftp's `FF 00 08 CB ATZ`
    probe sends) is an AT command and answered on the port;
  - any other line goes to the debug command loop (debug builds, `obexd_readline()` in
    services/init/src/debug_cmd.c) or is dropped (release builds, obexd's own thread).
- **The log is muted** from the first AT command until 10 s after the last one, and for the whole of
  an OBEX session; a console line unmutes it at once. The mute starts as soon as a line is known to
  be an AT command (`obex_link_at_coming()`), before its echo. If a UART read ends after the initial
  `A`, the log is muted provisionally for up to 100 ms. A following `T` confirms the command and any
  other letter cancels the provisional mute. What the console wrote before and hasn't sent yet is
  dropped from the port with the first command (`platform_console_flush()`), so a tool's dialogue
  sees only its answers. A person typing `fw89 ...` sees the log as before. The log file and
  `fw89 dmesg` have every line.
- **The phone stays awake for the PC.** The SCCU sleep stops the UART's clock: characters that arrive
  then are lost and one being sent is cut ([sleep.md](sleep.md)). From the first AT command until the
  mute ends obexd holds the `serial` CPU request, which rules the sleep out and keeps the waits at
  52 MHz or more, whatever the connector's lines say. An OBEX session that has been silent for a
  minute lets go of it until its next request. Outside a dialogue a character received within the last
  two seconds or output still being sent holds the sleep off (`short_uart` in `fw89 sleep`).
- **USB waits for a second of silence** instead of 200 ms while a PC has the port (`obexd_session()`)
  before it takes the line for a USB cable's or, on phones other than the S75, asks: the question
  pulls AC_TX low for 10 ms ([usb.md](usb.md)). It is asked once for each cable.
- **One log line for each dialogue**, when the console returns:
  `obex: port free after 24350 ms, lines=1f/1f rx=39081 tx=30957 overrun=0 framing=0 sleeps=0`. `lines`
  are the connector's at the start and now (bits RX 1, CTS 2, RTS 4, DCD 8, TX 10), `rx` and `tx` the
  characters, `overrun` and `framing` the USART's error flags seen (each stands for one character or
  more), `sleeps` the SCCU sleeps, which must be 0.
- **Output:** in AT mode LF becomes CR LF on the way out (OPOST, ONLCR), so the link's CR LF is
  written as LF; in OBEX mode OPOST is off and the bytes go out untouched.
- **The receive buffer holds a whole OBEX request** (`CONFIG_UART0_RXBUFSIZE=9216`): with
  NuttX's 256-byte default an 8 KiB PUT loses bytes whenever obexd is held off for 22 ms.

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

**Stray characters.** A cable plugged in, a cut character or a break reads as 00 or noise. In OBEX mode
a request must start with a byte that can be one's opcode, which 00 can't. With no session open, a
CONNECT, DISCONNECT or ABORT after 200 ms of silence starts afresh, whatever came before it: read as
the body of a request that noise had begun, a CONNECT would get no answer.

## Speed

The stock phones start the port autobauding (`AT+IPR?` is 0) and take a fixed speed from
`AT+IPR=<n>`; FW89 starts at 115200 and takes the same command with the same answers, and offers
faster speeds than any stock firmware has. Stock facts: [hw/usart-speed.md](hw/usart-speed.md).

| Client sends | Stock | FW89 |
|---|---|---|
| `AT+IPR=?` | NewSGold (EL71, E71, S75, S68): `+IPR: (0,1200,2400,4800,9600,19200,38400,57600,115200,200000,230400,400000,460800,526600,614400,737300,812500,921600)`; SGOLD (S65, S66, CX70): the same up to 460800 | on both families the NewSGold list, then 1228800, 1500000, 1625000, 2000000, 3000000 and 3250000 less any speed the USART can't make within 1 % (none at FW89's clock, table below) |
| `AT+IPR?` | `+IPR: 0` after start, then the speed set | same |
| `AT+IPR=<n>`, n listed | OK at the old speed; the new speed about 44 ms after the answer has left | OK at the old speed; the new speed 40 ms after the answer has drained |
| `AT+IPR=<n>`, n not listed (12345, 1000000; anything above 921600; 921600 on SGOLD) | ERROR | ERROR for what FW89 doesn't list (12345, 1000000, 1600000) |
| `AT+IPR=` / `AT+IPR=0` | OK, nothing changes / autobauding again | OK, nothing changes / 115200 |
| `ATZ`, `AT&F` | keep the speed | same |
| `AT^SQWE=0` from mode 2 (after start or a cable change) | autobauding again | 115200 |
| `AT^SQWE=0` from mode 0 (after `+++`) | keeps the speed | same |
| `+++` out of OBEX | autobauding, `^SQWE: 0` | 115200, `^SQWE: 0` |
| The cable out and in | autobauding, `^SQWE: 2` | 115200, `^SQWE: 2` (SGOLD2 images; the SGOLD images read no accessory lines yet, [sgold-parity.md](sgold-parity.md) P12) |
| A restart | autobauding: the speed isn't kept | 115200 |
| Input that makes no sense at the new speed | stays at that speed, deaf, until the cable is replugged or the phone restarts | 115200 within 3 s, `+IPR: 0` |
| BFB speed frame `C0 <decimal> <check>`, in BFB mode | none: `AT^SBFB=1` is BFC mode on the stock | a code within 1 % of a listed speed (node-sie-serial sends 230000 and 460000): `CC` and the request repeated, then that speed; else `CF` |

**Making sense** at a speed other than 115200 is an AT line, a printable console line, a BFB frame
or an OBEX request the server doesn't answer with C0 (Bad Request) or D1 (Not Implemented). The
3 s run from the first byte after the switch, and later from the first byte after the last input
that made sense. While an OBEX request within the max packet arrives, the time its length takes at
that speed is added (8.5 s for a full packet at 9600), so noise that looks like one can hold the
speed that much longer. A quiet port keeps its speed, so an idle sieobex session isn't cut, while a
tool that starts over at 115200 (as sieobex does after a crash) gets the port back.
`AT+IPR=460800;^SQWE=3` in one line needs an OBEX request the server takes: CONNECT does.

**Dividers.** FW89 clocks USART0 from FPI1 (52 MHz, RMC 1; the stock uses RMC 2, 26 MHz) and
computes BG and FDV for each speed (`hal_usart0_set_baud`, written between characters once the
transmitter has drained). The NuttX driver refuses a speed more than 2 % off (TCSETS EINVAL).

| Speed | BG | FDV | Rate | Error |
|---|---|---|---|---|
| 1200 | 2707 | 0 (512) | 1200 | 0 |
| 2400 | 1353 | 0 (512) | 2400 | 0 |
| 4800 | 676 | 0 (512) | 4800 | 0 |
| 9600 | 337 | 0x1FF | 9596 | −0.04 % |
| 19200 | 168 | 0x1FF | 19193 | −0.04 % |
| 38400 | 83 | 0x1FC | 38388 | −0.03 % |
| 57600 | 55 | 0x1FC | 57582 | −0.03 % |
| 115200 | 27 | 0x1FC | 115164 | −0.03 % |
| 200000 | 15 | 0x1F8 | 199951 | −0.02 % |
| 230400 | 13 | 0x1FC | 230329 | −0.03 % |
| 400000 | 7 | 0x1F8 | 399902 | −0.02 % |
| 460800 | 6 | 0x1FC | 460658 | −0.03 % |
| 526600 | 5 | 0x1F2 | 526855 | +0.05 % |
| 614400 | 4 | 0x1E4 | 614453 | +0.01 % |
| 737300 | 3 | 0x1D1 | 737915 | +0.08 % |
| 812500 | 3 | 0 (512) | 812500 | 0 |
| 921600 | 2 | 0x1B4 | 922526 | +0.10 % |
| 1228800 | 1 | 0x183 | 1228271 | −0.04 % |
| 1500000 | 1 | 0x1D9 | 1501220 | +0.08 % |
| 1625000 | 1 | 0 (512) | 1625000 | 0 |
| 2000000 | 0 | 0x13B | 1999511 | −0.02 % |
| 3000000 | 0 | 0x1D9 | 3002441 | +0.08 % |
| 3250000 | 0 | 0 (512) | 3250000 | 0 |

The speeds above 921600 are the ones USB serial adapters make: an FT232R makes 1500000, 2000000
and 3000000 exactly, a PL2303 1228800 and 1625000 (the owner's EL71 cable ran 1625000), and a
CP2102 stops at 921600 ([hw/usart-speed.md](hw/usart-speed.md) facts 26-27). Whether FW89's
receive path keeps up at 2 and 3 MBd on a real phone is open: the emulator doesn't pace the host's
side, and a client that loses bytes there steps down (sieobex does).

**Transfers in the emulator** (256 KiB, push / pull, host clock; the emulator paces the phone's
side at the programmed speed): FW89 EL71 29.6 / 23.1 s at 115200, 10.8 / 3.1 s at 921600; FW89
S66 59.5 / 23.3 s at 115200, 34.9 / 6.1 s at 460800 (pushes wait for the flash). The stock EL71v45:
24.0 / 23.1 s at 115200, 7.0 / 6.0 s at 460800, 4.5 / 3.1 s at 921600. With sieobex's
tests/hw scripts on the emulator: FW89 EL71 23.3 / 23.1 s at 115200, 3.4 / 3.1 s at 921600,
1.7 / 1.4 s at 3250000; FW89 S66 24.8 / 23.2 s, 4.5 / 3.2 s, 3.6 / 1.3 s.

## Folders

| OBEX root folder | FW89 | Listed when |
|---|---|---|
| Data | /data | always |
| Cache | /cache | mounted |
| Config | /config | mounted |
| Apps | /app, read-only: bin and lib, the installed programs (.elf) and libraries (.so); packages, every installed package as a .pkg89 that installs again; share, the packages' files | the apps area is mounted |
| MMCard | /card | a card is mounted (storaged) |

The root lists them in this order ([the drives' order](ui/README.md#drives)); clients go by the names. The
stock lists Cache, Config and Data always, and MMCard last when a card is in. Root entries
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
| ABORT | A0, the transfer ends. With the FlexMem target a PUT keeps what was written; with the folder browsing (FBS) target the unfinished file is removed, also on DISCONNECT and a lost connection (stock: A0680C74). A PUT with another NAME and no ABORT ends the open one the same way |
| SETPATH | down, up (flag 0x01), root (empty name), mkdir (flags without 0x02; an existing folder is entered). Missing folder C4; mkdir in the root C4. |
| GET listing | `x-obex/folder-listing`: 90 + LENGTH + BODY, then A0 with an empty END-OF-BODY. A listing longer than the server's buffer (64 KiB, about 450 files; 128 KiB over Bluetooth) goes out in parts and has no LENGTH |
| GET file | A0 + LENGTH + END-OF-BODY when it fits, else 90 packets of 8192 bytes of body. Offset parameter (0x37) starts later. Missing file C4, a folder C3. |
| GET with a checksum parameter (0x39, the number of bytes from the file's start) | A0 with CRC-16/X.25 in the same parameter; missing file C4; a length other than 4 C0 ([hw/obex-stock.md](hw/obex-stock.md) facts 4 to 6) |
| GET without headers | A0 |
| GET of another type | C3 |
| PUT | creates or replaces; TIME ignored (the file gets the time of the PUT); an empty END-OF-BODY makes an empty file. No NAME: C3. A PUT whose write fails (E0 or any other error) removes what it wrote, so nothing cut short looks like a whole file (the stock removes it for folder browsing and keeps it for FlexMem: A0681054, A0718EBC) |
| Delete (PUT-final, NAME, no body) | file or empty folder A0; missing C4; non-empty folder CC; Data, Cache, Config, MMCard C4 |
| PUT with any other parameter, or one that is cut short | C4, and no file is written or deleted, with a body or without ([hw/obex-stock.md](hw/obex-stock.md) facts 2, 3) |
| Move/copy (0x34 "move"/"copy", 0x35, 0x36) | absolute paths only (`/Data/...`, else C4); target exists C3; missing source C4; folders move; copy copies files, a folder is C3; across volumes a move copies and deletes |
| Attributes (0x38) | The user's and the group's permissions as a listing has them, each in quotes: `"RWD""R"`, the group's may be missing. No W is read-only, no R hidden, no D system; the group's R is the archive bit, ignored. A0 only if the file then has what was asked for. So `"RD"` protects a file on `/data` and `"RWD"` lifts that; on the card a change of the mark gives C4, as FW89 can't set it there. No R or no D gives C4 too, as FW89 has no hidden or system files, and so does a parameter that can't be read |
| Names | UTF-16; `:` `/` `\` `..`, a path over 511 bytes and a name the file system refuses as too long C4 |

FW89 writes every BODY and END-OF-BODY fragment of a PUT in packet order. LENGTH is
optional. When supplied, it applies to the whole file. An overrun or a final byte count
that differs from LENGTH returns C0 (Bad Request). A malformed first packet leaves an
existing file untouched. A mismatch during an upload removes the partial file.

**Replacing a file.** With a LENGTH the new version is written as `FW89BT.TMP` (or `FW89BT01.TMP`…)
beside the old one, which keeps its content until the final packet; a power cut or a failed write
leaves it whole. The old version then becomes `FW89BT.BAK.<name>` for the moment of the rename. If
the power goes just then, the next listing of the folder in a session that may write puts it back,
or removes it when the new version is there. If the name is too long for that prefix, the backup is
`FW89BTnn.BAK` and stays until it is renamed by hand. A FlexMem PUT that is abandoned still leaves the
received part under the name; one over folder browsing leaves the old version. Without a LENGTH the server can't tell whether both versions fit, and
writes over the old file directly. A `FW89BT.TMP` left by a power cut stays until it is deleted.

Errors map: ENOENT, ENOTDIR, ENAMETOOLONG, EINVAL, EILSEQ → C4; ENOTEMPTY → CC; EEXIST, EACCES,
EPERM, EROFS, EISDIR, EBUSY, EXDEV → C3; ENOSPC, EFBIG → E0 (Database full); anything else D0.
ENOMEM from writing a file (a PUT, or the copy of a move or copy between volumes) is E0 as well:
sieffs reports a volume without room that way. The server's own allocations failing stay D0. A PUT
with a LENGTH header larger than the target volume's free space (`statfs`'s `f_bavail` × `f_bsize`)
is answered E0 before the file is made, so no partial file is left; one without LENGTH that runs out
of room part-way is answered E0 and its file removed. A packet whose length doesn't match what
arrived is C0; one longer than the max packet is read to its end and answered CD. A packet that
stops arriving is dropped after 5 s.

**When a request fails** on the file system (an errno, or a file that ended early), obexd keeps
the operation, the path and the errno. The log is muted during the session, so the line comes when
it is unmuted (a console line, or 10 s after the last AT command):

```
obex: PUT /data/x failed: EIO (Internal Server Error)
```

The operation is GET, LIST, PUT, DELETE, MKDIR, SETPATH, MOVE, COPY or RESTORE (putting back an old
version that a power cut left as a `.BAK`); then the file system's
path, the errno's name (`no errno` when none says why) and the response's name in the OBEX
specification. A client's expected misses (a file or folder that isn't there) are not failures.
`fw89 obex last` on the debug console prints the last one again (`fw89: obex last none` before
any).

**AT commands:** `AT`, `ATE0/1`, `ATQ`, `ATV0/1`, `ATZ`, `AT&F`, `ATI`, `ATS…`, `AT+CGMI`/`+GMI`
(SIEMENS), `AT+CGMM`/`+GMM` (the phone's own model: tools pick the protocol by it), `AT+CGMR`
(FW89), `AT+CGSN` (ERROR: FW89 doesn't hand out the IMEI), `AT+CMEE`, `AT+CSCS`, `AT^SIFS`
(`^SIFS: WIRE`), `^SQWE`, `^SBFB`, `+IPR` ([Speed](#speed)); several in one line with `;`.
Everything else is ERROR.
The telephony side's AT commands (dialling, SMS, phone book) are not served.

## Compared with the stock firmware

The same sieobex run (test/emu/obex_test.py, `--stock` for the stock firmware) passes on both:
connect, status, ls, push of a tree (mkdir on the way), ls -l, pull and compare, rm refused for
a missing file and for a folder without -r, rm -r, a file to and from the card.

| | Stock EL71v45 / S75v40 | FW89 |
|---|---|---|
| Root folders | Cache, Config, Data (MMCard with a card) | Data, Cache, Config, Apps (MMCard with a card) |
| Capacity | its own byte count (EL71 Data 16.8 MB, S75 25.8 MB) | `statfs` of /data in KiB |
| Push speed, emulator | 10.9 KB/s | 11.1 KB/s |
| After a speed the cable can't carry | deaf until a cable change or a restart | 115200 again within 3 s |
| Hidden folders (Data/System) | `user-perm="WD"` | `RWD`: sieffs doesn't expose the hidden attribute |
| Names with `& < > " '` | written raw into the XML | escaped (`&amp;` …): the listing stays well-formed |
| GET with an offset past the end | negative LENGTH, endless 90 packets | an empty file |
| PUT of a file into the root | A0, the file lands in Data/Misc | C3 |
| `AT^SBFB=1` | BFC mode | BFB OBEX |
| `AT^SQWE=1` | BFC mode | ERROR |
| A letter in OBEX mode without a session | start of a packet | back to AT |
| Printable garbage before `AT` (`+++AT`) | not echoed | echoed |
| PUT with a type `x-obex/…` | C3 for `x-obex/object-profile` | C3 for all of them |
| PUT-final without a body but with a LENGTH above 0 | deletes the file | C0 |
| PUT with an empty or an unknown parameter | ignores it, so it writes or deletes the file | C4 |
| Attributes parameter | sets read-only, hidden, system | C4 for what the file system can't keep |
| CONNECT with an unknown target | not tried on the stock | C3 |
| A PUT abandoned midway (DISCONNECT or the cable gone before the final packet) | the partial file stays (seen by the owner) | the same: the partial file stays, listed with the bytes received |

## Tests

```
cmake -S test/host -B build/host && cmake --build build/host --target test_obex
ctest --test-dir build/host -R lib.test_obex --output-on-failure
test/emu/obex_test.py --board el71              # FW89 (builds the debug image)
test/emu/obex_test.py --board el71 --stock      # the sieobex step on the stock firmware
test/emu/obex_session_test.py --board el71|s75  # whole sessions on a phone in use
FW89_SIEOBEX=<sieobex with speed negotiation> test/emu/obex_speed_test.py --board el71|s66
```

test_obex covers the packet reader on truncated and inconsistent headers, UTF-16 names (bad
surrogates, embedded NUL), BFB framing (CRC-16/X.25 check value 0x906E, resync after noise, a bad
CRC, an oversize packet), the server over a temporary directory (every row of the operations
table above with the stock's response codes, a 255-byte peer), the link (the stock's AT echo and
answers, obexftp's probe, node-sie-serial's handshake, raw OBEX byte by byte, the escape's
timing, BFB ping, speed, acknowledgement, resend and leave; `AT+IPR` and the BFB speed frame with
the switch after the answer and every fallback) and 20,000 random requests and 3,000
random input bursts in every mode under ASan and UBSan. sieobex is the owner's client
(`$FW89_SIEOBEX`, default /workspace/sieobex); the emulator tests need Node.js.
obex_speed_test talks through the bridge's `serial-io.sock`, which, unlike the pty, lets sieobex
set DTR and so negotiate: AT+IPR's list, the fallback after silence, a session at the fastest
speed left with `+++`, the cable out and in (el71), and sieobex at 115200 and negotiated. The
emulator ignores the host side's speed (emu-gaps 2026-12-18-host-serial-speed-not-modelled.md),
so a wrong speed can't be made there: the fallback is tested with silence and in test_obex.

obex_session_test sends node-sie-serial's steps with its pauses, with GSM off and keys pressed all the
time, and takes only the exact bytes for an answer. It checks the phone's own line for `sleeps=0`, that
the keys' lines are on the port before and after, and a new session after a client that left in the
middle of a PUT. The emulator holds the PC's characters while the UART has no clock instead of losing
them ([emu-gaps](emu-gaps/2026-12-26-serial-input-waits-for-the-clock.md)), hence the count of sleeps.

## On the phone

With a debug or release image on the EL71 or S75, the data cable on a PC, 115200 baud:

1. `sieobex connect /dev/ttyUSB0`, then `sieobex status`: SIEMENS EL71 (or S75), capacity and
   free space of /data.
2. `sieobex ls /`, `sieobex ls /Data`, with a card `sieobex ls /MMCard`.
3. `sieobex push somefolder /Data/obextest`, `sieobex pull /Data/obextest back`, compare,
   `sieobex rm -r /Data/obextest`.
4. `sieobex disconnect` (the real cable sets DTR, so sieobex sends `+++`), then type `fw89 fs ls
   /data` in a terminal on the same port (debug image): it answers, and the log is back.
5. Speed: `sieobex connect /dev/ttyUSB0` with a sieobex that negotiates; `sieobex status` shows
   `(3250000 baud, negotiated from 115200)`, or a lower speed the adapter takes (3000000 on an
   FT232R). A push and pull of a few MB compare equal. In a terminal at 115200, `AT+IPR=3250000`
   and then typing: 115200 is back within 3 s. sieobex's `tests/hw/fw89-el71.sh` and
   `fw89-s66.sh` do all of this and write a report.
6. A web page's file explorer or sieobex while keys are pressed, with music playing, and after the
   screen has been off for a few minutes: it connects at the first try. Ten seconds after the
   disconnect the log has `obex: port free after ...` with `sleeps=0`. If a session fails, that line
   says why: `sleeps` above 0 is the phone's fault, `framing` the line's or the speed's, `overrun` a
   phone too busy to read, and `lines` is the cable's code
   ([hw/accessory.md](hw/accessory.md) facts 2, 3, 8).

## Open

- **Matching stock capacity byte for byte** would require exposing `sieffs_obex_space` through
  the NuttX adapter and a platform call. The host tool's `obex-info` provides that figure for
  comparison.
- **Hidden and system attributes** of sieffs files aren't reported, so `WD` folders read as `RWD`.
- **IrDA**: no driver. **USB** carries no OBEX.
- **An S75 with a cable that reads as a headset** (0xBB and 0x99, [hw/accessory.md](hw/accessory.md)
  fact 11) can sleep before a PC's first AT command and lose it. A key press wakes the phone.
- **The S68's max packet** is the EL71's until a stock S68 is measured.
