# Stock camera hardware on EL71, S75 and S66

| Handset | Sensor bus and power | Pixel route | Still capture | Flash |
|---|---|---|---|---|
| EL71 HWID 0x28 | PMB8876 camera I²C, GPIO113 enables 2.9 V, CLKOUT2 supplies MCLK | Sensor 8-bit parallel → PMB8876 CIF → SDRAM | CIF capture buffers, host-side image processing | GPIO63 enable, GPIO112 trigger |
| S75 | W2182 I²C, PMB8876 GPIO113 enables 2.9 V, W2182 supplies MCLK | Sensor 8-bit parallel → W2182 VIP → W2182 image pipeline/display or host transfer | W2182 video-capture and JPEG engine paths | W2182 GPIO3 enable, GPIO17 trigger, GPIO18 external trigger |
| S66 | S1D13716 I²C, S65-family schematic shows CAM_SENSOR_PD and separate camera rails | Sensor 8-bit parallel → Epson S1D13716 → panel directly for preview, serial DIF for host transfer | Bridge JPEG encoder and FIFO | Stock S66 flash hardware unverified |

All three use a sensor-control bus and separate pixel, sync and master-clock signals. Power, clock, register transport, buffer ownership, and flash routing are model-specific. The EL71 and S75 both contain PMB8876 CIF code. On the S75 schematic, pins that would carry the PMB8876 CIF camera inputs instead form part of the W2182 host bus. The sensor itself connects to the W2182.

## Firmware, addresses and confidence

| Label used here | Ghidra project and program | Image SHA-256 |
|---|---|---|
| EL71 | `ghidra-projects/es89/EL71.gpr`, `/EL71` (v45-addressed SE89 dump with RAM and SRAM) | `0c042e2956c600a9530e03d8727a289aa9bc00b20e8c0b2106188eb84a9713fb` |
| S75 | `ghidra-projects/S75v47/S75v47.gpr`, `/rSIEMENS_S75_v47_clean.bin` | `89a5f6b7298f7aad9321fc36f2a31bdc3d50a7546669e34d75d0e4eaee97bc04` |
| S66 | `ghidra-projects/S66/S66.gpr`, `/s66.bin` (Cingular p11) | `c965c3c0dee4e2fea20540acaa3a8f119011c3ff0554123dbc67cd49e018eb03` |

All firmware addresses are virtual flash or RAM addresses in Ghidra. Flash file offsets are `address - 0xA0000000`. Function names in the reference tables are reverse-engineering labels. Bridge register numbers are offsets in the bridge's own register map. An expression like `R &= ~mask` means a read-modify-write. This is static stock-code evidence except where a schematic or prior trace is cited. See the verification limits at the end for the remaining work.

## EL71, PMB8876 camera interface

### Wiring and power

EL71 diagram set p6/sheet 10, p18/sheet 35 and p22/sheet 49 show the following connections. The published board signal assignments and schematic cross-checks are in [board-el71.md](board-el71.md).

| Signal | PMB8876 | Camera flex X3500 or destination |
|---|---|---|
| D0–D7 | GPIO78–85 | Pins 3–10 |
| PCLK, HSYNC, VSYNC | GPIO86, 87, 88 | Pins 31, 33, 32 respectively |
| MCLK | GPIO89 / CLKOUT2 | Pin 30 |
| SDA, SCL | GPIO52, GPIO54 / I2C_2 | Pins 36, 35 |
| 2.9 V | GPIO113 / CIF_PD drives N3500 LP3985 VEN | DVDD_CAMERA, pin 34 |
| Flash | GPIO63 / DSPIN1, GPIO112 / I2S1_CLK1 | Sheet 49 drives FLASH_LED_K, pins 14/15, with VBOOST on the flex |

CIF port purposes at `A08719CC` are 14 consecutive 12-byte entries (purpose LE16, pin LE16, configuration LE32, final word). Purposes `0x109..0x110` use pins 78–85, config `0x11`. Purposes `0x111..0x113` use pins 86–88, config `0x1`. Purpose `0x114` is pin 89, config `0x10`. Purposes `0x115/0x116` are pins 90/113, config `0x500`. Resource acquire writes the old GPIO word with ENAQ (bit 15), then the new configuration, adding bit 9 for an initially high output. Linked flex pins identify GPIO113 as the supply gate even though its SoC name is CIF_PD. See `gpio_resource_acquire` at `A04D181C` and the level helper `A04D1B6C`.

`A06030D4` allocates two independent clock requests, CLKOUT2 and CAMIF-AHBPER, registers the pin table, and installs IRQs 138–140. `A06035A4` acquires all 14 pins low where applicable, requests AHBPER level 5, initializes CIF and primes the interrupt status. `A0603874(on, level)` sets CLKOUT2 level 0, drives purpose `0x116` high, then selects the requested MCLK. The stock factory commands at `A0522578` identify levels 1, 2 and 3 as 12, 24 and 48 MHz. The probe uses level 1 (`A0606A30`). Normal startup uses level 1 for either OmniVision module (`A06E9358/A06E9C14`) and level 3 for Micron (`A06EA5AC`). CLKOUT2 uses PHASE4 (96 MHz in stock) and CGU_CON3 enable bit 16 with divider bits 21:20. `A0603874(0,0)` switches off MCLK before setting the supply gate low. `A0603764` masks and clears the CIF sources, drops AHBPER to level 0 and releases the pin purposes. See [clocks.md](clocks.md) and `pmb887x-dev/lib/data/modules/CGU.cfg`.

Stock also takes a board-selected power-service resource before CIF power-on and releases it after clock/pin shutdown. `A051A6A4` checks the selected resource, takes it and sets mode 0 before `A06035A4`. `A051A73C` does the same for normal startup. The selector is `A01AA618`, with its camera pointer slot `A8E072E8`, and release is `A01A52A4` from `A051A644`. The voltage-gate path above is independently visible in the schematic and GPIO code. The power-service resource's final board writes still require attribution.

### Probe and sensor tables

