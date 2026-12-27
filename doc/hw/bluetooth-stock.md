# Stock Bluetooth on SGOLD and SGOLD2

## Scope

This is the stock-firmware reference for implementing Bluetooth in FW89. It covers
board capability, controller transport, factory data, power, audio, and the host
services. One stock image per model or distinct development build was surveyed,
using the same 31-image corpus and Ghidra projects as [IrDA](irda.md#ghidra-reference-index).
The live results below used stock firmware on copies of the dumps and an isolated
virtual Bluetooth Classic peer. FW89's own driver is in [Bluetooth UART](bluetooth.md), its services
in [Bluetooth](../bluetooth.md).

The main controller families are **Texas Instruments BRF6150** on SGOLD2 and
**Infineon PMB8761 BlueMoon Single Cellular** on Bluetooth-equipped SGOLD.
Both have Bluetooth Classic HCI and a synchronous audio interface. Their
firmware initialization and low-power controls differ. Controller population,
UART routing and audio wiring belong to the board capability. A firmware table
of service records establishes what the image carries. Live advertising,
successful profile connections and audio routing are separate evidence.

## Hardware coverage

| Boards or images | Controller and evidence |
|---|---|
| EL71, E71, S68, S75 | BRF6150 D5100 with the shared SGOLD2 wiring. The EL71 and E71 have Bluetooth with separate board capability for optical IrDA. Bluetooth and IrDA share USART1 on S75. [EL71 board](board-el71.md), [E71 board](board-e71.md#bluetooth), [S68 board](board-s68.md#bluetooth-rf-other-interfaces-schematic), [S75 board](board-s75.md#serial-port-irda-test-points-jtag) |
| C81, M81, SL75 | BRF6150 wiring in C81 and SL75 drawings and the BSP board descriptions. M81 service documentation identifies BRF6150 D5100 explicitly and describes its HCI and clocks. [M81 theory of operation, §11](https://firmware.center/firmware/Siemens/M81%20%28Hawk%29/Service%20Docs/TD_Repair_L3%20_Theory%20of%20Operation_M81_R1.0.pdf#page=23) |
| C68, C81F, CL61, E71A, M72, S120, S85/C1F0 | The images carry the BRF6150-style startup, BTSB and matching basic SDP templates. A CL61 prototype is documented with Bluetooth. Exact controller population and all nets on the individual development boards remain unverified. [CL61 prototype record](https://www.siesam.de/index.php?func=2&grp_id=600&han_id=1164&point=content_handy.php) |
| S65, SP65, CX75, M75, SK65 | PMB8761 BlueMoon family. S65/SP65 and CX75/M75 drawings show D4201, shared `IR_BT_TX/RX`, 32 kHz and 26 MHz clocking, host wake, reset and PCM. SK65 uses the BlueMoon Single Cellular, with both IrDA and Bluetooth on the same UART nets. [S65/SP65 service diagram, p35](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65_SP65_L25e_R1.1.pdf#page=35), [CX75 diagram, p23](https://firmware.center/firmware/Siemens/CX75%20%28Phoenix%29/Service%20Docs/TD_Repair_CX75%20Diagram%20Set_R1%5B1%5D.0.PDF#page=23), [M75 diagram](https://www.eserviceinfo.com/preview_html.php?fileid=24046&previewid=11704), [SK65 service repair, §8](https://firmware.center/firmware/Siemens/SK65%20%28Neo%29/Service%20Docs/SK65%20-%20SRD%20L2.5e.pdf#page=29) |
| S66 | The Cingular manual documents the port. The stock task descriptor at `A110CA3C` names PMB8761, and the packet transport, factory block and board wiring agree with the BlueMoon branch. Exact fitted part marking remains unverified on the S66 itself. [S66 user guide, p104](https://www.manualslib.com/manual/318772/Siemens-S66.html?page=104) |
| C65, C6V, C72, C75, CF75, CX65, CX70, M65, ME75, SL65 | The sampled stocks have IrDA. The controller startup anchors, Bluetooth factory block and SDP template family identified here were absent in these samples. Keep Bluetooth disabled unless actual hardware evidence establishes a populated controller and its routing. |
| X75 v00 | Early S75 development image. Its stack has a PMB8761 task name and service data. It differs from both released transport signatures, so the exact chip and usable startup path for this development revision remain open. |

`third_party/bsp/lib/data/hw/chip/{brf6150,pmb8761-bluemoon}.toml` and the
individual board diagrams give chip pin directions. `BT_TX` names the phone's
output into the controller's HCI RX. The controller's HCI RTS goes to the
phone's CTS. Both controller families are classic Bluetooth 1.2 parts according
to their respective service or product documentation. [Infineon PMB8761 product brief](https://www.spelektroniikka.fi/kuvat/pmb8761.pdf).

| Signal | SGOLD2 BRF6150 | SGOLD BlueMoon |
|---|---|---|
| RXD, TXD | GPIO 16 ALT0 RX and GPIO 110 ALT2 TX (`IRDA_TX` SoC pad) | GPIO 16 ALT0 RX and GPIO 17 ALT0 TX, shared with SIR |
| RTS, CTS | GPIO 18 ALT0 out and 19 ALT0 in | GPIO 18 and 19, same UART pad names |
| Reset | PMIC OUTPORT, D1094-family reg `0x58`. Traced output-low `0x02`, release-high `0x06`. | PMIC drives `BT_RESET` low to hold the controller inactive. SK65 service documentation specifically requires low to remove the Bluetooth UART from the shared nets before IrDA. Confirm PMIC variant and outputs per board before applying values. |
| Clock and power | Board routes DSPIN0 / GPIO 61 ALT1 to `SLOW_CLK_IN`. Hold the CGU 32 kHz domain before reset release. The external 26 MHz reference and `BT_VCXOEN` are routed through the RF/PMIC clock path. VDD_BT and VDD_BT_RF2 are board supplies. | `CLK32` to BlueMoon and a 26 MHz reference from radio section. BlueMoon `SLEEPX` requests the TCXO through the PMIC. `WAKEUP_BT` and `WAKEUP_HOST` are separate controller signals. Follow the populated board's wiring. |
| Voice PCM | BRF6150 `AUD_IN/OUT/CLK/FSYNC` on `I2S1_TX/RX/CLK0/WA0`. | BlueMoon `PCM_IN/OUT/CLK/SYNC` likewise on I2S1 on the documented boards. Important on handover or shutdown because the controller can still own PCM even after the UART stops. |

GPIO 110 and GPIO 17 are different TX routes on the S75. Assert optical shutdown
on GPIO 55 before turning on Bluetooth. Leave Bluetooth inactive and release its
UART resources before enabling stock-style SIR. SGOLD shared boards use GPIO 57
for optical shutdown. A driver should acquire and release the common resources
through one ownership path, including on startup failure. See [IrDA GPIO and startup](irda.md#gpio-resources-and-startup).
S75 shares the 32 kHz clock domain with [W2182](w2182.md). The S68 drawing leaves
the BRF6150's general wake pins unconnected even though its BSP exposes a legacy
name for KP_IN6. Use the actual wake wiring. [S68 schematic fact 57](board-s68.md#bluetooth-rf-other-interfaces-schematic).

## BRF6150 boot, run and sleep

### Stock bring-up

| Step | Evidence and requirements |
|---|---|
| Request controller resources | EL71 acquires PASIC resource 5 and clock client `0x10006` at level 6. In the traces GPIO 61 is ALT1 and `CGU_CON2.CLK32K_EN` is set before release. The legacy clock client label contains PMB8761 even in a BRF6150 build. Ghidra `bluetooth_acquire_reset_and_clk32` `A05273D8`, `Bluetooth_SetReset` `A0527370`. |
| Open the host UART | Stock `USART_Open(1,2,8)` selects USART1, stock Bluetooth port type, 115200 selector. The hardware uses asynchronous 8N1, H4, 8-byte FIFOs and RTS/CTS. `CLC=0x200`, `BG=9`, `FDV=0x16B` at 52 MHz FPI and a 26 MHz module clock. FCCON changes while initialized and ends with both flow enables set in the active phase. Ghidra `bluetooth_packet_transport_open_usart` `A052C150`, divider programming `A04C351C`. |
| Release reset | In the four captured starts the first HCI command is about 72.55–72.59 ms after OUTPORT goes high. The controller signals host clear-to-send, handled by the stock packet layer. Gate writes on CTS with a deadline. Repeat reset and teardown on missing flow or failed initialization. Treat guest timings as emulator observations. |
| Change baud | TI opcode `0xFF36` carries a little-endian 32-bit requested baud, 921600 in the examined stock scripts. Wait for successful Command Complete at the old rate before reprogramming the host. At a 26 MHz module clock stock uses `BG=0`, `FDV=0x122`. Verify the first new-rate command and response. |
| Run factory controller setup | The stock worker selects a BTSB script, starts the vendor lock with `0xFE37`, sets ACL slot limits with `0xFE42`, performs the controller-specific service-pack commands, ends the lock with `0xFE38`, and configures the controller. Opcodes relevant to normal bring-up include `0xFF05` (controller service-pack memory blocks), `0xFE08` (codec interface), and `0xFE2F` (voice-link count). Keep service-pack selection tied to the controller identity and revision. [TI service-pack format](https://git.ti.com/cgit/ti-bt/service-packs/about/), `third_party/hwdb/chip/bt/BRF6150.cfg`. |
| Hand off to host HCI | The stock writes its factory Bluetooth address with `0xFC06` when the address block is available, then performs standard HCI version, features, buffer and BD_ADDR queries and configures its local name and scan policy. Set link security, class, scan and services in the host stack after the transport is ready. |
| Close | EL71's worker message `0x1B81` asserts controller reset, returns power/transport state, closes the UART packet layer and releases the clock/PMIC resources. The S75/S68 menu starts the controller on demand. Boot-only traces from an off setting are expected. Ghidra `bluetooth_brf6150_worker_dispatch` `A0529FC0` handles start `0x1B80`, stop and sleep control. |

The first RX H4 types in the trace are Event `0x04` and Command Complete
event `0x0E`. The stock TX FIFO routine at EL71 `A0534810` is historically named
`bt_uart_start` in Ghidra. The routine writes TXB and finishes queued TX
jobs inside the UART interrupt path. The startup entry is
`bluetooth_start_brf6150` at `A0529AF0`. The early stock scripts use 46 or
68 Send/Wait pairs. Many service-pack writes travel through a path that does
not appear as individual CPU TXB writes in the MMIO trace. The parsed script
and 46 `0xFF05` completions independently identify the selected 68-command case.

### BTSB and Bluetooth address

- EL71 reads EELITE block **313** (`0x139`) version 0 for an optional TI script,
  using `bluetooth_read_factory_btsb` at `A061C340`. The stock inner BTSB file
  has a 32-byte header, magic `BTSB`, and little-endian header version 1.
  The stream consists of little-endian 16-bit action and payload length,
  then the payload. End is the declared block boundary or a leading `0xFF`
  at the next action. Verify all lengths against the enclosing block.
- Implement the relevant actions independently from the published format and
  stock facts. Action 1 sends H4; action 2 waits for the expected HCI event,
  with timeout and event length; action 3 changes host baud and flow control;
  action 4 delays; action 6 is a remark. EL71 action 5 logs unsupported
  subscript. `bluetooth_btsb_open` `A052917C`,
  `bluetooth_btsb_validate_record` `A0528820`,
  `bluetooth_btsb_execute_record` `A0528D28`,
  `bluetooth_btsb_wait_event` `A05289E8` and cursor advance `A052A40C`.
  [BlueZ reader for the same TI file format](https://kernel.googlesource.com/pub/scm/bluetooth/bluez/%2B/master/tools/hciattach_ti.c).
- Stock compares the text version in the first remark record of the EELITE
  script against the in-ROM default. EL71 chooses the block only when it
  compares newer. The sampled SGOLD2 EELITE copies were version text 001,
  4479 bytes with SHA-256 prefix `91d60264a80a`. EL71 uses default 007 at
  `A081BA88`, S75v47 default 006 at `A04017DC`, and S68v52 default 007 at
  `A03C70E8`. All three defaults have 68 HCI command records and 68 event
  waits. Default selection is consistent with the 46 service-pack write
  completions seen in the traces. FW89 reads it from the phone's fullflash at
  build time ([Service pack](bluetooth.md#service-pack)).
- EELITE **218** (`0xDA`) is a separate factory address block. SGOLD2 size
  6, version 6. `bluetooth_read_factory_bdaddr` `A061C52C` reads it and reverses
  the six bytes before building the controller's `0xFC06` payload. Use the
  phone's own factory address and preserve the block. The guide records the block layout and byte order.

### H4, flow control and HCILL

Use H4 at the byte stream boundary. Standard packet types are Command `0x01`,
ACL `0x02`, synchronous data `0x03` and Event `0x04`. Parse their own header
lengths before admitting a full packet to HCI. The local buffer information,
HCI command credits, and completed-packet counts govern host queues and
fragmentation independently of the USART FIFO and its RTS/CTS. The stock
classic controller has a separate synchronous audio path as described
below. [Bluetooth Core, HCI UART transport](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-54/out/en/index-en.html).

When vendor sleep is enabled, HCILL control tokens are `30` Sleep Indication,
`31` Sleep Ack, `32` Wake Indication and `33` Wake Ack (hex). The token is
interpreted only between H4 packets. Preserve the USART clock until the final
response has left the shift register. Wake and restore the saved UART clock,
baud and receive state before sending H4 data, and handle both controller-
initiated and host-initiated wake. Stock EL71 `bluetooth_hcill_send_token`
`A0528080` sends tokens outside an outstanding HCI packet. This protocol is
specific to the TI path. [Texas Instruments Enhanced HCILL application note](https://www.ti.com/lit/an/swra288b/swra288b.pdf).

| Stock run | OUTPORT release → first `FF36` | Runtime evidence |
|---|---|---|
| EL71v45, boot | 1.726159699 → 1.798710991 s | Script completed, address/name configured and scan enabled. RX/TX HCILL `30 → 31`. |
| E71v45, boot | 2.913492594 → 2.986052610 s | Script completed on the emulator's BRF6150 board model. Verified live SDP. |
| S75v52, Connectivity → Bluetooth On | 133.229601376 → 133.302187165 s | After RX `30` and TX `31`, USART1 CLC gated at 133.460546914 s. Restored at 133.517318182 s, then TX `32`, RX `33`, Write Scan Enable. |
| S68v52, Connectivity → Bluetooth On | 130.130452183 → 130.203038597 s | Same baud change, service-pack completion, idle sleep and host wake. |

## BlueMoon transport

The S66, S65, SP65, CX75, M75 and SK65 have Infineon's PMB8761 BlueMoon. The other PMB8875 phones have
no Bluetooth controller. The BlueMoon has its firmware in ROM: nothing is downloaded, only the phone's
own configuration is sent, from **EELITE 218, version 4, 60 bytes**. That record has the phone's
address and is separate from the BRF6150's EELITE 313 script. The service manuals name 460800 bit/s as
the rate in service, which the traces below confirm. [S65/SP65 service repair, p34](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65_SP65_L25e_R1.1.pdf#page=34),
[CX75/M75 service repair](https://www.manualzz.com/doc/24434776/siemens-cx75--m75-mobile-phone-service-repair-documentation).

### How the phones were compared

The emulator has no BlueMoon. `tools/emu/bluemoon_peer.py` plays one on USART1, and
`tools/re/stock_bluetooth.py --check` boots a stock, switches Bluetooth on in its menu and compares the
register writes and commands with FW89's. All of these stocks do the same, in the same order:

| Phone | Firmware run | Compared with the list below | Routines read in Ghidra |
|---|---|---|---|
| S66 | v34 | the same | all below |
| S65 | v58 | the same | same routines as S66 v34 by halfword count, only call targets differ |
| SP65 | the one dump at hand (GTI, version not read) | the same | as S65 |
| CX75 | v25, v13 | the same, but GPIO 41 is set low twice more; v25 takes the pull-down off GPIO 57 again, which stays driven high | start, pins, record and PMIC in v25; same steps as S66, other layout |
| M75 | v12; v25 stops in the emulator 0.12 s after the start | as CX75 v13 | none |
| SK65 | v50 | the same | as S65 |

The writes that change nothing are left out of the comparison: a pin's value on the way to its last one,
a pin set to the value it has, a rate set twice and the automatic baud detection that the next write
undoes (`simplify()` in the tool; `--raw` shows everything).

The emulator test `sgold-bluetooth` holds FW89 to the same list on each of the six phones, and
`hal.test_bluetooth_sgold` and `bluetooth.bluemoon` do so on the host. `--check --sleep` does the same for the
controller's sleep, a call of the controller and the way back: all six stocks were run (CX75 v25, M75 v12),
and `sgold-bluetooth` holds FW89 to it. A wake-up by the phone was traced on the S65, SP65 and SK65. What this proves is what each phone
sends and when. How a real BlueMoon answers comes from the checks in the stock, not from a chip.

### BlueMoon start

S66 v34 unless noted. `bluetooth_bluemoon_activate_driver` `A09F3BC4` is the entry, `BtStart_Start`
`A12F7ED8` the state machine, `bluetooth_bluemoon_open_transport` `A14291B0` the line.

| Step | What the phone does | Source |
|---|---|---|
| 0 | At boot: register 58 = 02 (reset low), GPIO 41 low, GPIO 61 = CLK32 output | traces, 0.13–0.16 s |
| 1 | CLK32 on (CGU_CON2 bit 24) | `A1257B38`, `A082DDD0` |
| 2 | USART1 CLC = 200 (26 MHz of FPI1's 52 MHz) | `A100BE38` |
| 3 | GPIO 16 RXD = 201, 17 TXD = 210, 19 CTS = 201, 18 RTS = 210; GPIO 57, the infrared module's shutdown, high (4710) | `A12FC538`, trace |
| 4 | IMSC = 0, WHBCON = 20, CON = 8801 (8N1, fractional divider), FIFOs flushed with trigger 1 | `A100BE38`, `A100A900` |
| 5 | BG = 9, FDV = 16B: 115200 | table `A847C36C`, index 8 |
| 6 | FCCON = 613: RTS and CTS by hardware, RTS released at six bytes | `A100A79C` |
| 7 | GPIO 41 (wakes the controller when high) low | `A14291B0` |
| 8 | Register 58 = 02, 11–14 ms (three ticks of 4.615 ms), then 06 | `A09F3E60`, `A12F7FD8` |
| 9 | Waits up to 300 ms (65 ticks) for the greeting, vendor event `FF 02 05 00`. **It doesn't look at CTS** | `A12F8044` |
| 10 | `FC11 01 00`, manufacturer mode; Command Complete | `A12F8044` |
| 11 | `FC8D 42 EB 80 00` and `42 EC 80 00`: the ROM's version, low four bits of the first value, then the second. Below 700 is refused | `A12F8044` |
| 12 | `FC1E` with bytes 23–34 (hex) of the record: Command Status, then the phone's own rate BG = 2, FDV = 1B3 (460800), then event `FF 02 12 00` | `A09F1036`, `A1429AC0` |
| 13 | `FC1F` with bytes 0–1A of the record, the address first: Command Status, event `FF 02 19 00` | `A12F8044` |
| 14 | Up to version 73A: `FC89 1A 01 22` | `A12F8044` |
| 15 | `FC11 00 01`: leaves the mode and restarts; Command Complete, event `FF 01 00` within 900 ms, then 600 ms of rest | `A12F8044` |
| 16 | HCI Reset, then the event of "BlueMoon sleep", 1, and the host's own commands. All but the S66 first send `FC11 01 00`, `FC22 00`, `FC24`, `FC11 00 01` and wait for `FF 01 00`; what the two do isn't known | `HCI_RunControllerInitStep` `A09F1372`, its table of steps: S66 `A1076BE4`; S65 v58 `A0C06D38`, SP65 `A0C018A0`, SK65 v50 `A0906828`; CX75 v25 and M75 v12 traces |

An answer has 125 ms, a configuration 555 ms. After any failure the line is closed and all of it starts
again, five times in all (`BtStart_RetryOrFail` `A12F7F50`).

The rate is the record's: a divider of 70, 37 or 1B (hex) is 115200, 230400 or 460800, set as
BG/FDV 9/16B, 4/16B and 2/1B3 (`A1429AC0`). The stock refuses 921600.

Record checks (`A09F3A84`): 60 bytes, a version below 6, bits 0–2 and 5 of byte 6 equal to 20, an
address that isn't all 00 or FF. Without a valid record the stock uses defaults in its ROM image.

After the reset the stock reads the local version. For the LMP subversion 750 it sends eleven tuning
commands first (`A1076BE4`), all versions get `FC26 00 01 00`, which closes the voice loop. The
latter is in every trace; the tuning comes from the code only, the played controller has another version.

Switch-off (`A14295B4`), the same on every phone: CLK32 off, CON = 0, WHBCON = 710, FCCON = 0, FIFOs
flushed, GPIO 57 = 700, CLC = 0, register 58 = 02, GPIO 41 low. GPIO 16–19 stay as they are.

The bytes are moved by the USART's FIFO interrupts, also where the function names say DMA. Overrun and
framing errors are only counted (`A1429FD4`); a byte that starts no packet is skipped (`A11983F4`).

### BlueMoon sleep

S66 v34 unless noted. The controller and USART1 sleep between uses; each side can wake the other over a line
of its own: GPIO 41 (WAKEUP_BT, the phone's) and KP_IN6 = GPIO 6 (WAKEUP_GSM, the controller's). Its state is
the block A843C1F4: `prepared`, `asleep` (2), `waking`, `UART stopped` (2) and `skip once`.

| # | Fact | Source |
|---|---|---|
| 1 | After HCI Reset's Command Complete the phone sends nothing until the vendor event `FF 00` or `FF 05`. | `HCI_HandleGeneralEvent` A1018C44 to `HCI_RunControllerInitStep` A09F1372; trace: without the event no further command |
| 2 | The commands: `FC07 01` prepares (once after each start or wake), `FC0B` (no parameters) enters, `FC0C` (none) leaves the low-power mode. | builders A09F0C14, A09F0C5E, A09F0C52 |
| 3 | When: checked after every event and by a timer of 100 slots (62.5 ms). Nothing being sent, no command without its answer, every connection in hold, sniff or park, no voice link, no message waiting in the stack, the start finished. Then `FC07 01`, at the next check `FC0B`. | `HCI_TryEnterLowPowerMode` A1019DD4, `HCI_CmdCompleteEventHandler` A1019FDA, `BT_CountLowPowerConnections`, `BT_IsIdleCounterExpired` A15BD4F2 |
| 4 | `FC0B`'s Command Complete with status 0: asleep, and USART1 is stopped at once. Another status: awake, tried again later. | A1017E40 |
| 5 | The vendor event `FF 0C` says that the controller went to sleep by itself; USART1 is stopped at the next check. | `HCI_ConfirmLowPowerEntry` A1129C18 |
| 6 | **Stop**: IMSC saved, then 0; CON without its error flags, ABCON, FCCON, BG, FDV saved; BG = FDV = 0; both FIFOs flushed (103); ICR = FFFFFFFF; USART1's clock vote, bit 13 of the deep-sleep veto, given back. CLC stays 200 and FCCON as it is, so RTS isn't released. **Start**: the vote, then all of it back, FIFOs flushed, ICR, IMSC. | `BtPhy_SetSleep` A1428C0C, `usart1_suspend` A100AEF0 |
| 7 | **The phone wakes it**: USART1 started, GPIO 41 high, nothing sent until the vendor event `FF 0D`. Then GPIO 41 low and what waits is sent. **CX75 and M75**: only if the event's parameter isn't 0; with 0 ("already awake" in their own trace text) they call the wake-up routine again, which does nothing while it waits. | `HCI_WakeupModule` A11294EA, `BT_TransportRequestWakeup` A09F3EB4, `End_LPM` A1019A5A; CX75 v25 A0546EAE, v13 A0545DB2; the text is in no other stock |
| 8 | Without `FF 0D` within 4000 slots (2.5 s; **CX75 and M75: 100 slots, 62.5 ms**) it sends `FC0C`, GPIO 41 low. | timer message 10, `HCI_OnModuleAwake` A1129BD0 |
| 9 | **The controller wakes the phone**: a rising edge on GPIO 6, which is 0003, input function ALT2, CAPCOM1's channel 4: CCM1 MOD4 = 1, CC4_SRC F41000E4 = 4000, then 1000, VIC 88. The handler starts USART1, sends `FC0C` and sets GPIO 41 low. | `bluetooth_bluemoon_init_board_resources` A14289D8, handler A1429D30 |
| 10 | `FC0C`'s Command Complete doesn't end it: GPIO 41 goes high and the phone waits for `FF 0D` as in 7, also when one has just come. So the controller has to send one after every rise: played without that, or with the parameter 0, the CX75 v25 and M75 v12 repeat 8 and 10 for ever. | A1017E54; traces |
| 11 | On the subversion 750 a Read Local Version goes out before anything else after `FF 0D`. | A1019A5A |
| 12 | Switched off, GPIO 6 is 500 (output, low), CC4_SRC 0, then 4000. | `A14295B4`, trace |

### What FW89 does differently

| Difference | Why |
|---|---|
| CON has the overrun check (OEN) too | a lost byte is noticed at once and the line opened again; nothing on the wire changes |
| No automatic baud detection set-up (ABCON, BG = 0) | the stock overwrites it within a microsecond and never starts it |
| Only the RX and TX interrupts are enabled | the stock's CTS, time-out and detection interrupts have no effect on the line |
| The RX FIFO is flushed when the reset is released | drops what an open line gave; the stock skips it byte by byte |
| Without a valid record Bluetooth doesn't start | the stock's defaults are Siemens data |
| A refused configuration, or one without its completion event, starts the next try | the S65's stock sends nothing more after either and keeps the line open for the minute that was watched |
| Between two tries register 58 = 02 is written at the close too, and CLK32 goes off | the stock leaves both until the next open; the controller is in reset either way |
| The controller's sleep is tried from the service's idle wait, 62.5 ms after the last traffic, not after every event | the same rest, without a timer of its own; nothing is tried during a start, a search or a transfer |
| A refused `FC0B` is tried again after 5 s, not 62.5 ms | the stock's rate would keep the phone awake |
| `FC07` or `FC0B` without an answer for 1 s: no more tries until Bluetooth starts again, with a log line | the stock's own reaction wasn't read |
| After three `FC0C` without `FF 0D` the controller is started again | the stock repeats them for ever |
| A line of the controller's that is still high 100 ms after the phone went to sleep counts as a call | the stock has only the edge |
| The overrun flag is cleared when USART1 starts again | FW89's own overrun check would take what came meanwhile for an error |
| Without the event after HCI Reset the start goes on after 900 ms | the stock waits for ever |
| No extra Read Local Version after `FF 0D` on subversion 750 | FW89's commands wait for their answers; what the dummy is for isn't known |
| Host settings such as `0C31`, `0C33`, `0C49` and `0C1C` aren't sent | FW89's service has its own on all phones ([bluetooth.md](bluetooth.md)) |

### Links and the order of data

EL71v45, read in Ghidra. Only the policy value 0x000F was also seen in an emulator trace.

| Fact | Source | Confidence |
|---|---|---|
| Create Connection asks for packet types 0xCC18 (DM1 to DH5, no EDR). For a device in the search's cache it sends the page scan repetition mode, the page scan mode and the clock offset that the search found, the offset with bit 15 set (valid); for any other device R1, 0 and 0. The role manager decides whether a role switch is allowed. | `HCI_BuildCreateConnectionCommand` A08C4D28; cache entry +0x51, +0x53, +0x4F | high |
| ACL packets go to the UART one at a time: the end of one starts the next. | `HCI_ScheduleAclTx` A08C3D2E, `HCI_AclTxDone` A08C3E02 | high |
| It can change a link's packet types (command 0x040F) from its event handler. When it does wasn't traced. | builder A08C4A9E, called from `HCI_HandleEvent_91e73e` | medium |
| Write Link Policy follows every ACL Connection Complete: 0x000F, which allows the role switch, hold, sniff and park, less the modes that the peer's features (read next) lack. | `HCI_HandleEvent_91e73e` A091E73E, `HCI_SendWriteLinkPolicyReq` A08C5184, `BT_FilterLowPowerModesByFeatures` | high |
| The three low-power bits are off, the role switch stays allowed, from a PIN Code Request to the Link Key Notification or a failed authentication, and while a voice link is up. | the same handler, events 0x16, 0x18, 6; `HCI_BuildWriteLinkPolicySettingsCommand` A08C50DC | high |
| A Mode Change (event 0x14) goes to the power manager, which leaves the low-power mode when there is something to send. ACL sending goes on when the mode is active again. A Role Change (event 0x12) only stores the role. | A091E73E, `HCI_ScheduleAclTx` A08C3D2E | medium |
| An Encryption Change to "off" that the phone didn't ask for starts a timer of 3000 ms if a service in use needs encryption. "On" stops it. When it ends, L2CAP and RFCOMM are told of a violation and close the services. An event with an error status starts no timer. Data goes on being sent meanwhile. | `SEC_ProcessEvent` A08CF4EC, timer A08D0384, `BTMD_ReportEncryptionViolation` A08CE8E8 | high |
| The UART runs at 921,600 baud, its FIFO filled by interrupts, not DMA. | "H4, flow control and HCILL" above | high |

FW89 asks for the same packet types, sends one packet at a time too and runs at 1,625,000 baud with DMA.
Its link policy, wait for encryption and page parameters are the stock's, except that it sends nothing while a link isn't encrypted ([bluetooth.md](bluetooth.md#links)).

## Host profiles and service discovery

The stock provides public SDP over L2CAP PSM `0x0001`. Stock EL71, E71, S68
and S75 each returned the services below through an SDP
ServiceSearchAttribute request for Public Browse Root `0x1002`.
The UUID and descriptor values are the actual response. Short UUIDs map through
the Bluetooth base UUID. Discover the peer's RFCOMM channel at runtime. The
channel column describes these four stock listeners. [Bluetooth SIG Assigned Numbers](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Assigned_Numbers/out/en/index-en.html).

| Service class in the response | Stock channel | FW89 implementation boundary |
|---|---:|---|
| Serial Port `1101` | 1 | SDP/RFCOMM and the serial application endpoint. |
| Dial-up Networking `1103`, modem class `1201` | 2 | RFCOMM modem session and the AT/data path for GPRS. Keep network registration and bearer lifecycle in the modem service. |
| Fax `1111`, telephony class `1204` | 2 | Stock service record shares the modem channel. Carrier bearer and actual fax operation were not exercised. |
| Headset Audio Gateway `1112`, generic audio `1203` | 3 | RFCOMM headset control plus SCO, profile `1108` v1.0 in SDP. |
| Hands-Free Audio Gateway `111F`, generic audio `1203` | 4 | HFP AG commands, telephony indications and synchronous voice. Profile `111E` v1.1 in SDP. |
| Object Push `1105` | 5 | OBEX above RFCOMM. Use the existing FW89 OBEX packet library. Stock-style Send via Bluetooth includes outbound push and inbound acceptance. |
| File Transfer `1106` | 6 | OBEX FTP with its own authorized filesystem root and navigation operations. Implement the distinct service boundaries for OPP, FTP and cable FlexMem. |
| IrMC Sync `1104` | 6 | OBEX synchronization endpoint. Distinct from the OMA SyncML service below even though the stock advertises it alongside FTP. |
| SIM Access `112D`, telephony class `1204` | 7 | SAP server, profile v1.1. Coordinate SIM ownership with the modem. Use explicit authorization for granting SIM access and restore the local modem route after the session. |
| OMA SyncML Client `00000002-0000-1000-8000-0002EE000002` | 10 | OBEX binding for a SyncML client that can listen for an OBEX connection. [OMA SyncML OBEX Binding, p13](https://www.openmobilealliance.org/release/Common/V1_2-20070221-A/OMA-TS-SyncML_OBEXBinding-V1_2-20070221-A.pdf#page=13). |

The same initialization trace exposes inquiry and page scan separately. In the
sample runs the last Write Scan Enable was 3 for EL71 and S68 and 2 for S75
before changing visibility. This is a setting, so retain both
connectability and discoverability controls. Documented stock options also
include discovery, trusted and known devices, last connection, and visibility
timeouts. The EL71 CSM handlers include `CSM_BT_DevSearchCSM_onCreate`
`A0BC2F74`, `CSM_BT_VisibilityCSM_onCreate` `A0BC5A30`,
`CSM_BT_DeviceTrustCSM_onCreate` `A0BF413C` and
`CSM_BT_PasskeyCSM_onCreate` `A0B50920`. The stack entry points include
`BTA_DeviceDiscovery_StartSearchReq` `A07DDDD4`,
`BTA_Conn_New_RFCOMM` `A07DEBCE`,
`BTLP_InitL2CAP_IO` `A08D1F00` and `BTLP_InitRFCOMM_IO` `A0927A22`.
Bluetooth 1.2 peers use legacy pairing. Keep user approval and bond storage
at the host service boundary and use established stack implementations for
authentication and link encryption.

The fixed-profile ROM structures are typed SDP attributes in the stock's
internal representation. Examples are EL71 OPP `A0C4FE5C`, FTP `A0C4FDD0`,
and SAP `A0C4FFC0`. The same nine standard record families are in the six
BlueMoon stocks, with a more compact representation in S66. A record in ROM
does not establish that the product advertises it or that an external client
can use it. The EL71, E71 and S68 live queries for A2DP Source and AVRCP returned empty
results. Live S75 adds A2DP Source `110A` with AVDTP v1.0 on PSM `0x0019`
and AVRCP Target `110C` with AVCTP v1.0 on PSM `0x0017`. The four stock
images returned empty targeted PANU and NAP results. FW89's PAN client is
a separate feature.
The data exchange menus and Java JSR-82 APIs also require standards-based
SDP, RFCOMM and L2CAP entry points. Stock JSR-82 `btl2cap_Protocol_nativeOpen`
is at EL71 `A0B53CD8`.

### Voice and stereo audio

- **Call audio** uses the HSP/HFP control link and a synchronous SCO/eSCO
  connection. The documented SGOLD and SGOLD2 PCM pins provide the separate
  voice sample route. The BRF6150 script sends standard Write Voice Setting
  `0x0C26` with value `0x0060` and TI Codec Configuration `0xFE08`
  with a 14-byte record. These are actions in EL71 default BTSB at `A081BA88`. Route narrowband voice at
  8 kHz through I2S1 with the controller's PCM slot/clock format. Validate
  the actual slot width, role, polarity and prefill against a phone trace
  before using it for calls. The current emulator BRF6150 model accepts mono
  8 kHz on its PCM endpoint. Physical PCM routing still needs measurement. See `qemu/hw/bluetooth/brf6150/brf6150.c`
  and the related board diagrams.
- **Stereo media** uses A2DP Source over AVDTP and L2CAP PSM `0x0019`, with
  encoded audio on ACL. Implement mandatory SBC interoperability through
  the playback and media transport layers. AVRCP/AVCTP is the distinct
  remote-control path (PSM `0x0017`). On the S75 stock Bluetooth settings
  include **BT audiostream**. The selected S75/SL75/C81/C81F/M81 stocks have
  AVDTP implementation markers in addition to A2DP/AVRCP ROM templates.
  S120 and S85 development images also carry those markers. For comparison,
  the S75v47 A2DP Source and AVRCP Target templates are at `A0C0748C`
  and `A0C075A0`. EL71's corresponding templates at `A0C502BC` and
  `A0C503D0` remained dormant in live SDP. The EL71 has a separate template for the AVRCP controller (class
  `110E`) at `A0C50340`; all three name version 1.0 for profile and transport. The S75's W2182 and its audio paths are described
  in [W2182](w2182.md). The stock A2DP encoder-to-host data handoff and the
  exact hardware mix path need a streaming trace. S75 discovery and SDP test used
  **Bluetooth sett. → Visib. to others → Always visible**. [Bluetooth SIG A2DP](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/a2dp_v1-4-1_1752513648/A2DP_v1.4.1/out/en/index-en.html).
- **Audio ownership** tracks the HFP/SCO connection independently of A2DP.
  Save and restore the local call routing on headset connection, loss and
  teardown. Set media routing only after negotiating AVDTP. Test voice in
  both directions, music, remote pause/resume, and switching between media
  and a call. Retain the normal local audio fallback.

## Ghidra references by model

The path and stock image for each model are in [the common image index](irda.md#ghidra-reference-index).
In this table, BRF references are `Bluetooth_SetReset`, the
`bluetooth_packet_transport_open_usart` entry, and the OPP template.
BlueMoon references list the packet-buffer allocator and the alternate
UART callback transport. The S66 variant also has the named hardware
open/close entries above. Matches were confirmed against the same stock
code and literal references before saving names in the Ghidra projects.
The SDP template entries are data addresses.

| Model | Transport evidence | Reset / buffer allocation | UART open / alternate transport | OPP template evidence |
|---|---|---|---|---|
| C65 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| C68 | BRF6150-family stock path | A041CD08 | A00D68C8 | Name at `A0E6778C` |
| C6V | IrDA stock path, Bluetooth anchors absent | — | — | — |
| C72 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| C75 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| C81 | BRF6150-family stock path | A0211038 | A0215E18 | Name at `A0C2A8A4` |
| C81F | BRF6150-family stock path | A020F070 | A0213E50 | Name at `A0C5B910` |
| CF75 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| CL61 | BRF6150-family stock path | A0AB0F54 | A0AB170C | Name at `A0E61150` |
| CX65 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| CX70 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| CX75 | BlueMoon-family stock path | A0ABB400 | A0B10498 | Name at `A064C874` |
| E71 | BRF6150-family stock path | A0521128 | A0525F08 | Name at `A0C43968` |
| E71A | BRF6150-family stock path | A051C7B8 | A0521598 | Name at `A0C39028` |
| EL71 | BRF6150 | A0527370 | A052C150 | Name at `A0C4FECC` |
| M65 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| M72 | BRF6150-family stock path | A0421E24 | A00D3ED0 | Name at `A0E8F918` |
| M75 | BlueMoon-family stock path | A0AB70B8 | A0B0C1D0 | Name at `A0649A3C` |
| M81 | BRF6150-family stock path | A0210E9C | A0215C7C | Name at `A0C29FAC` |
| ME75 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| S120 | BRF6150-family stock path | A023BA9C | A0240B0C | Name at `A08783CC` |
| S65 | BlueMoon-family stock path | A129C4D0 | A12C60AC | Name at `A0C1FB3C` |
| S66 | BlueMoon-family stock path | A1429040 | A14291B0 | Name at `A09B9DDF` |
| S68 | BRF6150-family stock path | A01D9E5C | A01DEC3C | Name at `A0A1E294` |
| S75 | BRF6150-family stock path | A02118E4 | A02166C4 | Name at `A0C0709C` |
| S85 | BRF6150-family stock path | A0221180 | A02261F0 | Name at `A068BB4C` |
| SK65 | BlueMoon-family stock path | A09D8BEC | A0A20340 | Name at `A092F104` |
| SL65 | IrDA stock path, Bluetooth anchors absent | — | — | — |
| SL75 | BRF6150-family stock path | A0211A50 | A0216830 | Name at `A0C0F6FC` |
| SP65 | BlueMoon-family stock path | A1296A1C | A12C4F2C | Name at `A0C1A604` |
| X75 | PMB8761 task name `A0611FC0`, variant startup open | — | — | Name at `A0912D64` |

For the BRF6150 startup and worker dispatch, use EL71 `A0529AF0 / A0529FC0`,
E71 `A05238A8 / A0523D78`, S75v47 `A0214064 / A0214534`, and S68v52
`A01DC5DC / A01DCAAC`. Ghidra `bluetooth_hcill_send_token` is EL71
`A0528080`, S75v47 `A02125F4`, and S68v52 `A01DAB6C`. The commands
captured in S75v52 use TXB PC `A021F01C`. S68v52 uses `A01E73E8`.
Use addresses from the matching firmware version.

The S66 entry `A14291B0` is the hardware transport open. Its alternate
callback transport is at `A116A51C`, and the hardware close at `A14295B4`.
The six legacy EELITE 218 positions are S65 `A0FE2D24`, S66 `A0FE3064`,
SP65 `A0FE2D3C`, CX75 `A0022D34`, M75 `A00231E8` and SK65 `A0023700`
in the selected images. Positions are provenance, not stable lookup offsets.

## Reproducing the results, and what is unverified

- The four stock starts used pmb887x-emu with stock dumps copied
  by `tools/emu/emu.py`. Trace with `--trace-io USART1,GPIO,PMIC,CGU --trace-time`.
  Boot EL71/E71, or open **Settings → Connectivity → Bluetooth** and select
  **On** on S75/S68. Decode host bytes from TXB and controller bytes from RXB,
  preserving the order and distinguishing HCILL tokens. Use EELITE block
  metadata and the parsed BTSB record types to account for controller commands
  that do not appear as CPU FIFO writes.
- The live service query used a private BR/EDR socket from `tools/emu/bt_peer.py`
  and `emu.py --bt-socket`. The second virtual controller opened an ordinary
  L2CAP connection to PSM 1 and issued SDP ServiceSearchAttribute requests.
  This verifies the public records and transport advertisement. Profile
  sessions and paired data transfers need separate interoperability tests.
- Hardware verification still needs BlueMoon reset and baud switching,
  controller population on the development boards, and PCM slot format
  and audio switching. The profile tests need discovery at both scan modes,
  pairing and bond reconnection, OPP in both directions, FTP/sync and
  telephony sessions, headset PCM and stereo streaming. Exercise shutdown
  and retry with an IRQ or transfer pending, plus Bluetooth/IrDA handover
  on the shared boards. SDP verifies advertisement, and profile sessions
  verify the corresponding data and control paths.
