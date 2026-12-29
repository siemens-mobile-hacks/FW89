# Bluetooth UART

FW89's UART driver for the Bluetooth controller, its sleep protocol, and the DSP path that feeds
wireless audio. User-visible behaviour and tests are in [../bluetooth.md](../bluetooth.md).

The driver in `hal/src/usart/bt_uart.c` serves the EL71, the E71, the S75 and
the S68, which have the same BRF6150 wiring
([board-e71.md](board-e71.md) facts 6-9, [board-s75.md](board-s75.md) facts
40-41, [board-s68.md](board-s68.md) fact 57), and the SGOLD phones with a BlueMoon
([below](#the-sgold-phones)). Boards without a controller (`bluetooth` in the board table,
`FW89_BT_NONE`) get `-ENODEV`. One service thread owns the port
from `platform_bt_open()` through `platform_bt_close()`. H4 framing and
the initial HCI Reset command belong to that thread.

> For the stock controller sequences, model coverage, Ghidra references and live SDP
> results, see [Stock Bluetooth on SGOLD and SGOLD2](bluetooth-stock.md).

## Connections

The EL71 board notes [identify the PMIC reset and pin assignments](board-el71.md);
the E71's schematic has the same nets ([board-e71.md](board-e71.md) facts 6, 7).
`third_party/hwdb/soc/pmb887x/pmb8876.cfg` gives the alternate functions.

| Signal at the phone | GPIO | Mode |
|---|---:|---|
| BT_RX | 16 | USART1 RXD input ALT0 |
| BT_TX | 110 | IRDA_TX output ALT2 for USART1 TXD |
| BT_RTS | 18 | USART1 RTS output ALT0 |
| BT_CTS | 19 | USART1 CTS input ALT0 |

GPIO 17 remains LIGHT_PWM3. The serial console uses USART0 independently.
D1094XX OUTPORT drives NSHUT_DOWN. The EL71 [stock PMIC trace](pmic-stock-writes.md)
shows writes of 0x02 and 0x06 to register 0x58. The RAM-boot PMIC write filter
(`hal/src/pmic/pmic_allow.c`) permits those two values on the EL71 and E71 only, so Bluetooth doesn't
start in a RAM boot on the S75 and S68.

## The S75 and S68

The stock S75v52 and S68v52 start their BRF6150 when the user enables Bluetooth
under **Settings → Connectivity**. In the emulator both switch from
115200 to 921600, execute the factory setup and negotiate HCILL sleep and wake.
The S75 trace keeps optical shutdown GPIO 55 high while Bluetooth owns the
shared USART1 path. The S68 and S75 use the same controller and UART route as
the EL71. See [the stock startup trace and Ghidra references](bluetooth-stock.md#brf6150-boot-run-and-sleep).

FW89 starts plain H4 at 115200 on both boards and then requests 1625000. It works on a physical S75;
the S68 is unverified. The local names are `FW89 S75` and `FW89 S68`. The stock's activation writes
OUTPORT `0x06` on these phones too; an idle trace shows only `0x02`.

## The SGOLD phones

The S66, S65, SP65, CX75, M75 and SK65 have Infineon's PMB8761 BlueMoon on USART1, the other PMB8875
phones no controller: there Settings has no Bluetooth row and nothing below runs. The board table says
which (`tools/boardgen/r65_stock.py`, `R65_BLUEMOON`).

- `bt_uart.c` has its own `setup()`, `teardown()`, `hold_controller()` and `release_controller()` for it:
  the stocks' register writes in their order. Everything else (rings, interrupts, faults) is shared. There
  is no HCILL, no CTS wait and no DMA; TXD is the pad USART1_TXD (GPIO 17).
- `services/bluetooth/src/bluemoon.c` gives the chip the phone's own configuration, five tries in all, and
  sends the stock's tuning after the first HCI Reset. The record is EELITE 218, read by
  `platform_bt_bluemoon()`; it holds the phone's address and is never logged. The default rate comes
  from this record (460800 on every dump at hand). A UART speed trial changes only the RAM copy
  and restores the factory settings for the last two attempts if the first three fail.
- The start of every phone holds the chip in reset (58=02 in the PMIC's start image,
  [sgold-board-facts.md](sgold-board-facts.md) fact 42) and its wake-up line low
  (`hal_sgold_bluetooth_hold()`), as the stocks do, whether Bluetooth is used or not.
- From there on the service is the same as on the SGOLD2 phones.

What each stock does, how FW89 was compared with it and the differences on purpose are in
[BlueMoon transport](bluetooth-stock.md#bluemoon-transport). An S66 with subversion 0750 started
at 460800 and served an OBEX download. The UART speed trial has been tested with
`tools/emu/bluemoon_peer.py` ([emu-gaps](../emu-gaps/2026-12-26-bluemoon-controller.md)).

**To test on a phone** (each of the six; no earlier step is needed for the next):

1. Settings → Bluetooth → on. The log has `bluetooth: bluemoon version=0x… baud=460800 configured`, then
   `controller ready`. A failure says `bluemoon step=… error=…`; `bt: dump` lines follow with the registers.
2. Search from a computer: `FW89 <model>` is there. Pair, browse Data, send a file of 1 MB both ways.
3. Off and on again ten times, and switch the phone off with Bluetooth on: the next start works.
4. With Bluetooth off overnight the battery lasts as long as before (the chip is held in reset).

The S66 startup log does not establish the radio effect of the eleven tuning commands for LMP
subversion 750 or `FC26`. Both come from the stock's code (`A1076BE4`).

## Operation and limits

This is the BRF6150's side.

Before the reset pulse the driver routes GPIO 61 (DSPIN0) to the CGU's
CLK32 output (ALT1) and sets `CGU_CON2.CLK32K_EN`, as stock does. Both stay
on after close. On the S75 the W2182 uses the same clock and the stock turns it off for each
panel session ([w2182.md](w2182.md) facts 26, 40), so both drivers go through
`hal_clk32_request()`/`hal_clk32_release()` (`hal/include/hal/clk32.h`), which count users
like the stock's clock-manager clients (inference): the driver's first open takes a hold it never gives back, and the
W2182's bypass then no longer clears the bit. The driver holds reset low for 10 ms, selects 115200 baud 8N1 with hardware
RTS/CTS and releases reset. After 80 ms it waits for active CTS, with a
250 ms deadline measured from release (90 ms on a physical EL71, 72.5 ms in the emulator). The
controller defaults to plain H4 with sleep disabled. The [service pack](#service-pack) follows the baud change. Closing disables RX interrupts, holds
reset low, stops USART1 and restores all four pins. Startup failures after
pin reconfiguration follow that same cleanup path.

The RX interrupt drains bytes into a 1 KiB ring. If the ring fills, the
driver masks RX interrupts and lets hardware stop the sender at three of
eight FIFO slots. A subsequent read makes room and unmasks RX. The service waits
for the whole rest of a packet, not for each piece of it: polling for the pieces
kept the SGOLD phones from decoding a stream in time. On SGOLD, while a sender's
sound comes in, the interrupt also comes only every third byte as long as such a
wait has three or more to go, unlike the stock's, which never receives sound; for
each byte again at the packet's end or after the wait's 20 ms. A framing
error or overrun fails the stream. The service must close and reopen on
failure. A stuck transmit FIFO fails after 250 ms without progress, and fails the stream too.

The tests `hal.test_bluetooth_uart_sgold2-240x320` and
`hal.test_bluetooth_uart_sgold2-132x176` exercise the transport on simulated
registers, on every board of each image. Bluetooth works on a physical EL71 and S75; the E71 and S68
are unverified on hardware. FW89 has no Bluetooth voice routing. [Controller sleep](#controller-sleep) has only been tested in the emulator.

## Service pack

The BRF6150 starts from its mask ROM (4.27 on the S75, HCI subversion `0x0E1B`). At every start the
stock sends it TI's service pack, a radio calibration and its settings from a BTSB script
([bluetooth-stock.md](bluetooth-stock.md#btsb-and-bluetooth-address)). FW89 sent none of it until
2026-12-25.

The build takes the script from the phone's fullflash (`tools/bt_script.py`, as the DSP stream; the
newest version in the flash, as the stock chooses) into `gen/fw89_bt_script.h`, private data in
`build/` only. `send_script()` sends its vendor commands after the rate change:

| Command | What it does |
|---|---|
| `0xFE37`, `0xFE38` | Lock and unlock. The lock names ROM 4.27; a controller of another version refuses it and goes without |
| `0xFE42` | Packet sizes for a slot budget |
| `0xFF05` × 46, `0xFF83` | The service pack (9430 bytes; 44 blocks in script 005) and its start |
| `0xFF89`, `0xFF90` | Radio calibration values, and the calibration's steps run |
| `0xFF03`, `0xFE40` | "Disable BT2.0", chip mode |
| `0xFE08`, `0xFE2F` | Voice codec and voice links |
| `0xFF56` | No Hold mode by the controller itself |
| `0xFF61`, `0xFE0C` | A radio register and the oscillator's settling times |

Left out are the rate (`0xFF36`) and sleep (`0xFF0C`), which FW89 sets itself, and the standard HCI
settings. Of these FW89 sends its own class, 0x120204 (a phone with Networking and Object Transfer:
it offers file transfer and a PAN; the stock's 0x520204 adds Telephony), and the stock's page
timeout, 0x3E80 slots or 10 s, twice the controller's own; it leaves page scan and voice alone. An error between the locks may leave half a pack
in the controller: it is reset and started without the pack. The log has `bluetooth: service pack
commands=62 refused=0 ms=60 traps=0ff version=4.27 package=34 build=4` (these values from the
emulator; package 34 build 4 is the script's `P34_4`). The scripts of the EL71v45, E71v45, S75v40,
S75v47 and S68v52 carry the same pack.

## Factory address

The phone's own Bluetooth address is in the factory block EELITE 218 (6 bytes, version 6, in the order
it is printed). The stock gives it to the controller at every start, right after the service pack:
`bluetooth_read_factory_bdaddr` (A061C52C) reads it, A0529AF0 sends it as vendor command `0xFC06`,
lowest byte first. The address the controller has without that is its own, and no document says that
the two are the same.

FW89 does the same (`send_address()`, step `factory-address`). It reads the block at run time
(`platform_bt_address()`; all 00 or all FF counts as none), asks the controller for its address first
and writes only a different one. The block itself is never written. A controller that refuses the
command keeps its own address; one that stops answering is started again without it. The log says which
address is in use, never the address: `bluetooth: factory address, the controller had the same` (or
`another`), and `address=factory` or `controller` in the ready line. `fw89 bt status` shows it, on the
debug console only.

A pairing belongs to an address. If the controller's was another one, devices paired with FW89 before
have to be paired again, and pairings made under the stock fit.

## Radio clock

The 26 MHz crystal of the phone also clocks the controller's radio, which has to be within 20 ppm.
The baseband's AFC output tunes the crystal. By the phones' own curve (EELITE 306) and crystal model
([gsm-l1-rf.md](gsm-l1-rf.md) facts 27–29) at 22 to 40 °C:

| AFC output | S75v47 | S75v40 | EL71v45 |
|---|---|---|---|
| calibrated value | 0 | 0 | 0 |
| `0x4800` | +2 to −3 ppm | 0 to −6 ppm | −3 to −9 ppm |
| `0` (0 V) | −50 to −55 ppm | −51 to −57 ppm | −52 to −58 ppm |

The stock drives the output with the calibrated value from about 1.8 s after its start on, whatever
the radio does. FW89 did so only while layer 1 ran: with GSM switched off from the start the output
stayed off. What voltage the crystal then sees is not measured. On the owner's S75 every complete
loss of headset sound came with GSM off (2026-12-24/25), with a full receive level and a link quality
down to 0. Since then powerd drives the output while GSM is off (`services/powerd/src/crystal.c`), at
its start and with each battery sample, and logs `powerd: crystal afc=<value> temperature=<C>
calibration=<0: read>`.

## Links

FW89 pages a device with the page scan repetition mode and the clock offset that the last search found, like the
stock, and one that it hasn't found since Bluetooth was turned on with R1 and no offset. The controller then guesses the
moment and the channel at which the device listens.

After every connection FW89 writes the link policy of the stock, 0x000F (`0x080D`): role switch, hold,
sniff and park are allowed, whichever side asks. From a PIN Code Request to the new link key only the role
switch is (0x0001). A headset can therefore take the link over, and put it into sniff mode while the music
pauses. When there is something to send, FW89 ends sniff mode with `0x0804` (park with `0x0806`, hold ends
by itself) and tries again after 1 s if that is refused. These commands wait until the controller has
answered the last one.

BlueMoon also requests policy 0001 while the file channel carries traffic. After five
quiet seconds normal sleep policy returns. Incoming file links request the same ACL
packet types (CC18) as outgoing ones. Refusing this request leaves the link up.
The S66 measured 100673 bytes in 21200 ms, of which 50 ms were in the OBEX server.
In the S66 emulator at 460800, a 128 KiB encrypted round trip without a serial progress
query during the transfer logged 3690 ms for GET and 10760 ms for PUT. The OBEX timings
exclude the first inbound and last outbound packet. The peer compared every byte.
The real radio throughput after the change has yet to be measured.

Encryption can go off for a moment, because the controllers switch it off for a role switch. FW89 then
sends no packet of any kind, takes signalling, service queries and a headset's commands and answers
them later, drops network packets, and ends the link when file data comes. The link also ends if
encryption isn't back after 3 s, the stock's time ([stock](bluetooth-stock.md#links-and-the-order-of-data)). The stock goes on
sending meanwhile. Packets that the controller had taken before are out of FW89's hands. The log has
`bluetooth: encryption off, status=<hci>` and `encryption back after <n> ms` or `the link stays without encryption`.

On a link with a headset the log has:

| Line | Meaning |
|---|---|
| `bluetooth: link mode=<n> status=<hci> interval=<slots>` | Mode Change: 0 active, 1 hold, 2 sniff, 3 park. A status other than 0 is a refusal. |
| `bluetooth: role status=<hci> phone=<central\|peripheral>` | Role Change, on every link. At most 32 lines of a link with the ones above. |
| `bluetooth: link command <opcode> refused, status=<hci>` | The controller declined a link policy or packet type change. The link stays up. |
| `bluetooth: refused <channel\|AVDTP command\|AVRCP command> <hex>, reason=<n>, phase=<n>` | What the headset asked for in vain: the PSM with L2CAP's result, the AVDTP signal with its error, the AVRCP command (or key) with AVRCP's answer (8 not implemented, 10 rejected). At most 16 of a link. |
| `bluetooth: disconnect status=… reason=… local=… phase=… credits=… mode=…` | The end. `local=0` with reason 13 (hexadecimal) is the headset's own wish, 08 a lost radio link. |

## Controller sleep

The phone's deep sleep (D86) stops USART1, so the controller must not send while the phone sleeps.
The stock uses TI's HCILL for this and FW89 does the same:

1. The last setup command is HCI `0xFF0C` with parameters `01 01` (sleep and deep sleep on). The same
   bytes, `01 0C FF 02 01 01`, are in the stock fullflashes of the EL71, E71, S75 (v40 and v47)
   and S68. If the controller refuses, Bluetooth works as before, but the phone never enters deep
   sleep while it is on. The `controller ready` line ends in `sleep=on`, `refused` or `failed`.
2. Single bytes between H4 packets: the controller announces its sleep with `30`, answered with `31`.
   Either side wakes the other with `32`, answered with `33`. The driver follows the packet lengths, so
   the same values inside a packet are data. An answer never goes into the middle of a packet of ours.
3. The phone may enter deep sleep only while the controller sleeps (`short_bt` in `fw89 sleep` counts
   the refusals). For that time BT_RX is ALT3, EXTI line 3, falling edge. RTS stays asserted.
   The controller's `32` ends the sleep. The stopped USART loses that byte, so the driver
   answers `33` on the edge alone. The bsp's `unit/bt/power.c` does the same on a real EL71.
4. A write to a sleeping controller sends `32` first, up to three times 100 ms apart, and then fails with
   a `bt: dump wake`. That fails the stream: the service resets the controller and starts it again at the
   next lower rate (1625000, 921600, 115200). When it doesn't start, or fails at 115200, Bluetooth ends in
   Error. The stock sends `32` once (EL71 `A052A2C8`) and keeps the packet until the controller is awake
   (`A0527BD4`); no retry or timeout was found in that path. An H4 packet instead of `33` also ends the
   wait, as in the stock (`A0529538`): after a sleep request that crossed a command, the controller
   may answer that way (the bsp's `unit/bt/h4.c`).
5. The idle worker waits for the controller, for a request (`platform_bt_kick()`) or for the next
   reconnect or listener deadline. A 50 ms poll would keep the phone out of deep sleep.

An open link waits the same way (`link_wait()`): for the controller, a request, a packet on the PAN's
TAP, audio or a deadline, and at most 1 s. After 5 s without ACL traffic FW89 asks for sniff mode
(`0x0803`), 400 to 800 slots (250 to 500 ms), attempt 4, timeout 1. Traffic ends it. On a gamepad or
audio link FW89 never asks. The bsp's
`unit/bt/policy.c` enters and leaves sniff mode on a real EL71, with 80 to 160 slots. The first Mode
Change or refusal of a link without audio logs `bluetooth: sniff status=<hci> interval=<slots>`. A refusal is final
for that link and doesn't end it.

An audio link sends `0xFF0C` with `00 00` (sleep off) with its first media packet and `01 01` again
after 5 s without traffic or at the end of the link, so that the controller isn't woken for each
packet. The phone doesn't enter deep sleep meanwhile. `00 00` is accepted by the emulator; no stock
use of it is known, and a phone logs `controller sleep change refused` if it isn't. Every 10 s
of audio and the end of a stretch log `bluetooth: audio packets=N in <pieces>, buffers=N ms=N writing=N ms slowest=N us
longest without credits=N us all=N ms awake=<0|1> empty=N ms`. The write time covers UART transfers
and any controller wake-up. `all` sums the time with no free ACL buffers, which overlaps the last
write into the controller. `empty` sums the time between the last outstanding buffer being returned
and the next media transmission. It excludes pauses of 30 ms or more. Batched completion events
can understate this time. `bluetooth: radio quality=N rssi=N role=N power=N
failed=N afh=N` follows, also after 500 ms without credits: the controller's Get Link Quality (255 is
best on the controller's own scale), Read RSSI (0 in the receiver's golden range), Role Discovery (0
when the phone is central), transmit power in dBm, consecutive failed contacts and the channels in use
(0 for all 79 without adaptive hopping). A refusal gives -1000. Neither the quality sample nor the
failed contact counter measures the number of retransmissions during playback
([HCI §§7.5.1–7.5.3](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-61/out/en/host-controller-interface/host-controller-interface-functional-specification.html)).
The first audio also asks for the headset's version and
features, which come as `bluetooth: event 0c` and `0b`. So does every event FW89 has no use for (at most 32 of a link). audiod logs `audiod: bluetooth ms=N played=N gaps=N short=N lead=N dsp=N queue=N ahead=N
decoder=N ring=N read=N cpu=N%` as often. `played` below `ms` is sound that falls behind. `gaps`
counts how often the phone's estimate of the playback lead ran out, `short` how often nothing was decoded in time and the
sound was held back until there was enough ([../audiod.md](../audiod.md#buffering)), and `lead` is the least it was ahead, in ms (of 250).
`dsp`, `queue`, `ahead` and `decoder` are the output thread's time in the DSP, waiting for room in
Bluetooth's queue, ahead of time, and waiting for the decoder; with an AAC headset the decoding for
the encoder is in `decoder`. `ring` is the least decoded sound that was ready and `read` the slowest
read of the file, in ms. The end of every link logs `bluetooth: the link was up for N ms, opened by the
<peer|phone>; the peer looked for 110b- 1106+ channels 01+ 19-`: the services it asked for over SDP
(four hexadecimal digits, `0100` for all of L2CAP) and the L2CAP channels it tried to open, `+` if FW89
had them. A build adds `audiod: threads name=percent …`, the busiest threads of that time
(NuttX patch 0030).

The E71 log of 28 December 2026 with the Edifier W800BT Plus at 3,250,000 baud
shows six ACL buffers. In the first 10,010 ms report the UART writes took 739 ms
in total. All credits were spent for a total of 2,711 ms, including a single wait
of 139,322 µs. All three radio reports read
`quality=255 rssi=0 role=1 power=3 failed=0 afh=20`. These samples alone cannot
explain the waits. The [virtual controller](../emu-gaps/2026-12-29-brf6150-radio-queries.md)
and [btvirt](../emu-gaps/2026-12-29-btvirt-link-policy.md) only answer some of the queries.

Not known: whether the real controller sleeps between sniff intervals, and whether it sleeps on an
open link without sniff mode. The emulator's controller sleeps on any quiet link, and btvirt refuses
the sniff commands, so there only the host test covers an accepted sniff mode.

`test/emu/bt_sleep_test.py` measures the sleep with Bluetooth off and on, and has another
controller connect while the phone sleeps. `test/emu/bluetooth_test.py` measures it with a quiet PAN
connected and then loads a page over it.

## Diagnostics

Opening logs the FPI1 clock, divider, PMIC OUTPORT readback and the four
pins' prior settings, then the time to CTS. Any transport failure (no CTS,
PMIC write, transmit stall, framing or overrun) logs `bt: dump` lines with
the byte counters, USART1 registers, pin registers and OUTPORT. The
service logs each setup step, any HCI status code or non-H4 bytes, and the
final error. Every start ends with one line, in the image's
`dmesg.log` too: `bluetooth: controller ready board=<b> address=<factory|controller>
hci=<v> rev=<r> lmp=<v> sub=<s> mfr=<m> baud=<rate> sleep=<on|refused|failed>` (HCI Read Local
Version; `unknown` if the controller refuses it; mfr 13 is Texas Instruments) or `bluetooth:
start failed board=<b>
step=<transport|hci-reset|baud|benchmark|service-pack|factory-address|read-buffers|read-address|write-name|write-class|inquiry-activity|page-timeout|write-scan|sleep-mode>
error=<-errno>`, after the transport's own `bt:` lines (`bt: no CTS …` and
the `bt: dump` registers). `fw89 bt on|off|status|dump` drives the same
service from the debug console (images only).

## Stock EL71 v45 start, traced in the emulator

Emulator trace of unmodified EL71v45 (`--trace-io USART1,PMIC,GPIO,SCU,CGU`). Stock starts the controller during boot, about 2.2 s in:

| Time (s) | Access | Code |
|---|---|---|
| 0.136 | GPIO 61 = 0x20: output ALT1 (CLK32) | 0xA04D65B8 |
| 2.2037 | `CGU_CON2` \|= 0x01000000 (`CLK32K_EN`), on for the rest of the run | 0xA054EAA0, from the clock-domain table `clock_domain_set_state` 0xA054E494 |
| 2.2037 | PMIC 0x58 = 0x02 (reset low) | |
| 2.2039 | GPIO 16 = 0x201, 110 = 0x230, 18 = 0x210, 19 = 0x201 | 0xA04D1884 |
| 2.2039 | USART1 CLC = 0x200, BG = 9, FDV = 0x16B: 115200 baud. FCCON 0x700, flow control off | 0xA04C351C |
| 2.2040 | PMIC 0x58 = 0x02, then 0x06 (reset released) | |
| 2.2766 | CTS active; first command `01 36 FF 04 00 10 0E 00` (vendor 0xFF36, 921600 baud) | 0xA05348FC |
| 2.2779 | Switch to BG = 0, FDV = 0x122 (921600), then vendor commands 0xFE37, 0xFE42 | 0xA04C3524 |

The EL71 stock USART1 driver at 0xA0533BEC–0xA0535500 has handlers for RX,
autobaud start and autobaud detection. FW89's divider (CLC RMC 1, BG 27,
FDV 0x1FC) gives the same 115200 baud. FW89 sends HCI Reset first, then changes baud with 0xFF36.

**The controller needs CLK32.** On a physical EL71 without it, CTS comes after 130 ms, HCI Reset goes
out and nothing comes back in 2.5 s: no bytes, no framing or overrun error. With it, CTS comes after
90 ms and the setup succeeds (`CGU_CON2` = 21002023, GPIO 61 = 0x220). The emulator's BRF6150 answers
without CLK32, so an emulator run can't show the fault.

## DSP path for headset playback

For seekable MP3 and AAC-LC with flat EQ and matching SBC output rate,
audiod sends synthesis jobs to the DSP. The worker drains its FIFO in
groups of 128 or 256 sample pairs into D:D6DB. It applies digital gain,
duplicates mono and pads the final partial frame. Before it answers the
request it runs the SBC analysis over them
([block.asm](../../dsp/sbc/block.asm)), so IRQ 3 wakes the writer once for one
or two SBC frames, without setting the speaker's flag 8. Only the
subbands return to the ARM. The queue
holds either complete subband frames or PCM and drains before changing
representation. The Bluetooth worker packs the bands and handles RTP
timestamps and controller credits. A lost DSP epoch invalidates the
direct path. The player can seek back and continue through PCM.

The original FW89 script in `dsp/bluetooth/gain.asm` has a volume
selector for mute and 20 levels in 2 dB steps ending at unity. The
route interpreter captures DSetVol as Q14 without sending commands to
the speaker graph. This covers the full digital gain on wireless routes,
including PCM and AAC output. Regenerate the checked-in header with
`python3 dsp/bluetooth/gen.py` with `@sie-js/audioscript-tool` 0.0.2 on
PATH. Add `--check` to compare it. Firmware builds need no npm packages.

The worker calls the analysis through the equalizer's hook (P:1E64, with
the number of parameter sets in shared 0x564). Its parameters are fixed:
the first frame's scratch and subbands are the staging words from D:D380,
the second frame is transformed over the first one's used samples at
D:D6DB. It runs from the idle loop with interrupts on, so unlike a command
it may take its time (about 23,300 instructions for two frames). The ARM
holds the codec lock and the staging words for the request and clears
0x564 after it, because FIR, equalizer and the PCM path's program use the
same words. The history starts at zero with each stream.

When a song leaves this path (a packet channel, a beep, an equalizer), the
ARM decodes on from the frame the headset was sent last. The analysis
reaches 72 frames further back: the player decodes these again and gives
them to the SBC encoder as its history (`bt_audio_history()`). From an
empty history the headset would get a click of 2 ms.

PCM (other sample rates, equalizer, beeps) is analyzed with command 57
when the DSP is available. Four
eight-block jobs take alternate words of interleaved PCM and produce
256 contiguous subband values. The right channel reuses the left
channel's scratch after its history has been saved. The Teakra test
checks both the overlapping staging layout and interleaved input at the
MP3/AAC job address.
Each channel saves its last 72 samples in DSP memory at D:F4A0 or
D:F4E8. A consecutive frame uploads 256 new words instead of 400.
The ARM keeps a matching history for recovery. A new stream, DSP reset,
FIR load, XRAM epoch change or ARM frame forces a full upload.
Command 57 and its coefficients are shared with the FIR resampler under
the codec lock. The ARM handles joint stereo, bit allocation, packing
and CRC. The Bluetooth worker tries the lock without waiting so decoder
jobs cannot hold up controller traffic. On fallback the first ARM frame rebuilds its
filter state from the history. The Teakra test compares subbands and
complete frames across those transitions. The disconnect log counts
frames by processor.

The `dsp.sbc_teakra` test also runs synthesis, FIFO, block requests and
SBC analysis together on one DSP instance. It compares each subband and
every encoded byte against a separate ARM reference. Twelve stereo MP3
granules produce 54 SBC frames, twelve stereo AAC jobs from the fixture
96. The test uses unity gain, no trims and no radio preemption. The block
analysis alone also runs on full-scale samples, one and two frames a
call. `platform.test_dsp` counts the ARM's requests and checks a missing
answer, a traffic channel and the change to the PCM path and back.

For an emulator regression, add `--expect-direct mp3` or
`--expect-direct aac` to the headphones-sbc music-card test. This
requires active direct output, positive synthesis counts and zero
decoder PCM readback. On hardware also measure UI latency, CPU and
disconnects. Emulation cannot establish these on the handset.

### Limits of the DSP program space

- AAC synthesis ends at P:1E61 (exclusive), the larger SBC program
  occupies P:1E64–1EAF and the synthesis worker P:1EB1–1FBF. The gaps leave
  four words in total. Moving joint stereo, allocation, quantization, bit
  packing and CRC there requires a new program layout or an overlay
  switch at audio rate. The current route keeps them on ARM.
- The FLAC overlay extends to P:1E2E (exclusive). Its output starts at
  D:D380, also the SBC scratch area. FLAC uses the synthesis FIFO's
  XRAM and returns variable chunks through the PCM decoder interface.
  The existing FLAC path reads each chunk before reusing that memory.
  A direct path would need different staging, retained partial frames,
  gain and a new decoder output contract.

### AAC passthrough

The seekable AAC-LC reader checks the AudioSpecificConfig, channel count,
source rate and estimated bitrate after probing the file. Its direct queue
carries unframed access units with the exact byte length. Full preroll
units are skipped. A partial trim or unsupported size requests PCM output
at the same position. The service packetizes the original bytes in LATM
and fragments them as usual. A single pending access unit bounds buffering.
The DSP does no synthesis for those units.

The MPEG-4 LC variable bitrate limit is the smaller of 327680 bit/s and
the endpoint's nonzero maximum. The 44.1 kHz stereo concert M4A averages
129923 bit/s with access units up to 894 bytes. The sender allows a short
burst on passthrough. For PCM the [AAC encoder](../bluetooth.md) bounds
each variable-rate frame for 1024 samples. MPEG-2 is never passed through.

The controller sends SetAbsoluteVolume on the encrypted AVRCP channel.
A headset that accepts the registration for volume changes leaves the volume
to the source and may stay silent until it gets a level, so the player's level
follows its first (INTERIM) answer on every kind of track. The log shows the
reported level, the one set and the answer.
It requires a matching transaction label, accepted response, Bluetooth SIG
company ID, PDU and a level within 8 of the one asked (headsets round to their
own steps) before sending the track at full gain. On a missing, rejected
or mismatched reply the phone takes the volume script's digital attenuation.
For a stereo LC channel pair it uses Helix's bitstream reader to find both
`global_gain` fields and reduces them equally in the outgoing copy. A step
scales amplitude by 2 to the power of one quarter. The nearest step is
within 0.76 dB of the script. Mute sends a channel pair with no bands.
Unsupported elements, a scale factor that would underflow or lack of memory
return the track to PCM at the same position. A confirmed level continues
to control volume when EQ or a new file needs PCM.

To test, use `test/emu/bluetooth_files_test.py --audio headphones-aac`
with `--music-card` pointing to a card containing one file, `--passthrough`
pointing to that same file on the host and `--play-seconds 25`. The peer
unpacks each LATM payload, compares it to the source and checks volume
changes. Add `--reject-volume` to check local attenuation against the decoded source.

Joint-stereo presets at 44.1 kHz, 16 blocks and 8 subbands target
bitpools 47 and 53 (about 295 and 328 kbit/s). Respect the
sink's negotiated limits. Bitpool 53 needs smaller packet groups to
stay within a single 339-byte ACL buffer. A lower bitpool leaves
the analysis filter's work unchanged.

## UART speed checks

BlueMoon feeds ACL writes through the FIFO interrupt as in the S66 stock at A1429FD4.
BRF6150 RFCOMM file transfers use polling for ACL writes: over three encrypted 256 KiB EL71 emulator
transfers at 921600 baud the median upload was 62.4 KiB/s with polling and 59.4 with interrupt
refills (guest time).

After the vendor command completes, FW89 changes the divider with the FIFO
empty and verifies communication by reading the controller address. If normal
startup fails, it resets the controller and retries at 921600, then at 115200. At FPI1 = 52 MHz
the divider input is 3.25 MHz. BG = 0 and FDV = 0 (unity) reach that ceiling.
Use `fw89 bt bench BAUD` with Bluetooth off in a build. Turn it off
between rates. The benchmark writes and reads back 32 full 248-byte local
names and restores the board name. Guest elapsed milliseconds for 15,872
verified payload bytes in the emulator were as follows.

| Board | 115200 | 921600 | 3250000 |
| --- | ---: | ---: | ---: |
| EL71 | 1550 | 280 | 70 |
| E71 | 1590 | 220 | 80 |
| S75 | 1580 | 240 | 80 |
| S68 | 1590 | 230 | 90 |

The same sweep passed at 1.5, 1.625, 2 and 3 Mbaud. HCI timings measure the
controller transport. File transfers also include radio scheduling, RFCOMM,
OBEX request latency and flash operations. The emulator does not establish
electrical margins or the physical controller's supported rates. 1625000 worked on a physical EL71.

The Settings trial resets the idle controller and runs the same 15,872-byte
readback before enabling scans. A failed trial resets both ends and retries
at 1625000, then 921600 and 115200 if needed. No rate override is saved. The 1625000 default divides
the 3.25 MHz input by two without fractional rounding.

One encrypted EL71 emulator run used 32 KiB in each direction. At 921600
the PUT took 530 ms across 16 requests and GET took 430 ms across nine.
At 3250000 the same request sequences took 410 ms and 220 ms respectively.
These are guest-clock intervals from receiving the first complete OBEX
request to preparing the last response, excluding the first inbound and
last outbound transmission. They vary with the scheduling of the host peer.
The test compares the entire downloaded file with the upload.

## UART transmit by DMA

H4 writes of 64 bytes or more go by DMA, with one interrupt a frame: audio, the longer vendor
commands and everything else but the polled file transfers. [dma.md](dma.md#usart1s-transmitter)
has the set-up, what happens when a transfer stops half-way, and the request line it shares with the
card. It has only run in the emulator.

For shorter writes, and while DMA is off or the card has the line, the writer fills the eight-byte
FIFO, then sleeps. USART1 TX IRQ 26 refills it when two or fewer bytes remain. If no byte goes for
60 ms although CTS is on, the writer disarms TX under the IRQ lock and polls from the first byte
still owed for the rest of this session.

In both cases completion means the last byte entered the FIFO, and the synchronous writer keeps the
buffer alive until then. RX backpressure masks only RX. While CTS is off the writer waits, up to the
250 ms of a stuck FIFO. `bt: close` reports `tx_refills` and `tx_dma`; `bt: tx dma works` comes once
an open, and `bt: tx irq` and `bt: tx dma stopped` mark a fallback.

## To test on a phone

1. **Address:** turn Bluetooth on and look at the log. `the controller had the same` means nothing has
   changed. With `another`, a computer or headset paired before sees a new device: delete the old
   pairing on both sides and pair again. The address the other side shows is the one the stock shows.
2. **Page timeout:** connect to a paired headset that has been on for some minutes without a
   connection. An attempt with the headset off now takes 10 s to fail, not 5.
3. **Class:** a computer or Android phone finds the phone as a phone, and sending a file to it is
   offered as before.
4. **Music to a headset, SBC, then AAC** (Settings, Bluetooth, the headset, Codec): 10 minutes each, with
   Settings and Files opened meanwhile, then 5 minutes with the phone at rest. The log's
   `audiod: bluetooth ms=… gaps=… lead=… cpu=…` reports the phone's estimate of playback.
   `gaps=0 short=0` and positive `lead` indicate that the phone kept up. For poor sound without
   gaps, check the negotiated codec and `SBC bitpool` changes alongside the time waiting for
   controller buffers in `bluetooth: audio …`. For gaps with a low `ring`, check the decoder.
   With a full `ring`, check the output and encoder. `audiod: threads` has each thread's share.
5. **A lost link:** when the headset or a computer ends the connection, `the link was up for … ms`
   says which side opened it and what the other side looked for. `reason=13` in the line before it means
   the other side ended it, `08` that the radio lost it. With a headset the lines above it that belong
   to it are `link mode=`, `role status=`, `encryption off`, `refused …` and `headset … the stream` ([Links](#links)): the
   last of them before the end is the first suspect. Play for some minutes, pause for some minutes,
   play again, and switch the headset off and on once.