| Stock sensor | Board selection | Probe on the wire | Normal initialization and table writer |
|---|---|---|---|
| 9, OmniVision OV9650 | HWIDs 0x27, 0x28, 0x2D | 8-bit reads of 0x0A/0x0B expect 0x96/0x52. Firmware bus address 0xB0. | Constructor `A06E8DEC`, setup `A06E8F58`, byte-pair executor `A06E8EF0`, EEPROM overlays `A077D0CC` |
| 10, Micron MT9M111-family | HWIDs 0x27, 0x28, 0x2D | Write page 0 through register 0xF0 with two zero bytes. Read 0xFF as MSB then LSB, expect 0x143A. Firmware bus address 0xDD. | Constructor `A06E9F64`, setup `A06EA168`, paged table executor `A06EA0C4`, EEPROM overlays `A077D9FC` |
| 8, OmniVision OV9655 | HWID 0x2D, the shared binary's E71 branch | 8-bit reads of 0x0A/0x0B expect 0x96/0x57. Firmware bus address 0xB0. | Constructor `A06E96A8`, setup `A06E9814`, byte-pair executor `A06E97AC`, EEPROM overlays `A077D564` |

`A060695C` picks ordered lists `[9,10,0]` for HWIDs 0x27/0x28, `[8,9,10,0]` for 0x2D, and a null pointer otherwise. Tables start at `A083E910`. `A060698C` stops at the first passing probe and caches the sensor. Capabilities (`A0606D20`, table `A083E928`) are `0x2721BB` for 0x27/0x28, `0x2721AB` for 0x2D and zero for other HWIDs. `A051A6A4` powers down again after probing. The active-session power-up uses the selected sensor's clock request from vtable slot `+0x28`, calls its slot `+0x10` then setup slot `+0x14`, and unwinds on error. Relative vtables are `A08063A0` (9), `A08063D4` (8), `A08061C0` (10). An entry is a signed LE32 displacement from the vtable base.

