# S75 USB mass storage handoff · 2026-12-22

**Update, 2026-12-23: the affected S75 enumerates.** With `0690e914` (DCD high before USB) Linux
finds "FW89 Storage" at full speed. That build then took 32 s to answer the first request, showed
only the empty card slot, and froze the phone's screen meanwhile. A copy of the phone's files (10,506 on
/data, most of them tiny) reproduced it in the emulator: the worker ran at powerd's priority and
listed every file before answering, /data didn't fit its FAT view, and saving a change took over
200 s. The owner confirmed `00c272d3` works on the phone. Its first listing takes about 32 s there
(27 s for /data in the log of `0690e914`), three times the emulator's. Writing the FAT folders
directly instead of through FatFs cuts the emulator's from 10-12 s to 4 s; not yet timed on the
phone. What was left was a `stat()` per file, each a search of its folder: with 8,000 files in one
folder 21 of 22 s. `usb_volume_entry()` takes the size from the directory read: 1.3 s.
Saving copied everything the PC wrote a second time. Now large files are renamed into place: after
4.8 MB the eject takes 74 s instead of 212 s in the emulator, whose flash takes about 25 KB/s. What
is left is mostly the last 2 MB, still in RAM. A PC gives a command 30 to 60 s, so a slow eject can
end in an error there while the phone goes on saving. None of this is timed on the phone. The rest of
this report predates that.

**Before the update.** The owner still sees no USB device on Linux.
The latest phone photo establishes that FW89 started a USB session and
ended it unconfigured after about 17.5 seconds. The first unresolved step
is sustained full-speed attachment at the PC. The cause is unknown.
The emulator passes storage and UART handover tests.

**Start here.** Preserve the current image and evidence. The owner has
deferred electrical measurements and wants to avoid further trial flashes,
cable modifications, RAM-loader swaps and difficult log retrieval. Continue
offline first. Give host paths, never send binaries or private dumps.

