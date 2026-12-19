# FW89 code review, 2026-12-17

A full review of the tree at `232fa55d`, with the uncommitted changes in the working tree
(`tools/fw89.py`, `tools/kit.py`, three test files, `doc/development.md`) marked "(uncommitted)".
Nothing in FW89 was built, run in the emulator or modified. Every finding marked *verified by
reading* was confirmed by reading the cited lines and their callers; the ones marked *reproduced*
were run on the host from copies of FW89's sources, with harnesses under `/workspace/tmp/review-*/`.

Severity: **Critical** = memory corruption reachable from untrusted input or a MIDlet. **High** =
crash, brick risk, wrong flash contents, or a project rule's guarantee that does not hold.
**Medium** = wrong behaviour a user can meet, or a check that passes without checking.

Contents: [Summary](#summary), [Java](#1-java-servicesjava-appsj2me), [HAL, OS port,
platform](#2-hal-os-port-platform), [Boot, flash image, build](#3-boot-flash-image-build),
[DSP and media](#4-dsp-and-media), [Telephony, power, storage, lib](#5-telephony-power-storage-lib),
[UI, apps, SDK](#6-ui-apps-sdk), [Tools, tests, docs](#7-tools-tests-docs),
[Deviations from stock](#8-deviations-from-stock),
[Architecture improvements](#9-architecture-improvements), [What holds](#10-what-holds),
[Coverage](#11-coverage-and-not-verified).

## Summary

One Critical and eight High findings. Three patterns account for most of the memory-safety ones:

1. **An unchecked `snprintf` return value used as the next offset.** `snprintf` returns the length
   it would have written, so `size - n` underflows once the text is too long. It is in
   `services/java/src/vm.c:457` (High) and `sdk/src/tls.c:742` (High), and the same shape without
   a write in `ui/chrome/layer.c:612`.
2. **32-bit overflow in a bounds test.** `services/java/src/keyscan.c:107` (High),
   `midp.c:326`, `midp.c:451`, `midp.c:467` (High), `gfx_kni.c:270` (Medium).
3. **Array parameters taken untyped.** `services/java/src/gfx_kni.c:16` and `midp.c:436`
   (Critical). `m3g_kni.c:50` already does it right.

Beyond Java: the crash flash writer switches the D-cache off without cleaning it (High, hardware
only), and `tools/re/stock_hwid.py --check` compares nothing for any SGOLD2 board (High, a rule
guarantee). No path was found by which the image tool or the firmware writes BCORE, EELITE or
EEFULL.

| # | Sev | Where | Problem | Confidence |
|---|---|---|---|---|
| J1 | Critical | `gfx_kni.c:16`, `midp.c:436` | Untyped native arrays: heap overflow from any MIDlet | verified by reading |
| J2 | High | `keyscan.c:107` | `lookupswitch` count overflows its bounds test | reproduced |
| J3 | High | `vm.c:457` | `report()` overflows a 160-byte stack buffer | reproduced |
| J4 | High | `midp.c:326` | `Native.flush` bounds test overflows | reproduced |
| J5 | High | `midp.c:451`, `:467` | `Native.read`/`write` bounds test overflows | verified by reading |
| J6 | High | `midp.c:409-485`, `FileConn.java` | No file sandbox or permission prompt for MIDlets | verified by reading |
| H1 | High | `cfi_crash.c:62` | Crash flash writer programs stale cache contents | likely (hardware) |
| T1 | High | `tools/re/stock_hwid.py:122` | `--check` is vacuous for every SGOLD2 board | verified (ran the tool) |
| U1 | High | `sdk/src/tls.c:742` | TLS error text overflows `text[200]` | mechanism reproduced |

Fix order: J1 (one helper, applied everywhere), J2, J3, J4, J5, U1 (all a few lines each), then T1,
then H1 before the next real-phone crash-log test.

## 1. Java (services/java, apps/j2me)

The native method tables are sound: every entry of `FW89_NATIVES`, `FW89_MIDI_NATIVES`,
`FW89_GFX_NATIVES` and `FW89_M3G_NATIVES` matches a Java `native` declaration with the same
parameter count. The problems are in what the natives assume about their arguments.

**J1 · Critical · Untyped array parameters in every `fw89.midp.Native` and graphics native.**
`array()` (`gfx_kni.c:16`) and `byte_array()` (`midp.c:436`) take `KNI_GetArrayLength` as the
element count and `SNI_GetRawArrayPointer` as the base, with no class check. `Native` is `public
final` with public natives. `Native.fill(new byte[16], 4, 0, 0, 4, 4, argb)` passes `rect_inside`
(len 16, scan 4) and `gfx_fill` writes 16 ints, 64 bytes, into a 16-byte array; the value and the
offsets are the MIDlet's. The same hole is in every drawing native (blit, blit16, imageCopy,
collide, tiles, line, triangle, arc, text), `pngDecode` (`gfx_kni.c:355-357`: `palette` and `px`
as `byte[]` give 4x over-read and overflow), `flushGame`, `getEvent` (`midp.c:347`), `stat`
(`:577`, 24 bytes into `byte[3]`), `midiStatus` (`:825`) and `jpegDecode` (`:648-657`: `size` as
`byte[2]` gets 8 bytes). `m3g_kni.c:1-5` has the comment "the class is public, so a MIDlet could
call it with anything" and checks with `KNI_FindClass` + `KNI_IsInstanceOf`.
*Fix:* one `typed()` helper as in `m3g_kni.c:50`, used for every array and String parameter in
`midp.c` and `gfx_kni.c`; a host test that calls each native with a `byte[]`.

**J2 · High · `keyscan.c:107`: `lookupswitch` count overflow.** `p + 8 + 8 * (uint32_t)n > len`
wraps: with `n = 0x20000000` the product is 0, the test passes, and the loop reads n entries.
ASan: `heap-buffer-overflow READ` in `be32` (`keyscan.c:37`). A 73-byte stored class in a jar is
enough. `Midp.main` calls `Native.keyScan` before the MIDlet exists, so starting the jar triggers
it; a data abort stops the phone (`vm.c:20-23`).
*Fix:* compute in `int64_t`, cap `n` (tableswitch already caps at 65536), add the case to
`test/host/java/test_keyscan.c`.

**J3 · High · `vm.c:457-464`: `report()` stack overflow.** `n = snprintf(line, 160, "Uncaught
exception: %.*s", …)`; when `n > 160`, `sizeof(line) - (size_t)n` underflows and `line + n` is past
the buffer. ASan: `stack-buffer-overflow WRITE of size 7` with a 200-character class name. The class
name comes from the jar.
*Fix:* clamp `n` to `sizeof(line) - 1` before the second call.

**J4 · High · `midp.c:326` → `frame.c:296-302`: `Native.flush` overflow.** `offset + (h - 1) *
scan + w <= len` is signed 32-bit. `Native.flush(new int[1], 0, 0x800000, 0, 0, 1, 257)` passes
(UBSan), then `java_frame_write` reads `rgb + row * 8388608` and segfaults. Rows that land in
mapped memory are copied to the frame buffer, so heap memory can reach the screen.
*Fix:* compute in `int64_t`, as `rect_inside` does.

**J5 · High · `midp.c:451`, `:467`: `Native.read`/`write` overflow.** `off + len <= alen` with
`off = len = 0x7FFFFFF7` passes, then `read(fd, buf + 0x7FFFFFF7, 0x7FFFFFF7)`.
`com.siemens.mp.io.File.read/write` passes its arguments through (`File.java:310-313`).
*Fix:* `(int64_t)off + len <= alen`.

**J6 · High · No file sandbox or permission prompt.** `midp.c:409-485`, `600-604`,
`fw89/midp/FileConn.java:31-80`, `com/siemens/mp/io/File.java:247-259`. The natives accept any
absolute path; `FileConn` only swaps the root prefix; `..` is rejected for plain Siemens names
only. A MIDlet reads and writes all of `/data` and `/card`: `/data/sms`, `/data/settings`, other
suites' `/data/java/rms/*` and options, and the debug switches `/data/java/hang`, `fatal`,
`nojit`, `jazelle`. `read`, `write`, `seek`, `length`, `truncate` take any descriptor (only
`close` checks ownership, `:489`), so a MIDlet reaches the console and Javad's bus queues
(`lib/bus` uses `mq_open`) and can steal a STOP or KEY message. Stock has
`com.siemens.mp.misc.Security.ConfirmationRequest`; FW89's returns true (`misc/Security.java:121`),
documented only as "allows everything". JSR-75 requires `..` to be refused.
*Fix:* resolve the path in C and refuse anything outside the suite's directory (with `..`
eliminated) unless a decision allows it; track descriptors in `files[]` for every call; write the
model into `doc/java-siemens-api.md` and decisions. **This needs an owner decision** (see §8).

**J7 · Medium · Record stores are not robust to power loss.** `RecordStore.java:144-159`,
`404-421`, `61-88`, `112`. A torn trailing record makes `load()` throw "trailing bytes" and every
later open fail with `RecordStoreException("corrupt")`: the store is lost. `compact()` does
`remove(.db)` then `rename(.tmp, .db)`, so power between the two loses everything; no fsync.
`openRecordStore` releases the `OPEN` lock between the lookup and `addElement`, so two threads get
two descriptors for one file. `listRecordStores()` returns raw names with `.db`. Suites are keyed by
jar basename, so `Game.jar` on the card shares stores with `/data/java/Game.jar`.
*Fix:* truncate an incomplete tail on load; tmp, fsync, rename, fsync the directory; hold the lock
across open.

**J8 · Medium · `gfx_kni.c:270`: `glyph` size overflow.** `(w + 7) >> 3` overflows for `w` near
`INT_MAX`; the test passes and `gfx_glyph` reads `rows[col >> 3]`. *Fix:* cap `w` and `h`.

**J9 · Low · Wrong exception types on untrusted data.** `Loader.java:126` (negative or huge size
gives `NegativeArraySizeException` or `OutOfMemoryError`), `Png.java:41-47` (short IHDR gives
`ArrayIndexOutOfBoundsException`), `Png.java:158` (bit depth 0 gives `ArithmeticException`),
`fw89/midp/Jar.java:300-327`. These should be `IOException`s that the app can show.

Stock deviations in Java are in §8 (D-J1 to D-J3).

## 2. HAL, OS port, platform

**H1 · High · `hal/src/cfi/cfi_crash.c:62-85` (`enter()`): the crash flash writer programs stale
bytes.** The comment says "D-cache cleaned and invalidated, MMU and D-cache off". The code masks
IRQ/FIQ, drains the write buffer (`c7,c14,3`), then clears SCTLR.M|C. Nothing cleans the cache, in
the function or its callers. With C=0 reads come from SDRAM, so anything still dirty is read back
stale: the `struct session` fields, the `out` record, `w[20]` in `platform/logs/exitflash.c`
`x_program()`, and `g_crash` in SRAM filled by `crash_fill` (`os/nuttx/boards/pmb887x/src/
fw89_logs.c`). The verify step compares the flash against the same stale memory, so wrong data can
be written to the EXIT region and pass. `leave()` then invalidates the whole cache, discarding
every other dirty line. `doc/hw/clocks.md` fact 31 records that stock cleans the D-cache before
switching it off. The emulator has no cache model, so no test shows this.
*Fix:* clean+invalidate all sets and ways (`c7,c14,2`, sizes from `c0,c0,1`) before the SCTLR write,
in the same asm block; the same in the RAM-boot `hal_panic` path if it drives flash.

**H2 · Low · `hal/src/usart/bt_uart.c:162` and `hal/src/w2182/w2182_seq.c:477`: two owners of
CLK32K_EN with opposite assumptions.** `hal_bt_open` sets `CGU_CON2.CLK32K_EN` and never clears it;
`w2182_seq_bypass(true)` clears the same bit and the display stays bypassed. On the S75, after the
display is up, Bluetooth has no SLOW_CLK_IN unless `hal_bt_open` has run since; if it has, the
W2182 is clocked while bypassed, which is not the stock's bypass condition (`doc/hw/w2182.md`
facts 26 and 40). The interaction is certain; the harm is not.
*Fix:* a reference-counted `hal_clk32_request/release`, or a note in `w2182.md`.

**H3 · Low · `hal/src/boot/ebu.c:93` (`.flash2_buscon = 0x00522601`, applied `:510`): CS2 stays
writable in flash images.** The stock value leaves the WRITE bit set, while every other window is
write-protected and the RAM-boot entries (`:111`, `:129`, `:149`) use the protected 0x00520600.
The file's comments and `doc/hw/nor-flash.md` describe the flash windows as write-protected. Not a
brick path on its own (flash commands still need the unlock sequence). *Fix:* protect it if the S66
path does not need CS2 writes, or document the exception.

**H4 · Low · `hal/ramboot/main.c`, `hal/uart_probe/main.c` and their CMake files are bsp-style
sources under `hal/`.** Space indentation, `//` comments, bsp headers (`common/lz4/lz4.h`,
`cpu_get_fpi1_freq`). They pass the automated checks only because they are not in the set the
checks scan. They carry SPDX lines. *Fix:* restyle, or note the origin in `THIRD_PARTY.md`.

Small notes, not expanded:

- `hal/src/boot/clock.c:42-50` waits for PLL lock / `SCU_EBUCLCx` READY with no timeout, and
  `sdram_set_mode` polls SDRSTAT the same way. This matches stock; the PMIC watchdog is the
  backstop.
- `hal/src/usart/usart.c:80-86` `hal_usart0_flush` has no timeout; no caller can hit that today.
- `os/nuttx/boards/pmb887x/src/pmb887x_input.c:94-101`: `keys_close` destroys `r->ready` under
  `g_lock` while a reader may be blocked on it. Needs one reader shared by two threads.
- `hal_pmic_key_click` (`hal/src/pmic/pmic_crash_beep.c`) takes three locks for three writes, so an
  audio script can interleave.

Stock comparisons done here (Ghidra, read-only): charge current (`PASIC_SetChargeCurrent`,
A04FB884: clears mask 0x03, sets `0x80|code-1`, code 5 clears 0x80) matches `power_charge_bits`
and `hal_pmic_charge_current`; the stock PMIC watchdog period is 2.2 s (A04D1EE4, constant
0x2191C0) and FW89's 1 s service is recorded in `watchdog.md`.

## 3. Boot, flash image, build

**No path writes BCORE, EELITE or EEFULL.** What was checked is in [§10](#10-what-holds).

**B1 · Medium (was High when found) · `tools/kit.py` publishes an install file without checking it
for the service hook.** At review time `/workspace/FW89-hw/flasher/sgold2-132x176/` held two
install files: `FW89-96c5bfa-dirty_S75_S68_From_0008.bin` (entry 0xA0080100, no "LS" header at
0x100 or 0xFE00) beside `FW89_S75_S68_From_0008.bin` (hook present). Flashed on an S75 or S68 the
first locks out every keyless cable loader (`doc/hw/uart-boot.md` facts 20-28). The kit was
rebuilt during the review and now holds only `FW89-232fa55-dirty_S75_S68_From_0008.bin`, which has
the hook at 0x100 and 0xFE00 and entry 0xA0080110. The gap remains: `build_flash()` copies
`fw89-<image>.img` without looking at the header, and the committed `install_flash()` globs only
`FW89_*_From_*.bin` while the diff adds `FW89-*`, so neither removes the other's files.
`tools/sgold/package.py:entry_ok()` does check, for the S66.
*Fix:* require the "LS" header (and the 0xFE00 copy for SGOLD2 images) in `build_flash()` before
staging; delete every `FW89*From*.bin` not just installed; have `BUILD.txt` and `INSTALL.md` name
one current file.

**B2 · Medium · `services/init/src/fw89_main.c:194-253`: no service supervision.** Every service is
a thread and every start result is printed and discarded (`storaged_start()`, `javad_start()`,
`audiod_start()`, `ui_start()`…). If `ui_start()` or `powerd_start()` fails the phone runs on with
a dark screen. No retry, backoff or restart. There is no restart storm only because a missed
heartbeat switches the phone off (`platform/watchdog/watchdog.c:341`). `doc/architecture.md` does
not say what should happen. *Fix:* decide and document a policy (one bounded retry for UI and
powerd, else a controlled switch-off with a log record). **Owner decision.**

**B3 · Medium · Docs that contradict the hook code (since 17f32995).** `doc/flasher.md:26-28`
says "S75 and S68 lack the EL71/E71 boot service hook"; D3 (`doc/decisions.md:49`) still says
service-mode flashing works without a firmware; `doc/development.md:483` gives `__start` at
0xA0080100 for flash images; `doc/stock-analysis.md:39` says the 132x176 SGOLD2 image has no hook.
*Fix:* update the four passages to `uart-boot.md` fact 31.

**B4 · Low · Two base checks disagree on the E71.** `tools/fw89img/src/flash.ts:75-76` accepts an
E71 base without the tag at 0x3E000 when the model record names it (`board-e71.md` fact 4);
`tools/stock_resources.py:44-57` `check_base()` demands the tag, so `embedded_audio.generate()`
raises and that E71 gets no install file. *Fix:* share one rule.

**B5 · Low · `tools/fw89img/src/flash.ts:64-82`, two weak spots in `checkBase()`.** The "neither
tag nor record" refusal applies only to BC85 at 64 MiB, so a BC75 0202 64 MiB dump with no model
evidence is accepted as an S75 base; the blank-kept-region test knows all-0xFF but not all-0x00.
No wrong-board flash results today. *Fix:* apply the refusal to every bootcore; add the zero test.

**B6 · Low · `tools/fw89.py:331-338`: the incremental export key fingerprints only the
`arm-none-eabi-gcc` driver.** A toolchain update that changes cc1, libgcc or newlib but not the
driver reuses a stale NuttX export. *Fix:* hash libgcc, the newlib directory and `gcc --version`.

**B7 · Low · (uncommitted) `tools/fw89.py:1083`, `tools/kit.py:426`.** `FW89_BUILD_JOBS` is used
unvalidated: empty gives `make -j` with no limit and `cmake --parallel ''` fails. In `archive()`
a `tar` failure surfaces as `CalledProcessError`, which `main()` does not catch.
`build/nuttx-archives/` is never pruned.

**B8 · Low · (uncommitted) `tools/kit.py:420-428`, `458-461`, `475-478`: `--quick` publishes
before any test, and the loader is installed before the builds.** `install_loader()` rewrites
`<board>.sh` and `ram89/` first; a later build failure leaves a new `ram89.bin` and `SHA256SUMS`
next to old payloads, and `BUILD.txt` is not updated. `doc/development.md` still says flash files
are published "only if all selected boards passed". *Fix:* install the loader after the builds;
write a `BUILD.txt` marked partial in the error path.

**B9 · Low · (uncommitted) `tools/kit.py:426`, `472-478`.** `env['FW89_BUILD_JOBS']` overwrites the
user's value; only `KitError` is collected, so any other exception from a job escapes as a traceback
after files were already published.

**B10 · Low · Two "dirty" marks.** `tools/fw89img/src/image.ts:54-61` uses `git status --porcelain
--untracked-files=no`; `tools/buildinfo.py:26-31` adds `--ignore-submodules=dirty`. The image header
and About can disagree.

**B11 · Low · Two install files for one image.** `tools/kit.py:174` `publish_install()` pads to the
erase block and runs `stock.check_image()`; `tools/fw89.py:827-846` copies the raw `.img` without
either.

**B12 · Low · (uncommitted) `test/emu/logs_test.py:28`, `429`.** `e71` added to `--board` but
`scripts/check.sh:121` still lists `logs 'el71 s75 s68'`. The `FW89_<PHONE>_From_0008.bin` rename
is half documented (`doc/development.md:1442`, `tools/fw89.py:29` against `doc/development.md:1468`,
`tools/kit.py:15`).

Hook placement was verified in `build/el71-debug/fw89-el71.img`: the closure
`bootsvc_key → eelite_flat → find/locate/header_ok` and its callees all lie below 0xA0081954 and no
BL leaves the first 128 KiB, so the hook works when only the startup block is written. The same
holds for `build/e71-debug` and `build/sgold2-240x320-debug`. The S75/S68 and S66 builds in
`build/` predate 17f32995; for those the source and `ld.script` place the hook correctly, but it
was not built.

## 4. DSP and media

Nothing above Medium. The decoders read here are careful with untrusted input; `mp4.c`,
`dec_mp3.c`, `dec_aac.c`, `dec_wav.c`, `dec_amr.c`, `dec_vorbis.c`, `dec_flac.c`, `gif.c` and
`services/archive/reader.c` bound their reads. Nothing in this section was executed.

**D1 · Medium · `services/audiod/src/service.c:194-283`: request payload read without a size
check.** Only `AUDIOD_REQ_PATH` and `AUDIOD_REQ_OPEN` compare against `size`. `CANCEL_NEXT`,
`SEEK`, `VOLUME`, `EQ`, `BEEP`, `TONE`, `SRT`, `MIDI`, `FEED`, `MIDI_LEVEL`, `FOCUS` and `OPTIONS`
read `m->u.*` from an uninitialized `struct bus_msg` (`:350`), so a short request acts on stale
stack bytes. `REQ_MIDI` and `REQ_FEED` also take a pointer and a length from the message.
*Fix:* a per-type minimum size table checked once before the switch.

**D2 · Medium · `platform/dsp/manager.c:226-237`, `716-736`: no recovery when the DSP stops
answering while running.** A `pipe_send_ex()` timeout returns `-ETIMEDOUT` but leaves
`dsp.state == 0`; a re-boot happens only in `wake_locked()`, after PW_DOWN. A hung DSP stays dead
until the phone restarts. Each later command costs a 20 ms busy spin with no yield; PCM stop waits
up to 1 s (`pcm.c:271`) and each PCM write 1 s per slot (`pcm.c:228`), on the `player_stop` and
power-off paths. The codec drivers latch their failure until the next boot (`flac.c:334`,
`mp3.c:274`, `aac.c:272-276`, `fir.c:135`). `midi.c:245-248` already logs the symptom.
*Fix:* count consecutive pipe timeouts; after N, mark the DSP dead and re-run the reset, FAST,
BRANCH, `wait_ready()` and `dsp_flac_load()` sequence on the next `dsp_power_hold()`.

**D3 · Medium · `platform/dsp/aac.c:259-287`: the AAC transform does not re-check the XRAM claim.**
`transform()` reads `dsp_xram_epoch()` once and never checks it again; FLAC, MP3 and FIR check after
the work. A claim that starts mid-transform gives silently wrong coefficients. Low in practice:
nothing in this tree calls `dsp_xram_claim()`.

**D4 · Low · `dec_flac_dsp.c:183-229`: quadratic resync on a garbage feed packet.** In feed mode
a packet with no valid frame is rescanned after every skipped byte; a 20 KB packet costs about 200
M byte-scans at real-time priority.

**D5 · Low · `dec_aac.c:240-252`, `282-287`: ADIF resync on every decode error.** Up to 64 KiB of
positions, each running `adif_trial()` (a PacketVideo re-init and up to three decoded blocks).
*Fix:* cap the trials and set `adif_end` past the cap.

**D6 · Low · `dec_amr.c:169-173`, `111-114`: NULL decoder after a failed re-allocation in
`amr_seek()`.** *Fix:* allocate before freeing, or refuse to decode while `dec == NULL`.

**D7 · Low · `platform/dsp/midi.c:81-91`, `100-110`: a MIDI bank from the stock region is not
hash-checked at run time.** Any type-2 entry with `table[0] == 0x900` passes; the DSP stream and the
audio script are re-verified by SHA-256 at run time, the bank only at install
(`tools/stock_resources.py:180-191`). Same for the SRT tone table (`srt.c:52-57`).

**D8 · Low · `tools/dsp_bundle.py:124-126`, `155-159`: silent "no stream" paths.** A board without
`stream_sha256` is skipped with no warning, and `main()` swallows every error for the bare build.

**D9 · Low · `services/audiod/src/player.c:168-175`: events dropped silently when the 8-slot queue
is full,** including `END`, which mediad's queue waits for.

Stock comparisons: the SHA-256 of 14742 bytes at 0xA0C83C18 in the owner's EL71v45 and of 14752
bytes at 0xA0CBF584 in S75v40lg1 equal the `[dsp] stream_sha256` in `boards/el71.toml:132` and
`boards/s75.toml:130`; the build fails if they differ (`tools/dsp_bundle.py:76-86`) and
`manager.c:594-606` re-checks hash and mask before boot. The PCM configure/start/refill/stop
sequence matches `doc/hw/dsp-audio-el71.md` facts 1, 8 and 11. A0985F76 was disassembled: a generic
"set COM_SET bit 1<<n" that takes a lock (`svc 0x3`) and may wait (`svc 0x2`) for n in 8..13; fact
31 cites it only as "flag 8" and the wait is not written up (FW89 has a single slot owner, so it is
not affected). The DSP assembly was not verified at instruction level.

## 5. Telephony, power, storage, lib

**S1 · Medium · `services/powerd/src/powerd.c:240-243`, `646-659` with `gauge.c:63-68`: the gauge's
capacity is not kept across a real plug or unplug.** `charger_changed()` always calls `resample()`,
which calls `gauge_reset()` (capacity to -1) before the first reading. The branch in `gauge_add()`
that keeps the capacity and measures "before the plug + 30 mV" (`gauge.c:123-126`, `146-153`) is
never reached in the firmware. Reproduced by running the real `gauge.c` and `policy.c` with the
EL71 curve through the firmware's sequence: charged to 100, unplugged at 3.90 V under load, the
capacity went 100 to 66 (76 % shown) in one step. Near empty, a short plug raises the level again.
Contradicts step 7 of `doc/powerd.md` and fact 44 of `doc/hw/battery.md`.
*Fix:* in `charger_changed()` call `restart()`, not `gauge_reset()`; keep the reset for faked
values only.

**S2 · Medium · `lib/midi/src/smf.c:111`: one-byte heap over-read in `decode()`.** `t->p` can equal
`t->end` when a delta-time VLQ ends exactly at the track end; `next_delta()` checks `p >= end` only
before the VLQ, then `decode()` reads `*p`. Reachable from `tags_read()` → `midi_parse()` for any
file starting with "MThd", i.e. the media scan of a card. libFuzzer with ASan/UBSan found it in
under three minutes; four inputs of 23-275 bytes all report `heap-buffer-overflow READ of size 1`.
*Fix:* `if (p >= end) return false;` at the top of `decode()`. Four more minutes on the patched copy
found nothing else.

**S3 · Medium · `services/powerd/src/policy.c:128-131`: low and empty protection is off for every
inhibited supply, not only for a latched fault.** aadc2c16 handles `POWERD_CHARGE_FAULT` only. For
INHIBITED (USB or car kit, unsupported phone, temperature pause, no-temperature, no-voltage) the
supply is `GAUGE_SUPPLIED`, so `b->charging` is true: LOW and EMPTY alerts and the automatic
shutdown are disabled, the gauge stops falling (`gauge_add` returns early when plugged), and the UI
shows charging. If a dumb USB source cannot power the phone, the battery runs down silently. Whether
it can is a hardware question this review cannot answer. *Fix:* treat INHIBITED like FAULT, or
decide and document. **Owner decision.**

**S4 · Low · `services/telephony/src/status.c:168-179`, `214-227`:** `call_request()` and
`pin_request()` cast `req->data` without checking the payload length. Callers are the SDK only.
*Fix:* `len >= sizeof(*c)`.

**S5 · Low · `services/telephony/src/sms.c:92-123`: one bad legacy record disables all SMS.**
`init()` returns the error of any `/data/sms/NN.msg` that fails `safefile_recover()` or `load()`,
so `ready` never becomes true. *Fix:* skip the unreadable slot and log it.

**S6 · Low · `services/telephony/src/telephony.c:565-581`, `134-184`: the telephony config is
replaced with safefile but read without recovery.** After a power cut between `unlink()` and
`rename()`, `both.cfg` is missing, the plain `access()` writes the default config and the user's
edits are lost. `services/bluetooth/src/service.c:298` reads the PAN bond the same way.

**S7 · Low · `sdk/src/settings.c:39-88`: `convert()` is not thread-safe and its slots never free.**
After 16 distinct tables every further open fails with ENOMEM.

**S8 · Low · `doc/hw/charging.md` fact 29: row offsets are relative to A01DD104, not A01DD108.**
Words at A01DD108: +0 index 1, +4 = 600, +8 = 4000, +0x0C = 4250, +0x10 = 3000, +0x14 = 4050,
+0x18 = 4150, +0x1C = 4100, +0x20 = 4200, +0x24 = 4200, +0x28 = 4280. The fact lists 4000 at
+0x0C and 4250 at +0x10.

**S9 · Low · `lib/text/src/collate.c:41-42`:** `tx_fold` maps U+0400 and U+0450 to U+0435 as well as
Ё/ё.

**S10 · Low · `services/telephony/src/telephony.c:136`, `85`/`201`:** `update_config_imei()` puts a
2 KiB buffer on `fw89_main`'s 8 KiB stack; `STACK_FILL` is defined twice.

**S11 · Low · `doc/bluetooth.md:55`** says "This version has no persistent bond store". The PAN bond
is saved to `/data/settings/pan` and reconnects at every Bluetooth enable without user action
(`services/bluetooth/src/service.c:46-64`, `318-330`). decisions.md agrees with the code.

**S12 · Low · rule:** `os/nuttx/patches/0010-sgold-ffs.patch` and `0011-tun-release-pending.patch`
have no `SPDX-License-Identifier` line (0001-0009 have one).

Stock comparison done here (Ghidra, read-only): charge check timer literal `0x43B` at A01A7038;
deadline `mov r0,#0x870` at A01A6A6C; the overvoltage guard (FUN_a01a68b0) compares M+0xC with
row+0x10 and counts above 10 (`cmp r0,#0xa` at A01A68E8), and `charge.c` faults on the 11th check,
the same. The battery row at A01DD108 matches the thresholds `charge.c` uses.

## 6. UI, apps, SDK

**U1 · High · `sdk/src/tls.c:731-742`: `fw89_tls_error_text` writes past `char text[200]`.** Each
append does `o += snprintf(text + o, sizeof(text) - o, …)` with no clamp. With verify flags
EXPIRED|CN_MISMATCH|NOT_TRUSTED|KEY_USAGE|EXT_KEY_USAGE (0x42d) an ASan replica gives a 54-byte
out-of-bounds write. A malicious HTTPS server chooses which verify failures happen; the function is
reached from `apps/browser/fetch.c` `tls_failure()` in `run()`'s failure path, and http→https
redirects are followed automatically. The mechanism is reproduced; whether a real server produces
that flag set is likely, not certain. *Fix:* stop when `o >= sizeof(text)`, and add only the
characters actually written.

**U2 · Medium · `apps/browser/fetch.c:189-212`, `browser.c:287`, `328`, `539`: leaving a page while
it connects blocks the UI thread for up to 60 s.** `connect_within()` polls for
`FETCH_TIMEOUT_MS` without checking cancel, `resolve()` is not cancellable, and `page_destroy`,
`browser_destroy` and `start_fetch` call `fetch_finish` (a `pthread_join`) on the UI thread. After
Cancel + Back, or a switcher `#` close while connecting, the UI thread stalls past the 20 s
watchdog and the phone switches off. *Fix:* check cancel inside the connect poll; defer the join to
the poll timer until `finished`.

**U3 · Medium · `apps/files/ops.c` with `ui/widgets/overlay.c` `progress_key`: the progress overlay
forwards unlabelled keys to the screen.** `folder_key` SOFT_LEFT → `files_options` → `fw89_sheet`
replaces the progress overlay without cancelling the operation. `pick_key` SOFT_LEFT → `pick_here`
has no `files_busy` check, so a second operation starts, `f->op` is overwritten and the first
worker thread is orphaned (16 KB stack and a timer leak). `delete_done` has the same gap.
*Fix:* refuse new operations while `files_busy`; have overlay replacement set `progress.cancelled`.

**U4 · Medium · `apps/files/fop.c:187-211`, `247-285`, `382-407`: directory recursion bounded only
by `FOP_PATH_MAX` 512 (about 250 levels).** Frame sizes per level estimated with clang
`--target=thumbv5te`: `scan_at` 104 B, `remove_at` 96 B, `copy_at` 136 B. The 16 KB worker stack
overflows at about 115 levels of copy; `fop_scan` runs on the 16 KB UI thread and overflows at
about 135 levels. A crafted deep tree on the card triggers it. *Fix:* a depth limit (about 32) or
an iterative traversal; scans off the UI thread.

**U5 · Medium-low · `apps/terminal/terminal.c:109-117`, `171-172`: `rm` unlinks with no
confirmation** and does not protect `/data`'s system directories (apps, cache, settings, telephony,
sms) that Files hides. The `fw89 <cmd>` passthrough in debug builds runs any console command
unguarded (poweroff, wdt-hang, flash erase through `exitflash`). *Fix:* reuse Files' hidden-path
rule; confirm recursive or system paths.

**U6 · Medium-low · `apps/settings/settings.c:157-163` (`step()`), `datetime.c:284-292`: every
Left/Right step, including auto-repeat, rewrites the settings file synchronously on the UI thread.**
`st_set` → `settings_set_int` → `save()` → `safefile_replace` (write, `fsync`, rename). One flash
erase cycle per key repeat, and the UI blocks for each write. *Fix:* save once on release.

**U7 · Medium-low · `apps/music/folder.c:692-698`, `766-851`: folder-queue steps read the whole
directory on the UI thread.** `music_folder_step` calls `job_wait` then `walk()` (a full `readdir`,
up to 2000 entries) on every track end and every Next/Previous outside the library. The retry loop
repeats `walk()` once per file that fails to open: up to 2001 directory reads in one UI callback,
past the watchdog. *Fix:* run every step's walk on the job thread; cap the retries.

Lower-severity UI findings:

- `apps/messages/messages.c:168`, `116-125`: the body editor's `.max = 480` counts characters but
  the text must fit 480 bytes. For Cyrillic the counter shows up to 528 while Done is refused past
  240 characters. `doc/ui/README.md:661-663` says "within 480 UTF-8 bytes".
- `apps/messages/messages.c:205`: a translated string is used as a printf format
  (`fw89_tr("messages.multipart")`). The only such call; both string files hold `%u` today.
- `apps/j2me/j2me.c:68-120`, `600`: `list_build` reads every `.jad` to EOF on the UI thread, with
  no size cap. `:630-631` and `sdk/src/java.c:145-156`: a MIDlet's options are keyed by the jar's
  base name only. `:394-434`: a queued "next" start survives leaving the screen.
- `apps/simmenu/simmenu.c:77-83`: `create` loads the SIM menu (several APDUs) synchronously on the
  UI thread; Messages avoids this with polled reads.
- `apps/pictures/pictures.c:940`, `1133`: `if ((int32_t)(now - v->due) < 0) return;` with
  `v->due = 0` shows no picture while `ui_ms()` is in [2^31, 2^32): days 24.8 to 49.7 of uptime.
- `ui/appmgr/wallpaper.c:164-198`, `apps/settings` `display_activate`, `apps/pictures`
  `set_wallpaper`: `mdi_fit_file` decodes on the UI thread (16 KB stack, seconds of work),
  contrary to `fw89/picture.h`.
- `apps/browser/browser.c:436-447`: `fw89_sheet` clamps to `UI_SHEET_MAX` 12, so links 13 to 32
  cannot be followed. A https→http redirect is followed silently (documented,
  `doc/browser.md:29`).
- `apps/documents/documents.c:165-169`: `clear()` joins a non-cancellable `pdf_open` on the UI
  thread when backing out while loading.
- `apps/settings/settings.c:716`: hard-coded "132 × 176" instead of `fw89_ui_size`: the only
  size-specific literal in `apps/`, `ui/` and `sdk/`.
- `ui/chrome/layer.c:612`: the `ADD` macro lets `o` exceed the buffer; the size is then 0, so
  there is no write, only an out-of-range pointer.
- `sdk/src/media.c:172` copies `r.u.page.n` ids without clamping to the requested count;
  `sdk/src/telephony.c:129` indexes `states[src->state]` unchecked; `ui/sdk/sdk_ui.c:718-724`
  copies 4 bytes from `m->data` without a length check; `fw89_list_focus` (`ui/appmgr/screen.c:278`)
  dereferences `s` and `apps/messages/messages.c:99` passes `m->list`, NULL until the push.
- `sdk/src/audio.c:195-216`, `304-311`: `fw89_audio_beep` is a synchronous bus call with a 3 s
  timeout on the UI thread, per key tone; `sdk_audio_click` is already fire-and-forget.
- `apps/video/video.c:1225-1246`: `settle` is a busy loop of up to 5 s on the UI thread, reachable
  in release images through `fw89 video settle`.

## 7. Tools, tests, docs

**T1 · High · `tools/re/stock_hwid.py:122-138`: `--check` is vacuous for every SGOLD2 board.**
`check_r65` returns `[]` when the model is not in `boardgen.R65`. It compares only field 0x2A
(SGOLD). The SGOLD2 checks (field 0x28: EL71 0x28, E71 0x2D, S68 0x24, S75 0x20) are extracted and
printed but never compared with the `hardware_id` of `boards/*.toml` (408, 413, 404, 400). The strap
tables and `type_folding` are compared with nothing. Run over the 22 dumps in
`/workspace/fullflashes/clean-fullflashes`: exit 0 on all, 12 of them by the empty path; on the
owner's `EL71v45.bin` it prints `"model": null, "strap_tables": []` and exits 0. AGENTS.md makes
this tool the guarantee that "what is accepted is matched on capability and comes from the
stocks"; `doc/stock-analysis.md:37` admits "SGOLD2 reported" while the exit code says "checked".
*Fix:* an SGOLD2 branch (stock 0x28 against the overlay's `hardware_id`); exit non-zero or print
`UNCHECKED` when a dump of a supported board had nothing compared.

**T2 · Medium · `tools/re/stock_bootsvc.py:231-256`, `test/host/tools/test_stock_bootsvc.py:96-104`:
`--check` passes vacuously for three of the four boards.** `check()` returns `[]` when the model is
unknown, the bootcore signature is missing, or block 52 fails its MD5. On the owner's EL71v45 and
the clean EL71v45, E71v52 and S68v52 dumps blocks 52 and 320 are all 0xFF, so `"key": null` and
exit 0. Only the S75 dump exercises "FW89's hook searches EELITE where the stock keeps the key".
`doc/stock-analysis.md:39` says "EL71/E71 checked (0xA008FE00)", true for the header only.
*Fix:* check the EELITE location and layout independently of the key (the header at +0x3FFE0 is
present); report per dump which of the three checks ran.

**T3 · Medium · `scripts/check.sh` never sets `FW89_STOCK_DUMPS` (nor `FW89_STOCK_TRACE`),** so the
four `test_owner_dumps` tests (`skipUnless`) are always skipped and the host tier is green.
With the variable set by hand, the hwid, flash and bootsvc tests pass. *Fix:* set it in the host
tier when the directory exists; fail when a supported board's dump is missing.

**T4 · Medium · `tools/re/stock_hwid.py:108`: model read only at 0x210.** `stock_flash.py:198`
knows BC85 dumps keep the model at 0x3E000; `stock_hwid` does not, so EL71, E71, S68, C81 and M81
come out `model: null`. *Fix:* share `identity()`.

**T5 · Medium · `tools/re/stock_flash.py:293-297`: `--check` covers 6 of the 16 chips in the SGOLD2
tables.** Chips absent from the hand-written `KNOWN` dict are skipped silently; only `tables[0]` is
used; sizes come from `KNOWN`, not from the stock. For the `boards/*.toml` boards the check can only
fail when a chip is larger than the map. *Fix:* print the unchecked chips per dump.

**T6 · Medium · `test/host/tools/CMakeLists.txt:1-8`: `test_hardware_kit.py` and
`test_incremental.py` are not registered in ctest** and run nowhere else (`git log -S`: they never
were). The uncommitted change adds `test_early_flash` and `test_shared_archives` to them; both pass
by hand.

**T7 · Medium · `test/emu/power_test.py:459-467` judges by the host clock** (`check_time(phone,
int(time.time()), …, tolerance=10)`) and is not `--alone`; `check.sh:143-145` runs it in the
parallel set, against the rule in AGENTS.md. It weakens rather than flakes. Other host-time judging,
all negative checks or settle waits: `java_test.py:463` (sleep 13), `audio_route_test.py:227`,
`231` (sleep 15 and 8), `restart_test.py:199` (sleep 10 on S75), `display_test.py:270-297` (`wait
--seconds 1..3` before golden screenshots). *Fix:* `power` as `--alone`; waits on the phone's
clock or output.

**T8 · Medium · `THIRD_PARTY.md` is out of step with the tree.** OsmocomBB and phoneME are listed
under "Later (not version 1)" while D66 and `README.md` put both in every image and the README says
the image is AGPL-3.0; a reader of THIRD_PARTY.md alone would not know. Stale pins: siegsm
`f09fc58` (tree `5d38792`), sieffs `ddb92a2` (`e9dac52`), LVGL `v9.6.0` (`v9.3.0-1754-g80ca777e3`).
`tools/requirements.txt` pins `pycrate==0.8.1` and `kconfiglib==14.1.0`, neither listed; the
toolchain runtime linked into every image (libgcc, newlib-nano) is not listed either.
`THIRD_PARTY.md:49` names a `--no-java` that does not exist; D61 says there is no opt-out.
`third_party/j2me/CMakeLists.txt:6` says "built only on request" while `tools/fw89.py:645` always
sets it. *Fix:* move the rows, re-pin, add the packages; have `gen_licenses.py --check` compare
the pins with `git submodule status`.

**T9 · Medium · `doc/stock-code.md:7` is an incomplete inventory.** The only row names the DSP
stream for "el71, s75". `boards/e71.toml:129-135` and `boards/s68.toml:118-125` copy a stream too
(different addresses and hashes), and `boards/*.toml` `[audio]` copy the stock audio-routing script
that FW89 runs through its interpreter (`platform/audio/route_script.c`, D85) on all four boards.
AGENTS.md requires every stock routine copied from the fullflash to be listed.

**T10 · Medium · `doc/java-siemens-api.md:134` and `doc/java-vendor-api.md:121-124`** say M3G "is
not there" (and JSR-82 for the second); both are implemented (33 M3G classes, `javax/bluetooth/`).
`doc/java.md:25` says "sixteen build patches"; `third_party/j2me/patches/` has 24.

**T11 · Low · `test/emu/logs_test.py:28`, `429` (uncommitted)**: see B12.

**T12 · Low · `tools/emu/emu.py:156-159`, `189`, `265-270`: no guard on the AF_UNIX path length.**
`start()` raises a raw `OSError` for `build/run/<name>/serial-in.sock` over 108 bytes; a worktree
root longer than about 47 bytes fails for the longest check.sh instance (b62a92fd shortened one
test's names only). `:412-415`: `start()` runs `stop(name)` and `rmtree` on the run directory, and
kit tests use fixed names (`kit-<board>-ram`), so two kit runs in one tree collide.

**T13 · Low · `tools/emu/screen.py:40-57`: a mask that covers everything compares as a match.**
The committed masks ignore 7 to 14 %, so nothing abuses it today.

**T14 · Low · `tools/emu/haltest.py:69-77`, `199`: skipped HAL tests count as passed.**
`test/hal/suites/cfi.c:238` skips every write test when the first data block is not blank.

**T15 · Low · `tools/re/stock_bootsvc.py:185-189`, `eelite_dump.py:60-64`: a negative inline
offset is unbounded** and Python slicing then reads from the end of the partition. Needs a
malformed dump.

**T16 · Low · `test/host/hal/fake/fake_adc.c:7-14`: every address outside the ADC range shares one
cell,** so a wrong-address bug is invisible on the host.

**T17 · Low · `scripts/lint.py:43-53`: the register rule catches header includes only.** A literal
`*(volatile uint32_t *)0xF4300000` outside `hal/` passes; none exists today.
`tools/check_includes.py:50` lets `apps` include all of `sdk/include/`; equivalent today, not once
another subdirectory is added.

**T18 · Low · `tools/re/`: `FW89_HOOK` (`stock_bootsvc.py:43-53`) and `KNOWN` are hand-kept
duplicates** of `bootsvc.c`, the ld.script and the chip tables; "Keep in step with bootsvc.c" is a
comment. Header placement is re-proven only by `test/emu/bootsvc_test.py`.

**T19 · Low · The repo root holds two fullflashes,** `S68.bin` and
`356702002502020_(Password_Boot)_2026-11-10_17-17-10_From_00.bin` (64 MiB each), untracked and
ignored only by `*.bin`. `.claude/` is untracked and not ignored.

**T20 · Low · Stale paths in the docs.** `doc/decisions.md`: `test/emu/telephony.py` (942),
`test/emu/gsmnet_call.py` (1561), `test/host/osmocom/test_ms_capability.py` (742),
`third_party/osmocom/...` (740, 1405, 1527, 1581, 2465, 2468; now under
`third_party/siegsm/third_party/osmocom/`), `platform/gsm-l1/...` (664, 1422, 1530),
`services/init/src/ram_java.c` (1867), `src/fw89_syslog.c` (1848), `tools/emu.py` (239),
`third_party/littlefs` and `tools/mklfs` (1823-1824), `doc/stock-ffs.md` (1733; now
`third_party/sieffs/doc/stock-ffs.md`). `doc/architecture.md:291` and `doc/development.md:616`:
`tools/sieffsimg` is built as `build/sieffsimg` from `third_party/sieffs/tools/sieffsimg.c`.
`fw89/x.h` and `hal/x.h` are used as shorthand for `sdk/include/fw89/x.h` and
`hal/include/hal/x.h`: harmless for people, misleading for an agent.

**T21 · Low · `BRIEF.md` says the Ghidra program `/es89/EL71` is EL71v45.** It is the 2022 SE89 dump
(`EL71_2022-01-29_22-45-49.bin`, MD5 `45b9ff28…`), as AGENTS.md says. Addresses in `doc/hw` that
were taken from EL71v45 firmware do not resolve in it: at `A05612E0` there is no function, and
`A0561470` holds "Invalid SW Platform", not fact 25's "Invalid HW" check. The boot reviewer
could therefore complete no stock comparison, and this review's stock checks are limited to the
addresses that do resolve (§2, §4, §5). **A v45 program served by GhidraMCP would make the
"compare with stock" half of a review like this possible.**

Clean in this area: the fullflashes are never written (`emu.py` copies first, `--rw` applies to the
copy; `mkram.py` refuses to overwrite inputs; `flasher.py` writes new files only); `ram89.mjs`
verifies SHA-256 on the host and per-block and whole-image XXH32 on the phone; `pan_ssh.py` is a
pure relay with no shell, host keys or credentials; `uart_probe` uses only `sudo -n`;
`gen_strings.py --check` passes and `en.toml` and `ru.toml` agree on keys and placeholders; the
host `CHECK*` macros cannot be compiled out; no NuttX include outside `os/`, no HAL include
outside `platform/` and `hal/`, no register literals outside `hal/`; no Siemens data in tracked
fixtures; no missing SPDX line in `.c`, `.h`, `.py` or `.java` files; the two patches in S12 are the only
gap.

## 8. Deviations from stock

Unjustified first (no write-up, decision or comment accounts for them), then the justified ones
that were checked.

**Unjustified**

- **D-J1 · No MIDlet sandbox or prompt** (J6). Stock: `com.siemens.mp.misc.Security.ConfirmationRequest`
  asks the user. FW89's returns true and the Siemens file APIs reach everything.
- **D-J2 · System properties** (`services/java/src/vm.c:364-372`). `microedition.platform` is
  `"FW89 (phoneME CLDC HotSpot)"`; stock is `SIE-EL71/45`, `SIE-S75/40` (`doc/java-siemens-keys.md:78`).
  `microedition.locale` `en-US` against stock `en`; `microedition.encoding` `ISO8859-1` against
  `ISO8859_1`. Games that branch on the platform string see a non-Siemens phone.
- **D-J3 · Relative resource names** (`javax/microedition/lcdui/Image.java:140-169`) resolve from
  the jar root; MIDP resolves them against the MIDlet's package.
- **D-J4 · A hidden MIDlet gets no `pauseApp` or `hideNotify`** (`apps/j2me/j2me.c`,
  `j2me_pause` only lowers the CPU floor). This is D70 as the code comment says, but no document
  says so.
- **D-S1 · SIM ATRs the stock refuses are accepted** (`third_party/siegsm/platform/sim/card.c:75-135`).
  Stock refuses TD1 with T≠0, TB1 with PI1≠0, TC1 outside {0, 0xFF}, TB2 and TA2
  (`doc/hw/sim.md` fact 25). A 1.8 V-only card (PI1≠0) gets full exchanges at the stock's single
  2.9 V setting (fact 15). The doc marks it as an open question.
- **D-H1 · CLK32K_EN cleared while Bluetooth may depend on it** (H2), against `w2182.md` fact 26.

**Justified, and the code matches the write-up**

- Charging: stock check timer, deadline, overvoltage counter and battery row (§2, §5).
- PMIC watchdog: stock 2.2 s period, FW89 serves at 1 s, recorded in `watchdog.md`.
- W2182 CLK32 off during panel writes: follows `w2182.md` fact 40 (the Bluetooth side effect is
  D-H1).
- EBU CS2 writable: follows stock and `ebu-sdram.md` fact 18 records the value (the comments are
  wrong, H3).
- Charge current: `PASIC_SetChargeCurrent` A04FB884 matches.
- DSP PCM: FW89 answers the request from the interrupt itself, a documented deviation
  (`dsp-audio-el71.md` fact 31).
- PCM start, refill and stop words; clock gating at power-down (fact 13); DSP stream hashes.
- Java key codes and names (`Keys.java` against `doc/java-siemens-keys.md`), the single frame
  buffer and hold/release protocol (`java-display.md`), D74 canvas sizes.
- The END key: the code matches D20 as amended on 2026-12-11 (short = idle, held = back).

**Where the stock was not compared at all** (docs only): IRQ priorities and masks, PMIC start-up
writes, flash command routines and timing, SDRAM/EBU init, PLL, keypad priority, the pulsed charge
path and regulator steps, AMC mode-2 rate, RF calibration, the L1 sequences of `gsm-l1.md`,
`STK`. Reasons: the served Ghidra program is not v45 (T21), and the SGOLD stocks are not served.

## 9. Architecture improvements

Largest payoff first.

1. **One bounds-check discipline in the native and parser layers.** A checked "add to offset"
   helper and a rule that every bounds test is computed in `int64_t` would have prevented J2-J5,
   J8 and U1. `scripts/lint.py` could grep for `snprintf(` results added to an offset and for
   `+ .* <= .*len` in `services/java` and `sdk/src`.
2. **A MIDlet security model** (J6, D-J1): path resolution and descriptor ownership in C, a per-suite
   root, and a decision on whether `/data` and `/card` are readable or writable. Today the Java
   bridge is the widest untrusted-input surface in the image.
3. **Service supervision policy** (B2). Threads with discarded start results and no restart is the
   simplest design, but it needs the policy written down and one bounded retry for `ui` and
   `powerd`.
4. **DSP recovery** (D2): a dead-DSP state entered after N pipe timeouts and cleared by the
   existing `wake_locked()` sequence, instead of a reboot.
5. **One MP3/AAC decoder family.** `services/audiod/decoder/src/registry.c:97-102` and
   `out_dsp.c:345-384` register DSP MP3/AAC backends that are never selected unless
   `audio.dsp_decoders = 2`; beside them sit Helix and PacketVideo. Four decode paths in one image.
   `architecture.md` still says "a format gets a DSP backend as soon as one passes its tests".
   Either build the transforms only in debug images or delete the unselected backends.
6. **A generic seek helper for decoders.** `dec_backend.seek` is mandatory, so MP3, AAC and AMR
   each re-implement preroll, index scan, estimate and resync (`dec_mp3.c:372-463`,
   `dec_aac.c:512-615`, `dec_amr.c:138-178`), with three resync policies including the ADIF stall
   (D5). About 200 lines would go.
7. **Nothing blocking on the UI thread.** U2, U3, U6, U7 and the notes under them are one
   pattern: joins, directory reads, `fsync`, decodes and SIM APDUs run in key handlers. An SDK
   rule that SDK calls either return at once or take a completion callback, enforced by lint on
   `pthread_join`, `fsync`, `readdir` and `fw89_picture` calls under `apps/`, would stop new ones.
8. **Audiod requests: a per-type minimum size table** (D1), checked once in `service.c`.
9. **Generate the hand-kept tables** (T18, B11): `FW89_HOOK` from `boards/`, the install file from
   one producer, `KNOWN` chip sizes from the stocks.
10. **Make `--check` say what it checked** (T1, T2, T5): a per-dump line "compared / unchecked"
    and a non-zero exit for an unchecked supported board, run from `check.sh` (T3).
11. **A shared typed-array helper for all KNI code** (J1), next to `m3g_kni.c`'s `typed()`.

## 10. What holds

These were checked and are correct; they are listed so the next review can start elsewhere.

- **Flash safety.** `buildFlash()` starts from a copy of the base and fills only non-kept regions;
  `verifyKept()` runs before the write and again on the re-read temporary file; `checkMap()`
  (fw89img) and `_check_flash()` (boardgen) enforce no gaps, no overlaps, alignment, exactly one of
  each single-kind region and the map ending at the flash end. The image header check compares
  SHA-256, board or image name, map version, regions and stock address. `hal_cfi_writable()`
  accepts only the board's data region (plus EXIT while `cfi_exit_open()` is set, and the stock
  FFS volumes in RAM boot); `flashmap_check()` panics otherwise; `flash_refuse_cmd()` writes only
  0xFFFF. The S66 storage bounds exclude BCORE, EELITE and EEFULL. Write protection is lifted only
  in `hal_cfi_put`.
- **Boot.** `hal_boot_early()` follows the documented order in `boot-handover.md`. The hook's
  closure lies below 0xA0081954 in the built EL71, E71 and 240x320 debug images.
- **Java bridge.** `m3g_kni.c` type, count, clip, index-range, texture and scratch checks are
  complete. Only the VM thread enters the VM. `keyscan.c` apart from J2: all walks bounded.
  `frame.c` `java_frame_game` and `java_frame_window`. `javacall.c`, `output.c`, `runpath.c`,
  `jpeg.c`, `digest.c`, `icon.c`. Every native table entry matches its Java declaration.
- **HAL and OS.** `cfi.c`, `cfi_amd.c`, `cfi_bus.c`, `board_detect.c`, `board_match.c`,
  `head.S`, `hwid.c`, `flash_id.S`, `imgcheck*.c`, `pmic*.c`, `i2c.c`, `dif.c` (D-cache clean
  before DMA), `mmci.c`, `dma.c`, `rtc.c`, `keypad.c`, `vic.c`, `jazelle*`; the NuttX port
  (`pmb887x_irq.c`, `_start.c`, `_timer.c`, `_mmu.c`, `_cache.c`, `_pgfault.S`, `_paging.c`,
  `_serial.c`, `fw89_syslog.c`, `fw89_data.c`, `fw89_logs.c`, `fw89_rom.c`, `fw89_card.c`,
  `pmb887x_power.c`, `hal_os.c`, `net.c`, `shell.c`, `ssh.c`); `platform/power`, `exitflash.c`,
  `exitlog.c`, `rtc_time.c`, `imei*.c`, `display.c`, `blit.c`, `input.c`, `input_core.c`, `sd.c`
  (bounds `count > blocks - lba`, bounce buffer, paged copies before the lock).
- **DSP.** `manager.c` slot ownership, timeout path, group chaining; `stream.c` record walk and
  bounds; `pcm.c` ring ownership and underrun silence; `flac.c`, `mp3.c`, `fir.c` reply bounds;
  `route_script.c` (every word bounds-checked, 32-deep call stack, 100000-step cap);
  `routing.c` lock order; `midi.c`, `sgold_dsp.c`, `sgold_ima.c`. `dspasm.py`, `dspstream.py`,
  `dsp/fir/upsample.asm`.
- **Telephony and power.** Transmit gating at L1 (`gsm_l1_request` refuses every transmitting
  request); emergency dial rules; SMS TPDU, UDHI, 7-bit shift, multipart joins, CBCH assembly,
  USSD decode; `osmo_l23_call` queue; `l1ctl_inproc` ring; the charging state machine and fault
  latch (cleared only by unplugging); the AMC ring and the HAL charge tick ISR; powerd locking;
  shutdown paths.
- **Storage.** sieffs VFS glue (one lock, dup/close refcount, bounded index growth); `lib/path`;
  `lib/settings` parsing (CRC, rollback); `safefile`; patches 0003 and 0007. The sieffs submodule's
  own review shows R1 and R4 fixed at the pinned revision.
- **OBEX and Bluetooth.** Header walker, builder, BFB framing, name validation, `map_path`, TLV
  bounds (the fuzzer found nothing); HCI event bounds, L2CAP reassembly, BNEP and DHCP parsing,
  auto-reject of incoming links, PIN erased after use.
- **UI and apps.** `apps/documents/pdf.c` (budget, depth, LZW/ASCII85/Flate limits),
  `apps/browser/html.c`, `url.c`, `apps/viewer/tv.c`, `multitap.c`, `ui/widgets/list.c`,
  `ui/port/sgold_format.c` (erase guarded by Next, confirm, `#`, battery check), the terminal's
  completion bounds, `apps/video/video.c` clipping in both orientations, `apps/j2me/icon.c`.
  Timer stop from inside its own callback is safe.
- **Tools.** `readElf()`, `readHeader()`, `buildStock()`, the DSP-stream walker's limits,
  `stock_resources.embedded()` and `index_size()` bounds; fw89img writes through a temporary file
  with a re-read check; `check.sh` fails its tier on any non-zero test exit, returns 130 on Ctrl-C,
  and every test line is one `emu_test`.
- **Rules.** `apps/` includes only `fw89/*` and POSIX. Goldens exist for el71 (244) and s75 (219).
  No Siemens data in git: tracked binaries are FW89's own test fixtures and MIDlets.

## 11. Coverage and not verified

**Method.** Seven reviewers, one per area, each reading every file in its area fully unless listed
below; the top finding of each area was then re-read by the coordinating reviewer before it entered
this document. Ghidra was used read-only through GhidraMCP (no rename, comment or save).

**Read in full.** `hal/src` (except `s66_sdram.h`), `hal/regs`, `hal/ramboot/main.c`,
`hal/uart_probe/main.c`, `os/bare/os.c`, `os/nuttx/arch/pmb887x` and `adapters` (except the rest
of `ld.script`), `os/nuttx/boards` sources; `platform/dsp`, `platform/audio/route_script.*`,
`platform/power`, `logs`, `pmic`, `rtc`, `watchdog`, `accessory`, `imei`, `board`, `cpu`;
`services/init` (`fw89_main.c`, `debug_cmd.c`), `services/audiod/decoder/src`,
`services/audiod/src/{feed,out_dsp,thread,pipeline,cache,service,player}.c`, `services/powerd`,
`services/telephony/src`, `services/obexd`, `services/bluetooth`, `services/archive/reader.c`,
`services/java/src` and about half of its Java API packages; `lib/obex`, `lib/bus`, `lib/safefile`,
`lib/settings`, `lib/path`, `lib/text`, `lib/midi/smf.c`, `lib/tags/id3.c`; all of `apps/`,
`ui/`, `sdk/src`; `tools/re/`, `tools/emu/emu.py`, `screen.py`, `tools/kit.py`, `tools/fw89.py`,
`tools/fw89img`, `tools/boardgen`, `scripts`, `CMakeLists.txt`, the sieffs patches 0003-0005, 0007,
0010 and the other patches 0004, 0006-0008, 0011.

**Read in part.** `services/video/src/engine.c` (audio feed, I/O windows and open), `platform/sd`,
`services/mediad` (only `gif.c` and `picture.c` in depth), `dsp/mp3/window.asm`,
`platform/display` (`display.c`, `blit.c`, `panel_detect.c`), `platform/input`, the other
`services/init/src` command files (grepped for flash writes only), `tools/boardgen/overlay.py`,
`scripts/setup-toolchain.sh`, the third-party build files.

**Not read.** The display panel drivers (`jbt6k71.c`, `pd161971a.c`, `ssd1286.c`,
`l2f50333t.c`, `s75_panels.c`, `display_sgold.c`), `platform/logs/{exitlog,logring}.c`,
`jazelle_probe.c`, `jazelle_tests.c`, `jazelle_selftest.c`, `cpu_policy.h`, `sd_regs.c`, most of
`platform/include`; `services/video/src/{pcm,scale,memest,profile}.c` and most of `engine.c`;
`services/mediad/src` except `gif.c`; `services/archive/writer.c`; `services/java` rasteriser
(`m3g.c` beyond its entry checks), the lcdui screens and items, `Sprite` (second half),
`LayerManager`, `javax/bluetooth`, `javax/wireless/messaging`, `media/NativePlayer`, the vendor
stubs, `tools/java/*.py` bodies, the 24 phoneME patches; `third_party/siegsm/src/l1.c` (grepped),
`platform/sim/stk.c`; `lib/tags` beyond `id3.c` (fuzzed 6 minutes), `lib/midi` `tone.c`,
`synth.c`, `player.c`, the player half of `lib/srt`; the sieffs driver's 7000 lines (its own
review was relied on); `dsp/aac/*.asm` beyond a loop grep, `dct.asm`; `tools/uart_probe`,
`tools/licenses`, `tools/tls`, `tools/sdk`, `tools/ui`, `tools/video` (sampled); `test/emu` scripts
other than those cited; `os/nuttx/patches/0002`, `0006`, `0008`, `0009`; `os/bare` `main.c`,
`vectors.S`.

**Not verified by anything but reading.**

- Nothing was run on the target or the emulator. `check.sh` was not run (the tree is shared); the
  newest `build/check-emu-el71-haltest.log` (2026-12-15) shows 18 failures (clock, dif, keypad)
  and is stale.
- The watchdog margin on hardware between `hal_pmic_wdt_start()` and the first tick, against the
  2.2 s PMIC window.
- H1 (no cache model in the emulator), S3 (a hardware question), U2-U7 (timings not measured on
  target), the TLS flag set a real server can produce (U1).
- Whether the VM verifies jar bytecode; if it does not, crafted bytecode reaches the natives with
  wrong scalar and String types as well as arrays.
- The DSP assembly at instruction level: `tst0`/branch polarity and `mov` operand order could not
  be settled from the sources.
- `dsp_xram_claim()` and `dsp_staging_claim()` have no caller in this tree (no `platform/gsm-l1`),
  although D55, D75 and dsp-memory-map fact 28 describe layer 1 calling them.
- Whether FW89's hook serves a keyless loader on an EL71 whose EELITE has no valid key block; the
  meaning of EELITE state `0xAAAAAA00` (`STATE_OBSOLETE`, `eelite.c:29`) to the stock.
- The real-phone install: the kit's `INSTALL.md`, `.vkd` files and the flasher's erase order.
- Whether `..` escapes a mount point on NuttX (J6 does not depend on it).
- No golden set exists for a 176x220 board.