`A077CF60` sets the camera register-read transaction flag and creates the completion semaphore. OmniVision probe/constructor use flag 4 and Micron uses flag 0. `A077CFA8` submits register write with flag 0. `A077D030` submits a register read with the selected flag. Both submit register, data pointer and byte count and wait for the completion callback. `A077D0BC` destroys the semaphore. The seven-bit sensor identities are 0x30 and 0x5D respectively. Preserve the selected SCCB/I²C transaction style, including the address phase and big-endian two-byte payload for Micron. The physical address mapping and transfer flag are distinct from the ID data. [MT9M111 datasheet](https://files.niemo.de/aptina_pdfs/MT9M111_DG_A.book.pdf)

| Sensor | ROM descriptor array | Loaded RAM descriptors | First table |
|---|---|---|---|
| 9 | `A12EC84C`, 29 entries | `A8F63090` | `A088A94F`, 0x87 byte pairs |
| 8 | `A12EC934`, 29 entries | `A8F63178` | `A088AC52`, 0x99 byte pairs |
| 10 | `A12ECA1C`, 26 entries | `A8F63260` | `A088AE97`, 0x72 four-byte entries |

Each descriptor has an LE32 flash pointer and a count consumed as a byte at offset 4, stride 8. For OmniVision the table entry is `reg,value`, with `FF,n` sleeping n OS ticks. Default OV9650 starts `12=80`, delay 2, `12=80`, delay 2. Default OV9655 starts `12=80`, delay 4. For Micron entries are `reg,page,lo,hi`. When the page changes, write `F0=00,page`, then write the register with payload `hi,lo`. `FF,FF,lo,hi` sleeps the LE16 count in ticks. The first Micron entry writes 0x0029 to register 0x0D, page 0.

Use the ROM descriptor bases to recover complete sequences from the corresponding stock file. The RAM entries are mutable. EEPROM block `0x0131` can replace individual sequences after checking sensor and format version. The stock's own overlay handlers are listed in the probe table. Preserve the per-sensor table choice and timing, including mode changes. An OV9650 table is not a suitable generic replacement for the OV9655 or Micron table.

### CIF setup, capture and teardown

CIF is at `0xF7000000`, PMB8876 ID `0xF052C012`. The register offsets below are relative to this base. All accesses in this sequence are 32-bit. The defaults are ordered as in `A06035A4`.

| Order | Offset | Write or RMW | Reference |
|---|---:|---|---|
| 1 | 0x00 | `(R & 0x00FF003E) \| 0x100` | `A0603588` |
| 2 | 0x24 | `(R & 0x7EF) \| 0x10` | `A0603518(1)` |
| 3 | 0x24 | `R & 0x7F9` | `A06034A4(0)` |
| 4 | 0x24 | `(R & 0x3FF) \| 0x400` | `A0603434(1)` |
| 5 | 0x24 | `(R & 0x7FE) \| 1` | `A06033C4(1)` |
| 6 | 0x24 | `(R & 0x67F) \| 0x100` | `A0603350(2)` |
| 7 | 0x20 | `(R & 0xF1F) \| 0x80` | `A06032DC(4)` |
| 8 | 0x20 | `R & 0xDFF` | `A060326C(0)` |
| 9 | 0x20 | `(R & 0x3FF) \| 0x800` | `A06031FC(2)` |
| 10 | IRQ regs | `A4 &= ~7`, `AC \|= 7`, `90 &= ~7`, `98 \|= 7`, `90 \|= 6`, `A4 \|= 7` | `A06036D8..A060371C`, helpers `A0548668/A0548690` |

The register mask literals are at `A0603734..A060374C`. See the interrupt handler at `A0602A64` for the distinction between CIF-local pending/mask and platform IRQ servicing. Use the same ownership and acknowledgment ordering before enabling capture.

1. Set the sensor mode first, then configure the CIF crop and output. `A0603B40` derives even crop origins/heights, width aligned to 32, and an optional reduced output. It aligns output width to 16 for requests below 177 pixels, otherwise to 32, and takes the reduction branch only for a smaller, nonzero output of at most 352 × 288. `A0603CE8` writes crop X, Y, width and height to +0x80, +0x84, +0x88 and +0x8C. It sets +0x20 bit 8, writes the horizontal and vertical fixed-point scale quotients to +0x70/+0x74, copies output width to +0x48/+0x7C, sets +0x20 bit 4 for the reduced branch and inserts the format field at bit 5. The helper at `A0FBC694` takes divisor in r0, dividend in r1. Stock computes `(output_width << 22) / crop_width` and `(output_height << 22) / crop_height` with a 32-bit shift, checked at `A0603DB8..A0603DD8`. Format values 4 and 5 are lowered to 2 and 3 when output area exceeds `0x6300` pixels.
2. Queue a writable image buffer before starting. One stock descriptor is 0x20 bytes. Four output address words at descriptor +4, +8, +0xC and +0x10 are copied to +0x2C, +0x30, +0x34 and +0x38 in that order. Descriptor +0x14 is a timestamp and +0x18 is valid. `A0519C78` shows the stock's plane layout starting at buffer plus the allocator-provided offset. For its 3/2-sized planar path with a clean division, the starts are `base + offset`, `base + offset + size - (size/3)`, and that second address plus `(size/3)/2`. Keep DMA backing memory live until completion and synchronize the CPU cache at the ownership boundaries. The stock cleans the capture span before submission at `A0519DD0`. Descriptor enqueue is `A06038EC`, software ring base `A8EA8110`, eight slots, 0x20 stride, current/next/producer indices at +0x100/+0x104/+0x108 and free count +0x10C. Ring indices wrap with `& 7`.
3. Start with `A060397C(mode)`. Modes 1 and 3 require a valid next descriptor and load the address registers. Set mode via `(+0x20 & 0xFF9) | (mode << 1)`. Mode 0 stops. The ISR defers work to `A0602C3C`. Pending mask bits 0, 1 and 2 feed the buffer advance, frame completion and error paths respectively. At buffer advance `A0602AC8` can preload the next addresses. Frame completion retires the descriptor in `A0602BA8` and invokes the registered consumer callback. Error details come from +0x94 bits 1 and 2. Three source names in the PMB8876 signal list are MBL, FRAME and ERR. Stock IRQ install order is 139, 138, 140.
4. On stop, request mode 0 and use +0x28 bit 16 as the busy check before recycling buffers. `A0603A54` waits with a deadline of approximately 0x7A120 in the stock timer helper's units, returns outstanding descriptors through the callbacks when idle and reinitializes the ring. The combined shutdown at `A051A644` first drops sensor MCLK and power through `A0603874(0,0)`, then drains CIF, masks/releases CIF and releases the power-service resource. A buffer still owned by active hardware must remain allocated through drain or reset.

Stock viewfinder and recording both start CIF mode 3, after queue setup and a successful crop/format write (`A051A890` for viewfinder, `A051AD98` for recording). Recording first selects sensor mode 6 through vtable +0x20. The still preparation at `A051AA98` stops the stream, changes sensor mode to 3, 4 or 5 according to request flags, configures the crop and one still buffer, clears the callbacks, then selects CIF mode 2. The actual trigger at `A051AD50` installs the frame callback and writes CIF mode 1 with the queued addresses. The cancel/reset path at `A051AFC4` stops, drains and restores sensor mode 0. These are distinct transitions, so mode 2 is a preparation state, while mode 1 takes the single frame.

The stock geometry table is `A0819A34` with 0x20-byte stride (`A051AFB8` and the loaded pointer at `A8F5918C`). Input width and height are LE32 at +8/+0xC. The stock default requested format is 4 (`A051A14C`), with the large-area fallback in `A0603B40`. The callbacks installed by `A0603E34/A0603E44/A0603E50` carry the frame completion, buffer-pressure and error contexts respectively. Sensor-mode transitions are exposed by relative vtable slot +0x20 (`A06E91C0` for OV9650, `A06E9A7C` for OV9655, `A06EA3F0` for MT9M111).

### Flash output

Only HWIDs 0x27 and 0x28 take the EL71 flash path. `A0521424` claims purpose 0x59 (GPIO63, manual output) and 0x5B (GPIO112, alternate output 5). The GPIO112 manual purpose 0x5A is used by `A0521674` for a direct trigger level. `A052160C` changes GPIO63 enable. `A0521734` switches 112 back to alternate output, installs the timer pulse schedule, and uses stock timing values 2000 and 320000 from the configuration at `A0521C50` through its pointer. `A0521A10` disables the output, disarms the timer and releases the pins. Start preview and verify capture with flash disabled. The flash cathode switch shares the LED boost supply with the other lights.

## S75, ATI W2182

### Board topology and bridge setup

S75 sheet 35 routes camera-clock, PCLK, D0–D7, SDA/SCL and HSYNC/VSYNC from X3500 to sheet 54, the W2182. X3500 uses pin 20 for DVDD_CAMERA, 4 for PCLK, 2 for MCLK, 6/7 for SDA/SCL, 19 down to 12 for D0–D7, and 9/10 for HSYNC/VSYNC. GPIO113/CIF_PD still enables the 2.9 V N3500 regulator. PMB8876 GPIO78–85 are W2182 DQ0–7, GPIO86 is WAITB, GPIO87 is DIF_BYPASS, GPIO89 is DIF_RESET and GPIO90 is MM_INT0. This explains why the internal CIF can be present in the binary while the S75 capture path uses the companion chip. Stock peripheral configuration at `A0434C9C` is three words `{1,1,0}` consumed by `A02B12DC`, which leaves the internal CIF request off. The separate direct-CIF code remains useful for comparison by using `A031E3B8` (init), `A031E81C` (start), `A031E8C4` (drain), `A031EBE0` (window setup) and `A031E578` (release). [Siemens S75 service schematic](https://firmware.center/firmware/Siemens/S75%20%28Minos%29/Service%20Docs/TD_Repair_L2.5_S75_R1.0.pdf#page=34)

The shared bridge startup, including CLK32K, MM_EN, reset and MMICIF bus timing, is in [w2182.md](w2182.md), facts 1–14, 26 and 64–67. Those steps are prerequisites for camera I/O. The bridge identifies as `0x574B1002` and the setup expects index 4 = 0x01 and index 5 = 0x11. V47 data window `0xFA000000`, library select/status `0xFA020000`. `A03F106C` selects 16-bit mode 0, writes 32-bit command `0x10000 + reg`, then 32-bit value. `A03F0FFC` selects mode 0, sends the command, polls bit 7, then reads a 32-bit result. The separate startup/ID path uses status window `0xFA0F0000`. Keep bridge display and camera users serialized.

### Probe, sensor scripts and W2182 I²C

1. Create a bridge context with the camera use requested and take the bus (`A0206F24 → A02AD00C`). `A02080E0` raises the camera supply through `A02B10B0(1)` (purpose 0xF3, GPIO113), waits 0x15 stock ticks, then prepares the W2182 camera path via `A02AC750`. It drops the supply at `A020810C` after probing. Session-time power and sensor enable are separate from that short detect window. `A02AC750` supplies 12,000,000 Hz to the W2182 VIP clock property 0xA004 unless the OEM sensor word is 0x3A14, when it supplies 48,000,000 Hz. It supplies 1 to property 0xA005 and waits 15,000 in the library delay helper. The clock property literals are at `A02ACAB8..A02ACAC8`.
2. `A02ADD6C` selects the sensor candidate list for HWIDs 0x20, 0x25 and 0x2E. Both initialized arrays have the same stock contents, `[A0434C28, A0434C70, 0]`. Flash initializer copies are `A13AA3C8` and `A13AA3D4`, loaded at `A8E93004` and `A8E93010`. `A0208030` probes in order, runs the first successful candidate's setup callback, and retains its descriptor pointer. For other HWIDs the selector returns null.
3. The sensor I²C reads used for identification are a write transaction followed by a read transaction. Register/device bytes below are on-wire bytes where specified. `A0364C84` and `A0364CF8` increase the address byte by one for the read phase. `A02AC6C0/A02AC720` serialize the transaction on the W2182 context.

| ID | Module | Probe | Setup, descriptors |
|---|---|---|---|
| 9 | OmniVision OV9650 | Write address byte 0x60, register 0x0A, read two bytes via address 0x61. Expect 0x96, 0x52. Record carries 0x0A/0x0B and expected ID 0x5296 as a little-endian word from the first byte. | `A0316D30` probe, `A0317918` setup. Sensor record `A0434C28`. Default table array `A13B0F20` → RAM `A8E99B5C`. First table `A043DB08`, 0x8B entries. |
| 10 | SEMCO AU70 (stock module string), 0x143A paged protocol | Write `F0 00 00` using address byte 0xBA, select register 0xFF, read two bytes via 0xBB. Expect 0x14, 0x3A. | `A03181D0` probe, `A0318674` setup. Sensor record `A0434C70`. Default table array `A13B1008` → RAM `A8E99C44`. First table `A043DEEE`, 0x72 entries. |

The sensor table descriptors are eight bytes (LE32 pointer, entry count at +4). OV9650 uses byte pairs with delays, AU70 uses paged four-byte entries with a big-endian bus value. The parsers are `A0364DB8` and `A0364E64`. OV9650 starts with `12=80`, delay 4, repeated, compared with delay 2 on EL71. AU70 starts with page 0 `0D=0029`, as the EL71 Micron path does. Use S75's table addresses for S75. Probe also installs the active sensor ID for the bridge OEM parameter query `A0316874`, which copies one of two 16-byte records at `A0434BF0`. ID 9 gets `{0x13CCC,1000,800,1}`, ID 10 gets `{0x103BC,1000,800,1}`. The four fields are copied as a unit by stock. The meanings of individual fields still require confirmation.

| W2182 register | Stock camera I²C operation |
|---|---|
| 0xF10 | Write each bus address, subaddress and outgoing data byte to the FIFO, in order. For a completed read, read the received bytes from this register. |
| 0xF0C | `(R & 0xFFFFF8E0) \| (data_length & 0x1F) \| ((prefix_length & 7) << 8)`. Stock allows at most two prefix bytes and 16 total bytes per operation. |
| 0xF08 | Set/clear bits 8 and 9 according to descriptor flags at +0x14 (a clear flag sets the respective bit). Read command ORs 0x1400. Write command clears bit 10 and sets bit 12. |
| 0xF08 completion | Poll completion/error bits 0–2 with a bound derived from total length. The handler separately waits for bit 12 to clear, writes status OR 7, and waits for acknowledgment while all three low bits are set, with a bound near 10,000 polls. Read data only on successful completed read. |

References are `A0354DF4` (read), `A0354F84` (write), `A0354C50` (completion). Register literals are `A0355350` and `A035535C`. The documented boot harness observes I²C FIFO writes on stock v47 and its responses are synthetic. See [w2182.md](w2182.md), fact 64.

### Viewfinder, still capture and flash

- The normal preview entry `A02073A4` configures the capture context, selects input and output rectangles, and supplies display destination geometry. Stock converts inclusive bounds to exclusive ends. Zoom modes 1–4 scale sensor coordinates by 2, 4, 8 or 16 with a 32-line vertical bias before programming the input rectangle. The W2182 capture open path is `A03CE698 → A03E3E64`. The input enable operation at `A03CAC90` writes bit 7 of 0x810. Runtime capture starts via `A03CF6AC → A03E2CB4`, and `A03CB10C` is the 0x820 bit-0 VIP run switch. Configure the VIP buffers and routes before enabling streaming. `A03E2CB4` polls status 0x1350 with mask 0x1F on the continuous path, or bit 0 on the other path, before considering the pipeline started.
- Stock allocates or looks up W2182-managed buffers before capture. `A03E7EEC` reads completed-buffer status 0x1350, uses bits 6:5 for the selected buffer and low event bits for completion, rotates buffer state and calls the consumer with the selected handle. The special JPEG-stream case polls the completion path and consults 0xC20 for progress. Physical addresses are resolved by the bridge buffer service. The handle is not a PMB8876 CIF DMA destination.
- The still-JPEG path is `A03CF814 → A03E37CC`. It looks up the current capture buffer and JPEG destination, derives the image dimensions and crop, selects the active buffer from 0x1350 when using a set, locks the JPEG engine, and submits the source configuration via command 8 (0x60-byte request) then destination via command 9 (4-byte request). It writes 0x1FFFFFFF to 0x139C and releases the engine. The bridge encoder command dispatcher `A035B0C8` sends command 8 to `A03964B8` and stores the command 9 destination in the encoder context via `A0396F2C`. `A03964B8` programs source and output geometry through `A0399150` and `A0399014`. Source planes are in the low 24 bits of the words at 0x13A4, 0x13A8 and 0x13AC (`A0397234`), and the backing buffers are resolved through `A0359FA4/A035A054`. Encoder control 0xC10 uses bits 3:1 for the selected source operating mode (`A0393F04`), bits 5:4 for output sampling (`A0394090`), bits 9:8 for the selected encoder operation (`A0394020`), and bits 12:10 for quality-table selection (`A039598C`). The captured data remains in W2182-managed memory until the host-transfer path reads it.
- Stop at `A03CFAD0 → A03E3AF4`. Disable VIP run, wait for 0x1350 bit 8 and normally 0x139C bit 8, with 50 poll attempts. The library wait value is 10000. Then disable active DMA/interrupt state and clear status at 0x13E8, 0x1350 and 0x139C. The forced reset at `A03E48EC` pulses bits 0x408 in 0x148 and bit 0 in 0xC10. Release the sensor, bus and buffer handles only after quiescence.
- W2182 GPIO3, 17 and 18 start as outputs low, and are the LED enable, trigger and external trigger respectively. The bridge GPIO layouts, pin mux and LED boost dependency are in [w2182.md](w2182.md), facts 13–14 and 37, and [board-s75.md](board-s75.md), facts 25–32 and 45–47. At capture time `A03E5FF0` queries OEM property 0x12, applies flash timing (`A03E5B18`) and sets 0x858 bit 0. It is called from `A03CF6AC` when flash is requested. `A03E6174` clears the flash state. The camera flash shares the boost supply with the display backlight, so the idle-low pin setup must precede enabling the boost.

## S66, Epson S1D13716

The S65-family service circuit names the camera/graphics bridge D3501, its host serial link, panel link, camera pixel bus and separate I²C bus. The S66 p11 binary's serial DIF operations and camera registers match the architecture. The normal display can be transparent through the bridge. Stock viewfinder mode sends resized camera pixels from the bridge to the panel, while still output returns through the host serial bus. The S1D13716 supports YUV input, a resizer and hardware JPEG encoding. S65 schematic wiring is family evidence for S66, whose exact camera flex revision was not inspected. [Siemens S65 repair manual, camera interface](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65%20-%20SRD%20L2.5e.pdf#page=28) · [Epson S1D13716 product brief](https://www.mikrocontroller.net/attachment/10212/x53ac001.pdf)

### Serial transport, power and detection

Wake the shared bridge before accessing the sensor. Bridge wake `A12E522C` and identification (`reg 0x0000 & 0xFC == 0x68`), plus CLK32K, GPIO54/25 select/RS and GPIO58 panel select, are documented in [sgold-s66-card.md](sgold-s66-card.md), facts 1–10. Use `bridge_reg_write` at `A096E7B0` and `bridge_reg_read` at `A096E8D4` as the serial wire reference. The write sends command 0, register, value. The read sends 0x4000, register, dummy zero and finally a read word clocked by 0x8000. Register words are 16-bit. The stock arbitrates those transactions against active display pixel DMA. Do not power off the shared bridge while panel or card work still holds it.

Camera sensor bring-up sequence at `A0B30B28`, with an OS tick of about 4.6 ms:

1. Clear 0x030C bit 1, set 0x030C bit 0, sleep 6 ticks.
2. Clear 0x0110 bit 3, sleep 6 ticks.
3. Set 0x030C bit 1, sleep 0x62 ticks.
4. I²C setup through `A096F174(0)` and `A096F15C`: OR 0x0700 and then 0x0880 into bridge 0x0180.
5. Probe the board-selected sensor array (`A0B30ACC`, provider `A0ABAF9C`), with the candidate's function pointer at +0x10. On success write clock/input fields from descriptor +8 and +0xC via `A096EB10`, then run its init at descriptor +0x14. On failure set 0x0110 bit 3 and clear 0x030C bit 0.

The production S66 accepts mobile type **6** (`hwid_check` at `A140BF28`). Type 6 selects `A87284F8` with count 2. The initializer at `A009D840` has `[A0C1D048, A15A5A50]` in that order. The ROM-to-RAM map at `A0837EA0` copies from `A0095348` to `A8720000`, which establishes this mapping even without a camera RAM dump. Read the entries' +2 and +4 halfwords for sensor dimensions and +6/+7 bytes for bus address and probe register.

| Active sensor | Record and geometry | Probe | Init and mode tables |
|---|---|---|---|
| 7, OmniVision OV9640-family | `A0C1D048`, 1280 × 1024, device 0x30 | `A11D3798` reads 0x0A, expects 0x96, caches 0x0B and manufacturer bytes from 0x1C/0x1D. EEPROM block 0x0131 can replace register tables for sensor ID 7, format 1. | `A11D3AA0` writes OV register/value pairs via `A11D3A7C`. Init table descriptor RAM order is `A872597C, A87259FC, A8725984, A87259D4, A87259F4`. The same scatter map gives ROM descriptors `A009ACC4, A009AD44, A009ACCC, A009AD1C, A009AD3C`. Descriptor is a LE32 pointer and LE16 byte count, stride 8. First script `A0CB6EBD`, 0xC4 bytes. Mode callback `A11D3FE4`. |
| 6, SEMCO AU70-family | `A15A5A50`, 1280 × 960, device 0x45 | `A0ABB050` reads device 0x45 register 0x0A, queries indirect sensor property 0x60 through `A0ABCDD0`, and accepts values 0x0E or 0x0F. The latter has a further subtype check (`A0ABB030`). EEPROM block 0x0131 with sensor ID 6 can override table descriptors. | `A0ABBA48` initializes the bridge-connected module, with a command prelude through `A0ABB9E8` followed by LE16 register/value entries through `A0ABB4D0`. Only the low data byte is transmitted, with a 16-bit subaddress. The indirect command prelude writes 0 to 0x2221, the command to 0x2223 and value to 0x2224. An indirect read writes the command to 0x2223 and 0 to 0x2226, polls 0x2226 until nonzero with a 100-iteration bound, then reads 0x2225. Default descriptor base `A872850C` (ROM `A009D854`), beginning with `A0B8C5AA`, 0x74 bytes. Selected module subtype can replace these pointers with the alternate tables at `A15A54EA` and following. Mode callback `A0ABBDFC`. |

The shared stock binary also has a CIF-size candidate array. Mobile types 7–10 use `A87284F0` (ROM `A009D838`), Hitachi then Agilent. Types 0–5, 11 and 12 point to a separate three-record VGA array at `A8728500`. Those are different mobile types from a production S66. See [sgold-hwid.md](sgold-hwid.md), facts 4–7.

| Sensor ID | Module and reference | Probe | Init and modes |
|---|---|---|---|
| 4 | Agilent ADCM1700, descriptor `A0B00BB4`, name `A0B00945` | `A14D6AD8` reads 7-bit device 0x51 register 0 through bridge. The shim uses read completion as success. | `A14D6D08` configures the bus, checks internal register 4, writes 90 LE16 register/value pairs from `A0B0095A`, writes internal reg 2 = 4 and polls its readback at 4-tick intervals, then selects page 0 and writes sensor reg 4 = 1. Per-register access at `A14D6B04/A14D6BCC` selects page through 0xFE with `address >> 7` and uses subaddress `(address & 0x7F) << 1` with bit 0 set for reads. |
| 5 | Hitachi HAM49002H0-family, descriptor `A0B00C34`, name `A0B00BF8` | `A10E6E8C` reads device 0x3C register 4, expects 0x13. | `A10E6F60` configures I²C, tests sensor reg 0x3C for value 1, conditionally writes `3D=01` and waits 0x16 ticks, applies five byte pairs at `A0B00C0F` with one tick between them, then writes `3D=00`. |

These CIF records both advertise 352 × 288. The S66 mobile-type check selects the SXGA list below. The CIF records remain useful only when analyzing other mobile types in the shared binary. The sensor modes for preview and still are selected at `A0B30C74`, calling descriptor slot +0x30. Sensor read/write command builders and crop/format tables differ by module.

### Bridge sensor bus

For one-byte read with 8-bit subaddress (`A096F1FC`), each command below polls 0x0180 bit 0 clear after writing 0x0182.

| Step | 0x0188 data | 0x0184 control | 0x0182 command |
|---|---|---:|---:|
| 1 | `7-bit address << 1` | 3 | 1 |
| 2 | subaddress | 1 | 1 |
| 3 | `(address << 1) \| 1` | 3 | 1 |
| 4 | leave unchanged | 1 | 7 |

Read the byte from 0x0186 after step 4. For a one-byte write (`A096F49C`), send the shifted address with control 3, the subaddress with control 0, then data with control 1. Each command is 1. Check 0x0180 bit 1 clear after the data command. The 16-bit subaddress versions (`A096F2FC/A096F56C`) send its high byte first with control 0, followed by the low byte. The read routine also issues an intermediate command 3 with control 0 before reading its first byte and issuing the final command 7. See the assembly at `A096F2FC` for exact FIFO-read order in that branch. Use bounded busy waits and preserve the serial bus lock.

### Preview

1. Preview request 2 of the stock hardware dispatcher `A10A10C0` calls `A12E60AC`. It clears 0x003C bit 0, takes the display bridge, sets 0x0240 bit 14, clears 0x2050 bit 15, writes 0x0114 = 1 then 8, and sets 0x0110 bit 0.
2. `A12E5660` uses the sensor/display descriptor for I/O mode, interface polarity and format. It writes 0x0202 = 0x0800, writes 0x0030 with 0x0101, 0x0201 or 0x0301, 0x0032/0x003C = 0, 0x0058 = 0x41 and 0x005A = 0xAF, then 0x005C with a combination from the width class, sync flags and the low two format bits. The 8-bit input starts that field at 0, 9-bit at 0x20 and 16-bit at 0x80. The two low bits are conditional on the descriptor sync flags. The exact display branch depends on panel state. See `A12E4C98` for the panel-specific serial control sequence.
3. `A12E6C30` supplies the bridge display buffer and offsets. Normal path starts at zero in 0x0210/0x0212, writes 0x0216 = 0x0108 and 0x0218 = 0xB580, then 0x021A = 0, 0x021E = 0x0100, 0x0242 = 0xB580, 0x0244 = 0, 0x022A/0x0246 = 0x1580 and 0x022C/0x0248 = 1. Literal block `A12E6E28`.
4. `A12E583C` gets a panel/sensor-specific crop from `A12FC364`, sets 0x094E low bits to 1, programs the resize factors equally in the low 6 bits of both bytes of 0x094C, and writes the inclusive crop in order to 0x0944, 0x0946, 0x0948 and 0x094A through `A096EC98`. It programs 0x0220=2, 0x0222=0x28, 0x0224=0x81, 0x0226=0x87, 0x0200=0x1335, 0x0208=8, 0x0328=1, 0x0240=0x25 and sets the resizer control at 0x0940. The Epson side pushes the viewfinder to its panel interface. The PMB8875 does not receive each preview pixel.
5. Start/route ORs 0xC000 into 0x2050, then sets 0x0940 bits 0 and 7, writing 0x0100=1, 0x0110=0x0401, 0x0980=0, and programming interrupt/bridge state including 0x0A06=0xFF, 0x0A08=0 and 0x0A20=0x2000. The exact ordering of route writes is at `A12E6160..A12E6274`, literals `A12E6A54`.
6. Preview stop request 3 uses `A12E63B4`: clear 0x003C bit 0, write 0x0114=8 and poll 0x0A06 bit 3 for up to 50 one-tick sleeps. Clear 0x0940 bit 0 and restore the display path. Other requests can stop preview before switching to JPEG. See register literals below and the Epson sibling register map for context. [Epson S1D13719 register map](https://media.digikey.com/pdf/data%20sheets/epson%20pdfs/s1d13719_spec_rev1.5.pdf#page=116)

### JPEG output

`A10A10C0` request 4 stops preview, selects the still sensor mode (mode 3, 4 or 6 according to the capture request), and calls `A12E5C1C`. The JPEG path uses bridge-generated bytes.

| Phase | Stock operation and reference |
|---|---|
| Seed the encoder | `A0A0D454` takes the resizer/encoder path with 0x0240 bit 14, sets 0x0940 to `(R & 0x18) \| 1`, clears JPEG state and loads tables. Program six tables into registers stepping by two, respectively `{1200: A0C1E322, 1280: A0C1E362, 1400: A12304F8, 1440: A15A4F76, 1600: A15A5028, 1640: A163AB16}` with entry counts `{0x40,0x40,0x1C,0xB2,0x1C,0xB2}`. `A096ED30` writes one byte as a 16-bit register value. |
| Geometry and start | `A0A0D454` sets 0x0F04 to selected value 0xC4, 0x32 or 0x8F and takes dimensions from the six-byte entries at `A1633404`, indexed by sensor input selection and requested still mode. Height/width bytes go to 0x100E–0x1014 (high then low for each). It writes 0x0980=0x81, 0x09A4=0x3D, zeros 0x09B0/0x09B2, writes 0x09A0=4 then 0x20 and sets 0x0960 bits 0 and 7. |
| Trigger and wait | `A12E5C1C` writes 0x0114=8 then 2, arms the bridge path, waits frame boundaries through `A12E4E1C` and triggers 0x0114=4 through `A096EB60`. It iterates with stock wait limit 0x6E ticks and 0x0A02 bit 2 as the per-wait gate. The completion loop dispatches on bridge status bits 1, 9 and 10 in 0x0982. |
| Drain | 0x09A8 gives the available encoded byte count. The short read converts bytes to 16-bit transfers. At 501 bytes or more `A0A0D348` uses DIF DMA and returns the completed byte count. `A0A0D348` reads the FIFO at 0x09A6 through the bridge burst accessor. The tail uses explicit 16-bit reads (`A0A0D414`). `A0A0D3F4` reads 0x09B4 plus 0x09B6 shifted 16 for the encoded count. Stock success callback gets base pointer and that count plus 4. Use the FIFO end/length contract and enforce destination capacity. |
| Stop and restore | `A0A0D7F0` restores the saved resizer bits in 0x0960, clears 0x0240 bit 14, writes 0x09A0=4, drains two FIFO words, resets JPEG state, and returns panel ownership through the display sequence. Error or timeout takes cleanup before notification. |

The parameter and table literals for the whole JPEG sequence are together at `A0A0D938..A0A0D9D8`. Bridge IRQ enable/status/ack ordering is shared with display/card operations. Consult `A12E5C1C`, particularly `A12E5D90..A12E5F80`, for the branch-specific acknowledgments and exact final FIFO handling. The bridge datasheet advertises a strobe output. The presence and use of a camera light on the S66 board remains unverified.

## Stock compatibility inventory

Treat sensor ID, sensor bus protocol, capture engine, and board power/wiring as separate facts. Preserve the stock probe order per board. A stock module-name string alone is evidence that a driver was linked into an image. A board selector or initialized candidate array establishes which of those drivers stock will actually probe. The words for the following arrays were checked directly in the flash images.

| Stock profile | Selection evidence | Modules |
|---|---|---|
| EL71 v45 HWID 0x28, CL61 branch 0x27 | Camera selection `A060695C`, lists `A083E910/A083E913` | 9 OV9650 → 10 SEMCO AU70C module with MT9M111-compatible ID and paged register protocol. The EL71 strings name the module `sxga_semco_AU70C_eelit` near `A088AE80`. |
| E71 branch HWID 0x2D in EL71 v45 | List `A083E916`, same detector, no EL71 flash enable | 8 OV9655 → 9 OV9650 → 10 SEMCO AU70C. Dedicated E71 v45 confirms the same selection at `A0604D2C`, list `A0836262`. Module name references are `A0880F82`, `A0881331` and `A088157C`. |
| S75 v40 | ROM candidate arrays `A13A6ECC/A13A6ED8`, records `A0435538/A0435580` | 9 OV9650 → 10 SEMCO AU70. |
| S75 v47 | ROM candidate arrays `A13AA3C8/A13AA3D4`, records `A0434C28/A0434C70` | 9 OV9650 → 10 SEMCO AU70. |
| S75 v52 | ROM candidate arrays `A13AAF6C/A13AAF78`, records `A043522C/A0435274` | 9 OV9650 → 10 SEMCO AU70. Firmware addresses move even when the selected pair remains the same. |
| S66 p11 and clean S66 v34 | The same selection table and record locations in both files, `A009D840`, `A0C1D048/A15A5A50` | 7 OV9640-family → 6 SEMCO AU70-family. The S66 AU70 path addresses its controller at 0x45 and has its own initialization. The S75 routine cannot substitute for it. |
| S65 v58 | Mobile type 6 from stock, ROM array `A009BDF0`, records `A131228C/A13145C8` | 7 OV9640-family → 6 SEMCO AU70-family. This confirms the R65/S66 relationship at the candidate-list level. |
| Mobile types 7–10 in S66 image | ROM array `A009D838`, records `A0B00C34/A0B00BB4` | 5 Hitachi HAM49002H0 → 4 Agilent ADCM1700. |
| Mobile types 0–5, 11, 12 in S66 image | ROM array `A009D848`, records `A11AC55C/A1481C34/A09CF7A0` | Three VGA modules, first ID 1, second ID 8 (Renesas M64286), third ID 3 Samsung S5X437-family. These are future board candidates. Their pixel timing and initialization have not been decoded here. |

The local reference-image scan also found OV766x and PixelPlus PO2030 strings in C75, C72, CF75, CX75 and M75 stock, and W2182 `vidcap_v2.cpp` plus OV965x/AU70 module strings in SL75 v52, C81 v51 and M81 v51. S68 v52 also contains CIF initialization `A01CB178` and a sensor-ID-10 constructor `A0280F0C`. This provides no evidence that the S68 board has a populated camera. Treat those as leads. Establish the actual selector and physical bus on each model before applying any of the three board sequences above.

## Verification limits and first hardware checks

- **EL71** has the fullest bring-up recipe here, including default sensor scripts, power/MCLK, capture mode transitions and DMA handoff. Remaining items are the exact power-service resource writes, the precise physical I²C transfer-mode mapping, and verification of pixel byte order, frame IRQs and buffer layout on a real module. Start with a stock sensor's ID reads, then a small frame at the matching stock sensor and CIF mode.
- **S75** has positive schematic evidence for the W2182 route and a prior stock boot bus trace. The camera sequence still needs successful frames and a complete W2182 raw/JPEG host-transfer transaction traced from a working module. The capture command dispatch, buffer registers, IRQ status, clock selection and sensor tables above locate that work. The existing stock harness simulates some I²C completions and provides no camera frames.
- **S66** has a verified static mobile-type candidate list, sensor-control transport, and preview/JPEG register paths. S66 bring-up still needs actual module and panel geometry values, camera-rail timing and a complete FIFO/interrupt capture on hardware. The available Epson emulator source implements a serial register interface and lacks a camera pixel/JPEG source. No successful camera capture was observed in this investigation.
- The methods here characterize stock hardware. Firmware modes beyond the documented preview/still paths, image controls and flash behavior must be verified before claiming feature parity. Stock calibration blocks and script tables should be read from the matching user's firmware image when applicable.

## Saved Ghidra function names

The addresses and names below were checked in reopened programs after saving.

### EL71

| Address | Function |
|---|---|
| `A051A644` | `camdrv_power_down` |
| `A051A6A4` | `camdrv_detect` |
| `A051A73C` | `camdrv_power_up` |
| `A051A890` | `camdrv_start_viewfinder` |
| `A051AA64` | `camdrv_stop_viewfinder` |
| `A051AA98` | `camdrv_prepare_still` |
| `A051AD50` | `camdrv_trigger_still` |
| `A051AD98` | `camdrv_start_recording` |
| `A0521424` | `camflash_init` |
| `A052160C` | `camflash_set_enable` |
| `A0521674` | `camflash_set_manual_trigger` |
| `A0521734` | `camflash_arm_timer` |
| `A0521A10` | `camflash_deinit` |
| `A0602AC8` | `cif_load_next_buffer` |
| `A0602BA8` | `cif_retire_buffer` |
| `A0602C3C` | `cif_service_irqs` |
| `A0602FDC` | `cif_install_irq_handlers` |
| `A06030D4` | `cif_driver_init` |
| `A06035A4` | `cif_acquire_and_init` |
| `A0603764` | `cif_mask_and_release` |
| `A0603874` | `cif_sensor_power_and_mclk` |
| `A06038EC` | `cif_queue_buffer` |
| `A060397C` | `cif_set_capture_mode` |
| `A0603A54` | `cif_stop_and_drain` |
| `A0603B40` | `cif_normalize_crop_and_output` |
| `A0603CE8` | `cif_program_crop_and_output` |
| `A060695C` | `camera_sensor_list_by_hwid` |
| `A060698C` | `camera_sensor_probe` |
| `A0606D20` | `camera_caps_by_hwid` |
| `A06E8E54` | `ov9650_probe` |
| `A06E8F58` | `ov9650_sensor_init` |
| `A06E9710` | `ov9655_probe` |
| `A06E9814` | `ov9655_sensor_init` |
| `A06E9FBC` | `mt9m111_probe` |
| `A06EA0C4` | `mt9m111_apply_register_table` |
| `A06EA168` | `mt9m111_sensor_init` |
| `A077CF60` | `camera_i2c_session_init` |
| `A077CFA8` | `camera_i2c_write_register` |
| `A077D030` | `camera_i2c_read_register` |
| `A077D0BC` | `camera_i2c_session_release` |

### S75 v47

| Address | Function |
|---|---|
| `A02073A4` | `w2182_configure_viewfinder` |
| `A0208030` | `w2182_sensor_probe` |
| `A0208474` | `w2182_get_sensor_id` |
| `A02ADD6C` | `w2182_sensor_list_by_hwid` |
| `A02B10B0` | `w2182_sensor_supply_set` |
| `A0316874` | `w2182_oem_get_camera_parameters` |
| `A0316D30` | `w2182_ov9650_probe` |
| `A0317918` | `w2182_ov9650_sensor_init` |
| `A03181D0` | `w2182_au70_probe` |
| `A0318674` | `w2182_au70_sensor_init` |
| `A031E3B8` | `cif_acquire_and_init` |
| `A031E578` | `cif_mask_and_release` |
| `A031E81C` | `cif_set_capture_mode` |
| `A031E8C4` | `cif_stop_and_drain` |
| `A031EBE0` | `cif_program_crop_and_output` |
| `A0354C50` | `w2182_i2c_wait_complete` |
| `A0354DF4` | `w2182_i2c_read` |
| `A0354F84` | `w2182_i2c_write` |
| `A035B0C8` | `w2182_jpeg_control` |
| `A03CAC90` | `w2182_vip_set_input_enable` |
| `A03CB10C` | `w2182_vip_set_run` |
| `A03E2CB4` | `w2182_vidcap_start` |
| `A03E37CC` | `w2182_vidcap_request_jpeg` |
| `A03E3AF4` | `w2182_vidcap_stop` |
| `A03E48EC` | `w2182_vidcap_force_reset` |
| `A03E5FF0` | `w2182_flash_enable_and_configure` |
| `A03E6174` | `w2182_flash_disable` |
| `A03F0FFC` | `w2182_read_reg` |
| `A03F106C` | `w2182_write_reg` |

### S66 p11

| Address | Function |
|---|---|
| `A096EC98` | `epson_camera_set_crop` |
| `A096F174` | `epson_camera_i2c_reset` |
| `A096F1FC` | `epson_camera_i2c_read_reg8` |
| `A096F2FC` | `epson_camera_i2c_read_reg16` |
| `A096F49C` | `epson_camera_i2c_write_reg8` |
| `A096F56C` | `epson_camera_i2c_write_reg16` |
| `A0A0D348` | `epson_jpeg_read_fifo` |
| `A0A0D454` | `epson_jpeg_init_encoder` |
| `A0A0D7F0` | `epson_jpeg_stop_encoder` |
| `A0ABAF9C` | `epson_sensor_list_by_mobile_type` |
| `A0ABB050` | `au70_probe` |
| `A0ABBA48` | `au70_sensor_init` |
| `A0B30ACC` | `epson_camera_probe_sensors` |
| `A0B30B28` | `epson_camera_power_up_and_probe` |
| `A10E6E8C` | `ham49002_probe` |
| `A10E6F60` | `ham49002_sensor_init` |
| `A11D3798` | `ov9640_probe` |
| `A11D3AA0` | `ov9640_sensor_init` |
| `A12E5660` | `epson_camera_configure_input` |
| `A12E5C1C` | `epson_camera_capture_jpeg` |
| `A12E60AC` | `epson_camera_start_preview` |
| `A12E63B4` | `epson_camera_stop_preview` |
| `A14D6AD8` | `adcm1700_probe` |
| `A14D6B04` | `adcm1700_write_register` |
| `A14D6BCC` | `adcm1700_read_register` |
| `A14D6D08` | `adcm1700_sensor_init` |