**Continued on 2026-12-22, branch `fw89-s75-usb-idle`.** The stock's DCA-540
driver raises DCD right before USB on the S75. FW89 and the RAM probe left it
an input ([evidence](../hw/usb.md#the-stocks-cable-driver-and-dcd)). The owner
approved following the stock, which replaces the advice below to keep DCD
passive. `usb: history` records the line for the whole session (next step 2).
Both have only run in the emulator.

One earlier log entry reads differently with this in mind. In
`20261221/13/dmesg.log` at 11.290 s a session without a cable (CTS, RTS and
DCD high) read J at once. With the PC attached every sample is SE0. D+ can
read high on this phone. The log cannot tell the pull-up from charge left on
the open line.

## Latest physical evidence

The owner supplied two system-log photos after the build below. The phone
clock shows December 6. Use uptime to order events within this boot.

| Uptime | Observation |
|---|---|
| 50.080 s | `1000047067.jpg` shows powerd reporting `state=none reason=ok path=none`. |
| 50.100 s | `usb: unconfigured detach ms=17479 line=SE1 seen=1 phy=c events=0 ep0=0/0 setup=ffff addr=80 frame=0` |
| 50.110 s | `usb: detached` |
| About 51.3 s | `1000047065.jpg` shows subsequent powerd charge and battery messages. No earlier USB idle or supply readback is visible. |

The distinction between `seen=1` and `line=SE1` matters. In
[`hal/src/usb/usb.c`](../../hal/src/usb/usb.c), `usb_start` sets
`tracing` only after successful controller startup and the pull-up request.
`usb_stop` reports unconfigured detach before switching the pull-up off.
The connector check therefore let this attempt through. A change limited
to waiting longer for cable recognition would miss the observed failure.

- `seen` is a bitmask. Bit 0 alone means every accumulated sample was SE0,
  both lines low. `line=SE1 phy=c` is a fresh reading of both lines high at
  teardown. Neither shows the sustained full-speed idle J that the PC needs.
- `events=0 ep0=0/0 setup=ffff` records no observed bus event or control
  request in the sampling windows. `addr=80` has enable bit 7 set and
  address zero. `frame=0` is a snapshot. Accumulation stops after the
  second idle report, normally about six seconds in. These counters cannot
  exclude a brief event later in the 17.5 s session.
- No synchronized PC capture, firmware banner or PMIC readback is visible
  for this attempt. Keep the older observations below separate.

## Exact baseline

| Item | Value |
|---|---|
| Branch | `fw89-usb-s75-attach` in `/workspace/FW89-wt/usb-s75-attach` |
| Host worktree | `/cloud/Dropbox/Siemens/siewebprojects/FW89-wt/usb-s75-attach` |
| Firmware | `e1af041a`, after merge `087de0e3` of main `b1708de0` |
| Installer relative to worktree | `build/s75-debug/FW89_S75_From_0008.bin` |
| Local SHA-256 | `a0e17f6e066cb174eea491130c60ef5a9eed8333503637090f585a384f55e733` |
| Flash record relative to host projects directory | `FW89-hw/backups/s75-20261222-180520/session.log` |

The flasher recorded the same installer path, start offset `0x00080000`,
5,373,952 of 5,373,952 bytes written, zero reported errors and reset.
The log lacks a digest. The filename is reused across builds. Treat
`e1af041a` as the probable tested firmware, without claiming byte identity.
Keep bootcore and EEPROM intact. Use disposable images for every offline run.

## Prior evidence and limits

| Evidence | What it establishes |
|---|---|
| Stock Linux capture | A **different S75** enumerated twice at full speed as `11f5:0004` using the same cable. The pl2303 errors came after enumeration. No retained serial match establishes stock operation on the affected unit. |
| Earlier phone logs | `FW89/tmp/20261221/13/dmesg.log` and directory `14` contain the same earlier event on `53c1aa0e`. Both idle reports showed SE0, `supply=0b read=0 pin=500 cfg=3`, no reset or SETUP. The passive retry read TX and RX low before and after the request. [Log analysis](../emu-gaps/2026-12-21-s75-usb-attachment.md#log-13-on-53c1aa0e) |
| Independent RAM CDC probe | With USB power present, the affected handset ended with SE0, one reset indication, no SETUP, address or configuration. This bypasses FW89 storage. The other handset did not boot the probe. [Probe report](../spikes/s75-usb-attachment.md#first-completed-physical-run) |
| Earlier Linux xHCI observer | Root port 1-2 reported connected then disconnected **639 µs apart**, speed code 2 while disabled. No sustained connection, reset or sysfs identity. Timing is between software observations. It cannot establish a wire reversal or identify a failed component. [Capture](../spikes/s75-usb-attachment.md#first-physical-xhci-capture) |

## What has already been traced

Read [S75 attach path](../hw/usb.md#s75-attach-path) and the
[S75v47 execution trace](../hw/usb.md#s75v47-execution-trace-from-insertion-to-setup)
before editing the driver. The saved Ghidra project is under
`/workspace/ghidra-projects/S75v47`. The address evidence and function
names are in those notes. Stock backups of the affected handset were run
on the emulator. They do not establish how its physical board behaves.

1. Stock classifies the powered native cable as `77 → 09` at
   `A032CBB8`–`A032CBBC`. FW89 now checks RX, CTS, RTS and DCD while
   power remains present, with 200 ms of stable low levels and quiet UART.
   `4cb64ba2` protected OBEX but could abandon a powered swap after one
   high sample. `e1af041a` fixes that reproduced bug. Physical UART OBEX
   recovery is still unconfirmed.
2. Stock releases TX, selects 48 MHz, resets the controller, sets CLC
   `0100`, isolates Z1501 with SERIAL_EN `0500`, enables CFG `3` and
   CONTROL `1`, then requests the pull-up. See `A0226190`–`A02261C8`,
   `usb_hal_set_connect` at `A01C61E0` and PMIC transfer `A01F2A4C`.
   FW89 follows this order. Stock actively drives some accessory pins
   during identification. FW89 keeps DCD passive because pin 7 may be
   grounded. Do not force an output onto a potentially grounded line.
3. PMIC register `07` changes from `09` to `0B`. Bit 0 enables VREGUSB
   and bit 1 requests USBHS1. On the schematic USB_MODE feeds the 1.5 kΩ
   R1530 pull-up on D+ at X1504 pin 3. A successful register readback
   cannot prove that the voltage reaches the host. The emulator synthesizes
   idle J even in controls with no host or a suppressed pull-up.
4. Stock and FW89 differ in address bit 7, interrupt masks and timing.
   Both reach GET_DESCRIPTOR in the model. Changing MSC, descriptors or
   the Linux serial driver has no demonstrated effect on pre-reset attach.
   [BSP CDC and recovery89 references](../hw/usb.md) are pinned in the
   hardware notes.

### Code map

| Stage | Source |
|---|---|
| Power event and passive connector check | [powerd](../../services/powerd/src/powerd.c), [accessory inputs](../../platform/accessory/accessory.c) |
| Quiet window, session and disk handover | [USB worker](../../services/storaged/src/usb_worker.c), [OBEX reader](../../services/obexd/src/obexd.c) |
| Switch, controller, bus samples and supply readback | [USB HAL](../../hal/src/usb/usb.c), [PMIC HAL](../../hal/src/pmic/pmic.c) |
| Storage after host configuration | [SCSI commands](../../services/storaged/src/msc.c), [card](../../services/storaged/src/storaged.c), [internal FAT views](../../services/storaged/src/usb_files.c) |

## Reproduce offline

From the worktree, replay the three saved traces without touching a phone.
The files under `tmp/` are local scratch and can disappear with the worktree.

```sh
python3 tools/re/s75_usb_trace.py tmp/gdb-ctl85usb-trace.log tmp/gdb-vmst-trace.log tmp/final-trace.log
```

| Emulator run | UART isolated | Reset acknowledged | First SETUP 80 06 |
|---|---:|---:|---:|
| Stock, ID 85 | −0.224 ms | 100.002 ms | 110.015 ms |
| Stock, ID 25 substituted in VM RAM | −0.224 ms | 100.002 ms | 110.016 ms |
| FW89 installer | −0.167 ms | 100.017 ms | 110.030 ms |

Times are relative to the PMIC connect write. Both stock runs use the same
emulated PMIC hardware. Changing the returned ID exercises software selection.

For a repeatable regression on the existing debug build, use the project
venv, configured fullflash inputs and default emulator per [BRIEF](../../BRIEF.md).
Use a fresh run name and clean its run folder after reading the logs.

```sh
python3 test/emu/usb_test.py --board s75 --name usb-s75-attach-handoff --no-build --uart-swap
```

The standard test image exposes card and data. The exact installer on a
disposable copy of the August backup exposed **SDCARD, data, cache and
config**. Each accepted a host write, sync, readback and eject. A local
write failed on each while owned by USB and succeeded after eject. See
`tmp/test_exclusive.py`, `tmp/exclusive.log` and `tmp/install-finalusb.log`.
USB/IP, serial host, no-host, UART swap and standalone OBEX passed on S75.
EL71, E71 and S68 USB tests, accessory host tests and lint also passed.

## Next investigation and acceptance

1. Start at the interval between PMIC connect and the first host reset.
   Compare any existing same-unit records with the [schematic path](../spikes/s75-usb-attachment.md#where-the-signal-can-be-lost).
   Any new firmware hypothesis should explain the physical SE0 with a
   successful pull-up request and the independent CDC failure.
2. If additional software diagnostics are warranted, first validate a
   passive, full-session record in the emulator. Preserve the first J,
   reset, SETUP, supply change and their times through detach. Expose a
   compact result in the on-device log so UART OBEX is unnecessary.
   This addresses the six-second sampling limit. It cannot measure D+
   voltage. No further physical experiment is requested.
3. Only move to endpoint zero if there is evidence of sustained attach
   and host reset. Keep the [storage contract](../decisions.md#d-next-usb-mass-storage-on-sgold2-proposed)
   intact. All present disks stay visible, normally writable with exclusive
   ownership. Any write protection needs a specific logged safety reason,
   such as live paging from the card or an outstanding internal writer.
4. Physical acceptance requires stable Linux enumeration on the affected
   S75, all present disks visible, successful PC writes and safe eject,
   restored local access and working UART OBEX afterward. This remains open.
