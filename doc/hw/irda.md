# Infrared data port (IrDA)

The stock's infrared port on SGOLD and SGOLD2 phones, as a reference for a driver. FW89 has none.

## Summary

Stock infrared data uses **USART1 in SIR mode** at up to 115,200 bit/s. The optical module
has RXD, TXD and an active-high shutdown input, SD. The stock pin routes are GPIO 16 for RXD,
GPIO 17 for TXD, and GPIO 55 or 57 for SD. FW89 needs exclusive USART1 ownership, the
board's startup waveform, a half-duplex SIR byte stream and the IrDA protocol stack. The
checked activation paths use USART1 at `0xF1800000`. The separate PMB8876 FIRDA peripheral
at `0xF7400000` has no call or register access in these activation paths. Its base
appears in platform data on later SGOLD2 images (for example S75 `A041D6F0`).

All 31 checked images contain a SIR activation path. **EL71 has no factory optical module**,
as a physical phone and the service diagrams show. Populate the FW89 IrDA capability from
the actual board wiring and transceiver, including supported revisions and hardware mods.
Keep GPIO and USART1 available to their existing board owners where the capability is absent.

## Board and transceiver coverage

“Present” below means a service diagram or device manual establishes the physical port. Stock
pin routing is from the Ghidra references below. A part number applies to the cited drawing or
repair documentation. The common driver interface depends on signals and startup timing, so
it can also describe boards whose vendor part number is unknown.

| Board(s) | Physical evidence | Stock pin profile |
|---|---|---|
| S75 | Present. V2631 is CIM80S7B. RXD pin 4 is `IR_BT_RX`, TXD pin 3 is `IR_TX`, SD pin 5 is `IR_SEL`. Logic supply is 2.65 V. The LED supply is from the battery. [S75 service diagram, p20 / sheet26](board-s75.md#serial-port-irda-test-points-jtag), [S75 service repair, p28](https://firmware.center/firmware/Siemens/S75%20%28Minos%29/Service%20Docs/TD_Repair_L2.5_S75_R1.0.pdf#page=28) | GPIO 55, five-edge |
| S65, SP65 | Present. V2631 is CIM80S7B in the level 2.5e service document. Its shared nets are `IR_BT_RX` and `IR_BT_TX`, with separate `IR_SEL`. [Siemens S65/SP65 service repair documentation, §12.5](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65_SP65_L25e_R1.1.pdf#page=39) | GPIO 57, five-edge |
| S66 | Present. The S66 user guide describes activation and transfers. The stock program and board pin map establish SD on GPIO 57. Exact module part number is unverified. [Siemens S66 user guide, Data exchange](https://www.manualslib.com/manual/318772/Siemens-S66.html?page=104) | GPIO 57, short |
| C65, CX65, CX70, M65 | Present. The platform service documentation names CIM80S7B with 2.65 V logic and a battery-fed LED. Nets on the drawing are `IR_AC_RX`, `IR_AC_TX`, and `IR_SEL`. [Siemens service repair documentation, IrDA circuit](https://firmware.center/firmware/Siemens/C65%20%28Hera%29/Service%20Docs/SRD_C65_CX65_M65_L25e_R1.2.pdf#page=40) | GPIO 57, five-edge |
| C72, CF75 | Present. CIM80S7B on the IrDA sheet of `TD_Repair_C72 Diagram Set_R1.0.pdf` and `CF75_schematics.PDF` (local service PDFs). | GPIO 57, five-edge |
| CX75, M75 | Present. CIM80S7B on both diagrams. The joint CX75/M75 service documentation describes the low-power port. [CX75 service diagram, p18](https://firmware.center/firmware/Siemens/CX75%20%28Phoenix%29/Service%20Docs/TD_Repair_CX75%20Diagram%20Set_R1%5B1%5D.0.PDF#page=18), [M75 service diagram, IrDA sheet](https://www.eserviceinfo.com/preview_html.php?fileid=24046&previewid=11704), [CX75/M75 service documentation](https://www.manualzz.com/doc/24434776/siemens-cx75--m75-mobile-phone-service-repair-documentation) | GPIO 57, five-edge |
| C75, ME75, SK65, SL65 | Present. See the C75 Aries service diagram hierarchy (IRDA 2650–2699), [ME75 user guide](https://www.mobilgyujtemeny.hu/letolt/User%20manual/Siemens/siemens_me75_usermanual_en.pdf#page=49), [SK65 operating manual](https://manualzz.com/doc/58772774/siemens-mobile-sk65-operating-manual), and [SL65 service repair documentation](https://www.manualslib.com/manual/2121968/Siemens-Sl65.html). Exact module part numbers are unverified here. | GPIO 57, five-edge |
| EL71, E71, S68 | No factory port. EL71 phone and logic diagrams, E71 diagram sets and connectivity menu documentation, S68 schematic fact 58. [EL71 board](board-el71.md), [E71 board](board-e71.md), [E71 user guide](https://www.manualslib.com/manual/1283818/Benq-Siemens-E71.html?page=67), [S68 board](board-s68.md) | Inherited GPIO 55 code |
| C81, M81, SL75 | Retail models lack a port. The C81 diagram has inherited IR net names. [C81 specifications](https://www.teltarif.de/handy/benq-siemens/c81/), [M81 launch specifications](https://mobilegazette.com/benq-siemens-m81-06x06x13.htm), [S75 and SL75 launch coverage](https://www.gsmarena.com/siemens_announces_s75_and_sl75-news-129.php) | Inherited GPIO 55 code |
| C6V (CV65) | Present. The Siemens C65/CV65/CT65 guide shows the optical port and describes IrDA activation. The exact transceiver in the analyzed C6V variant is unverified. [Siemens user guide](https://www.manualslib.com/manual/318745/Siemens-C65.html) | GPIO 57, short |
| CL61 | One documented prototype lacks IrDA. Population of other prototypes is unverified. [CL61 prototype hardware record](https://www.siesam.de/index.php?func=2&grp_id=600&han_id=1164&point=content_handy.php) | GPIO 55, five-edge |
| C68, C81F, E71A, M72, S120, S85/C1F0, X75 | Physical population unverified for these exact variants or development boards. | GPIO 55, five-edge |

On S75 the BRF6150 and optical module share GPIO 16. The BRF6150's TX route **from the
CPU to the controller** uses GPIO 110 for USART1 TX, whereas SIR uses GPIO 17. On S65 and
SP65 the circuit shows both IrDA signals on the shared nets. Put the other device in
its board-defined inactive state before switching the pins and USART mode. On SK65,
hold the BlueMoon controller RESET low to isolate its UART. This is specified in
[SK65 service repair, §8](https://firmware.center/firmware/Siemens/SK65%20%28Neo%29/Service%20Docs/SK65%20-%20SRD%20L2.5e.pdf#page=29).
A failed open, cancel, or stop needs the same pin and clock cleanup as normal close.
The FW89 accessory console on S75 and S66 uses USART0. [Bluetooth wiring and bring-up](bluetooth.md).

## GPIO resources and startup

GPIO register address is `0xF4300020 + 4 * pin`. S75 traces set ENAQ in the old value
before replacing the mux and direction. DATA is `0x0200`. The first three columns below
describe the stock resource table and the last column gives active S75 register values.

| Signal or use | SGOLD / SGOLDlite resource | SGOLD2 resource | S75 active register value |
|---|---|---|---|
| USART1 RXD, GPIO 16 ALT0 input | 7, config `0x0001` | 5, config `0x0001` | `0x0201` |
| USART1 TXD, GPIO 17 ALT0 output | 8, config `0x0010` | 6, config `0x0010` | `0x0210` |
| Manual SD, GPIO 57 or 55, push-pull | 11, config `0x4510` | 10, config `0x4510` | low `0x4510`, high `0x4710` |
| Manual TXD, GPIO 17, push-pull | 12, config `0x4510` | 11, config `0x4510` | low `0x4510`, high `0x4710` |
| Receive wake route, GPIO 16 ALT3 input | Board-dependent | 12, config `0x0004` | `0x0004` in idle listening |

SGOLD uses GPIO 57 (`RF_STR1`, register `0xF4300104`). SGOLD2 uses GPIO 55
(`T_OUT12`, register `0xF43000FC`) in these images. The SGOLD resource after the manual
TXD entry varies by family. The SGOLD2 table also includes the Bluetooth TX path on
GPIO 110 and the handshake pins. Neither CTS nor RTS is needed for optical transfer.
The S75 and S66 boot traces both have SD driven high at rest. S75 writes `0x0700` to
GPIO 55 at boot (PC `A01CD5B0`) and restores this value on close. Keep SD high while
unowned and during any USART1 reassignment.

### Five-edge startup (29 stock images)

1. Select the receive ALT0 route. Prepare the normal TXD route, then select manual SD
   low and manual TXD high. SGOLD's mode-1 GPIO selector first releases SD before
   the enable routine acquires it again.
2. Wait 2 µs, set TXD low, wait 2 µs, set SD high, wait 2 µs, set TXD high,
   wait 2 µs, set SD low, wait 2 µs, set TXD low, then wait 2 µs.
3. Restore the TXD ALT0 route while keeping SD low. Enable and configure USART1
   after the pin sequence.

The live S75v47 trace shows TXD low, SD high, TXD high, SD low and TXD low at guest
times 177.118682522, 177.118684512, 177.118686503, 177.118688493 and 177.118690483 s.
TXD returns to ALT0 at 177.118693224 s. See `usart1_enable_sir_transceiver` at
`A021FBFC` and the GPIO writer `A01CD9D4`. The SGOLD five-edge references include
C65 `A119D3C0` and S65 `A12B12EC`. The waveform was verified for S75 in the
emulator and read from stock instructions for the other images.

### Short startup (S66 and C6V)

1. Select normal RXD. Release SD and prepare the normal TXD route. Acquire manual
   SD low and manual TXD high.
2. Run the stock delay loop for 10 iterations, set SD high, run the same delay, set
   SD low, delay again, set TXD low, then run one more delay.
3. Restore TXD ALT0 with SD low and initialize USART1.

TXD stays high during the SD high pulse. The delay is an ARM busy loop of a compare,
conditional increment and conditional branch. Its duration depends on core and
instruction-fetch timing. Ghidra `S66/s66.bin` has
`usart1_enable_sir_transceiver` at `A12FCA60`, `irda_pin_delay_loop` at `A12FCB08`,
and `usart1_register_pin_resources` at `A12FC538`. The three pin-table fragments
registered by that routine are listed in the reference table. The edge order is
from stock code. The absolute S66/C6V timings need a hardware measurement.

## USART1 setup and lifetime

`irda_open_sir` passes the stock USART interface to `irda_open_driver`.
In the checked activation paths the hardware open is `USART_Open(1, 1, 4)`.
The arguments mean USART1, SIR and the 9600-baud selector. The board's SIR routing
happens in the mode-1 branch. In S75v47 this is `USART_Open` at `A01BE2BC`,
baud writes at `A01BE974` / `A01BE97C` and RX timeout write at `A01BBFFC`.

| Step | S75v47 evidence and FW89 requirement |
|---|---|
| Clock and mask | S75 writes `CLC=0x0200` at `+0x00` (RMC 2, 26 MHz from a 52 MHz FPI clock) and masks USART interrupts with `IMSC=0` at `+0x64`. Hold a clock configuration that preserves baud across the transfer. |
| Select SIR | `WHBCON=0x20` at `+0x50` sets REN. `CON=0x8802` at `+0x10` selects `M=2`, asynchronous IrDA 8-bit, one stop bit, FDE and running baud generator. The trace reads back `0x8812` with REN. Use the USART's SIR encoder and decoder with plain octets on the FIFO side. |
| Flow and FIFO | `FCCON=0x10` at `+0x5C` leaves both hardware flow-control enables clear. `RXFCON=TXFCON=0x0103` at `+0x40/+0x44` enables and flushes both FIFOs with threshold 1. Clear pending interrupt and receiver error flags before arming the transport. |
| Baud and pulse width | S75 writes `ABCON=0x08` and `WHBABCON=0x01` (CLRABEN). At 9600 it writes `BG=0x77` and `FDV=0x16B` at `+0x14/+0x18`. Using the 26 MHz module clock gives 9600.8 bit/s. S75 left `PMW` at zero in the observed run. The related Infineon ASC documentation identifies zero as the fixed 3/16-bit pulse-width selection. PMB887x optical pulse width remains unmeasured. [Infineon XC161 ASC, IrDA pulse width](https://device.report/m/2aafc8b640dc6d6eb1e65d6473a9fcf12fcab7b5b59beb880227aeebd8358f24.pdf#page=187). |
| Receive job | Stock ultimately writes `TMO=0x29` at `+0x7C` and `IMSC=0xB4` for RX, auto-baud start/detect flags and timeout. `0xB0` is seen with RX masked. Separate the byte/FIFO interrupts and receiver errors from the protocol timers. See [USART interrupts](usart.md) for the same register interface on USART0. |
| Rate and direction changes | Use the active module clock and `baud = f_module * (FDV or 512) / (512 * 16 * (BG + 1))` with an enabled fractional divider and 16× mode. Stop RX while transmitting, wait for the last bit to leave the shifter, and honor the negotiated turnaround guard before changing direction or baud. FIFO space and FIFO empty are insufficient for wire-end timing. The stock SIR job switches between receive and transmit around frame delivery and TX completion. |
| Idle listening | After about 5 s without a peer, S75 cancels the initial RX job, switches GPIO 16 to ALT3 and gates USART1 (`CLC=0`, PC `A01BC718`). SD stays low. The GPIO can still signal EXTI3; the wake path needs to restore the clock, RX ALT0 and saved USART configuration before rearming RX. The idle transition and later restore on manual disable were observed. Optical wake timing remains unmeasured. |
| Disable | If the module clock was gated, S75 restores it first at `A01BC750`. It then masks interrupts, clears `CON`, writes `WHBCON=0x0710`, clears `FCCON`, flushes both FIFOs and clears pending flags. It releases the pin resources, restores SD high and gates the clock. Abort pending TX/RX jobs and discard incomplete frames as part of teardown. See `irda_deactivate` `A02238B4`, `irda_close_sir` `A01C5B90` and `irda_close_driver` `A01C5A94`. S66 close references are `A11CECB4`, `A0A8DAA8` and `A0A8D9E4`. |

The USART1 VIC lines are 26 (TX), 27 (TB), 28 (RX), 29 (ERR), and 33 (TMO).
SGOLD2 GPIO 16 ALT3 is EXTI3 (VIC 51). Keep a failure path for overrun/framing errors
and clock acquisition failure. The S75 register values above are a traced configuration.
Select divisors from FW89's actual clock, and use the timeout and IRQs required by the
FW89 receive implementation. For the idle state and source of the IRQ indices see
the S75 GPIO trace at 182.113679155 s and the BSP VIC/SCU definitions.

## Framing and protocol interoperability

The USART turns serial bits into optical pulses. Implement the asynchronous IrDA link
wrapper over the byte stream and hand validated frames to IrLAP.

- At 9600 bit/s the stock initial link configuration uses 10 extra BOFs, byte
  `0xFF`. Follow the negotiated extra BOF count after connection. The frame envelope is
  XBOFs, BOF `0xC0`, IrLAP frame and FCS, then EOF `0xC1`.
- Compute the reflected 16-bit FCS over the unescaped IrLAP frame. Init is
  `0xFFFF`, reflected polynomial `0x8408`, final XOR `0xFFFF`. Append the low
  byte first. The check value for ASCII `123456789` is `0x906E`.
- Escape each `0x7D`, `0xC0` or `0xC1` in the frame and FCS as `0x7D`
  followed by the original byte XOR `0x20`. Resynchronize RX at an unescaped BOF
  following a framing error, timeout or overflow. Drop frames that fail FCS.
- Use 9600 bit/s for discovery and connection setup. The stock SIR capability
  mask `0x3E` covers 9600, 19200, 38400, 57600 and 115200. Switch rate and
  turnaround timing at the IrLAP negotiation boundary. `A081EB6C` contains the
  seven minimum-turnaround candidates 10000, 5000, 1000, 500, 100, 50 and 10
  (microseconds by the IrLAP parameter definition). Apply the peer's negotiated timing
  and window limits.
- Implement IrLAP discovery, connection and link transfer, IrLMP/IAS for service
  discovery, then the appropriate transport and service. For stock-style file
  exchange this includes TinyTP and OBEX push. Treat IrCOMM and any additional
  services as distinct IrLMP services. FW89's OBEX object handling can be reused
  above the new transport.

These framing facts are from `es89/EL71` at `irda_open_driver` (`A04C9870`),
`irda_sir_escape_bytes` (`A04C9038`), `irda_sir_queue_frame` (`A04C908C`),
`irda_sir_fcs16` (`A0539498`), the FCS table at `A0821812`, XBOF at `A081EB8E`,
and the capability routine at `A04C94CC`. Ghidra `IRDA_InitSDevice` at `A08E1DEC`
and `init_irda` at `A08BCB5C` anchor the stack. The IrDA protocol specification
defines discovery, retransmission, role and turnaround behavior. The optical
service manuals specify SIR through 115.2 kbit/s. [Vishay IrDA protocol overview](https://www.vishay.com/docs/82504/protocol.pdf),
[Vishay IrDA physical layer](https://www.vishay.com/docs/82513/physicallayer.pdf),
[Microchip MCP2150 IrLAP framing appendix](https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/22050B.pdf#page=57).

## Ghidra reference index

The projects are under `/workspace/ghidra-projects/`. One image per model or distinct
variant was selected from `/workspace/fullflashes-untracked/` and the available clean
dumps or existing projects. The survey used the SGOLD/SGOLDlite and SGOLD2 bootcore signatures and model records,
including the early X75 and separately identified SL75 flashes. AX75 uses E-GOLDlite
PMB7860 and is outside this survey. [AX75 level 2 service documentation](https://firmware.center/firmware/Siemens/AX75%20%28Pegasus%29/Service%20Docs/AX75%20-%20SM%20L2.pdf#page=11).
S85 is the bootcore tag of the local C1F0 image. The exact physical board population is unverified.
The hash identifies the analyzed file or imported program. Addresses are ARM virtual
addresses. SGOLD dispatch uses `usart1_select_gpio(5)` to reach the listed startup
routine. Early X75 also uses the selector (`A0458114`). Later SGOLD2 calls the startup routine directly.

| Model | Ghidra project/program | SHA-256 prefix | `irda_activate` | `irda_open_sir` | `irda_open_driver` | `USART_Open` | `usart1_enable_sir_transceiver` | Pin resource table |
|---|---|---|---|---|---|---|---|---|
| C65 | `C65/C65v56.bin` | `eadf85a1ad77` | A11618E0 | A1134138 | A1133E54 | A115DAA8 | A119D3C0 | A1228054 |
| C68 | `C68/Siemens_E71_prototyp(C68)_FullFlash_VER_00_…` | `aa7a1271e266` | A0777C38 | A074AC80 | A074A994 | A0748278 | A0777A2C | A0E42FC4 |
| C6V | `C6V/A0000000.bin` | `cda551c02ade` | A1329B74 | A1000CB4 | A10009D0 | A1320ECC | A135024C | A13851E8 |
| C72 | `C72/C72v22.bin` | `147d984a4ec7` | A116F774 | A113C840 | A113C55C | A123D164 | A125ABD0 | A123578C |
| C75 | `C75/A0000000.bin` | `31f91acd7923` | A0854F0C | A07BEFF0 | A07BED0C | A07E9D50 | A0890EB4 | A0A07C38 |
| C81 | `C81/c81_fixed_norm.bin` | `78d722acec0e` | A0222F04 | A01C5008 | A01C4D1C | A01BE310 | A021F350 | A0428A48 |
| C81F | `C81F/A0000000 C81F SW40.bin` | `8b61f97139a4` | A0220F3C | A01C3758 | A01C346C | A01BCA60 | A021D388 | A0438F5C |
| CF75 | `CF75/CF75v23.bin` | `445b2fa47a6c` | A085E0E4 | A07C66A0 | A07C63BC | A07F1400 | A0A406FC | A0A10F3C |
| CL61 | `CL61/cl61_2_(password_boot)_2019-03-16_00-09-16_from_00.bin` | `0e0c8b842a34` | A0760AB8 | A0A889B8 | A0A886CC | A00AE5C0 | A0420210 | A0E31700 |
| CX65 | `CX65/CX65_Kirill.bin` | `f4a1dbabecdd` | A124A29C | A121CFA8 | A121CCC4 | A1240264 | A1276764 | A12E4E6C |
| CX70 | `CX70/CX70_FW56_recalc_nosim.bin` | `b07b81a6b822` | A1175B94 | A11453E4 | A1145100 | A1243178 | A126036C | A123B058 |
| CX75 | `CX75/CX75-stock.bin` | `5f4925641d15` | A08B443C | A080F11C | A080EE38 | A0A99370 | A0AD1448 | A0CFEDB4 |
| E71 | `E71/E71v45.bin` | `39a9e1edf510` | A0532FF4 | A04C3794 | A04C34A8 | A04BCA9C | A052F440 | A0837B9C |
| E71A | `E71A/E71Av32_db129.2.bin` | `247ec481b09f` | A052E684 | A04C1558 | A04C126C | A04BA860 | A052AAD0 | A0830850 |
| EL71 | `es89/EL71` | `0c042e2956c6` | A053923C | A04C9B5C | A04C9870 | A04C2E64 | A0535688 | A0840250 |
| M65 | `M65/M65v58.bin` | `bdd9420d57ab` | A124AB4C | A121CBE4 | A121C900 | A1240B14 | A1277034 | A12E4BA4 |
| M72 | `M72/M72_SVN00_baseline_V133_05.12.06.bin` | `ad4b6eb6348b` | A00D4C58 | A03FE3FC | A03FE110 | A00AD1F8 | A0ADE880 | A0E5F43C |
| M75 | `M75/M75.bin` | `81f0bdcb4d5c` | A08B0308 | A080B884 | A080B5A0 | A0A94B38 | A0ACCD30 | A0CF9224 |
| M81 | `M81/M81_(Password_Boot)_2007-05-31_10-37-30_From_00 SW45.bin` | `c5f62a4d9204` | A0222D68 | A01C4FC0 | A01C4CD4 | A01BE2C8 | A021F1B4 | A042B790 |
| ME75 | `ME75/A0000000.bin` | `eef0886fa7d6` | A0854D68 | A07BEE68 | A07BEB84 | A07E9BAC | A0890604 | A0A064CC |
| S120 | `S120/S120-stock.bin` | `dee1a81e70c3` | A024DA64 | A01C54B8 | A01C51CC | A01BE0B8 | A0249E18 | A046F6D8 |
| S65 | `S65/S65v58.bin` | `1b472c292227` | A1267EEC | A1233FF8 | A1233D14 | A1262FAC | A12B12EC | A13156F0 |
| S66 | `S66/s66.bin` | `c965c3c0dee4` | A11CEC4C | A0A8D9DC | A0A8D6F8 | A100BE38 | A12FCA60 | A107BA48, A13E8990, A150C02C |
| S68 | `S68v52/S68v52.bin` | `e4294886869d` | A01EBD28 | A01861B4 | A0185EC8 | A017F4BC | A01E8174 | A03E6634 |
| S75 | `S75v47/rSIEMENS_S75_v47_clean.bin` | `89a5f6b7298f` | A022384C | A01C5A8C | A01C57A0 | A01BE2BC | A021FBFC | A041CC74 |
| S85 | `S85/C1F0.bin` | `a5ed23e33272` | A02333A8 | A01BD114 | A01BCE28 | A01B59A0 | A022F758 | A0481E60 |
| SK65 | `SK65/FULLFLASH_SK65 sw 50.bin` | `5cbcff63f123` | A09A757C | A0954CDC | A09549F8 | A097EBE4 | A09E47C0 | A0B50C60 |
| SL65 | `SL65/SL65v53.bin` | `fc58228cdcb9` | A125282C | A1221E64 | A1221B80 | A124910C | A1282004 | A12EB160 |
| SL75 | `SL75/SL75 SW52 Rus___A0000000.bin` | `ce3fbe81a950` | A02239B8 | A01C5B20 | A01C5834 | A01BE350 | A021FD68 | A0421678 |
| SP65 | `SP65/sp65-gti_(boxed)_2018-09-15_17-46-14_from_00.bin` | `afbbdd0c2c44` | A126147C | A122ECB8 | A122E9D4 | A125BF5C | A12AB828 | A130F338 |
| X75 | `X75/S75_v00_db21.2.bin` | `944cea453407` | A0117074 | A09BB4A0 | A09BB274 | A06D8288 | A045830C | A0335A34, A090A340, A0C174C8 |

For the two short-waveform images, the mode-1 selectors are `A12FC7CC` (S66) and
`A134FFB8` (C6V), and the delay loops are `A12FCB08` and `A13502F4`.
SGOLD and early X75 rows have byte resource id and pin fields followed by a 16-bit
mux value and a 32-bit acquisition field (8 bytes per row). Later SGOLD2 uses
16-bit id, pin and mux fields, a 16-bit pad, and the 32-bit field (12 bytes per row).
X75 registers the basic group, SD and manual TXD from three fragments through
`usart_register_pin_resources` `A0457F40`. The X75 resource IDs for RX, normal TX,
SD and manual TX are 5, 6, 9 and 10 respectively. For the mapping from the later
SGOLD2 table to the GPIO registers, see `es89/EL71` at
`portmgr_init` `A04D1890` and `A0535108`.

## Verification and open points

- Ghidra activation and GPIO routing were checked in the 31 indexed images. The S75
  stock MMIO sequence was reproduced in pmb887x-emu. The S66v34 clean stock
  emulator trace covers SD high at boot (`A1009F8C`), and Ghidra supplies the
  S66 startup and teardown paths.
- Verify electrical startup timing on stock S66/C6V and measure the SIR pulse
  width and idle-wake behavior on populated boards. Check the first usable byte
  after wake and the final transmitted pulse before turnaround or shutdown.
- The emulator has no optical link endpoint. Interoperability acceptance needs
  a second IrDA device for discovery in both roles, rate negotiation, a file push
  in each direction, error and timeout recovery, and ownership handover with
  Bluetooth on a shared board. For the runnable stock MMIO check see
  [IrDA emulator gap](../emu-gaps/2026-12-19-irda-optical-link.md).
