# Stock camera hardware on EL71, S75 and S66

| Handset | Sensor bus and power | Pixel route | Still capture | Flash |
|---|---|---|---|---|
| EL71 HWID 0x28 | PMB8876 camera I²C, GPIO113 enables 2.9 V, CLKOUT2 supplies MCLK | Sensor 8-bit parallel → PMB8876 CIF → SDRAM | CIF capture buffers, host-side image processing | GPIO63 enable, GPIO112 trigger |
| S75 | W2182 I²C, PMB8876 GPIO113 enables 2.9 V, W2182 supplies MCLK | Sensor 8-bit parallel → W2182 VIP → W2182 image pipeline/display or host transfer | W2182 video-capture and JPEG engine paths | W2182 GPIO3 enable, GPIO17 trigger, GPIO18 external trigger |
| S66 | S1D13716 I²C, S65-family schematic shows CAM_SENSOR_PD and separate camera rails | Sensor 8-bit parallel → Epson S1D13716 → panel directly for preview, serial DIF for host transfer | Bridge JPEG encoder and FIFO | Stock S66 flash hardware unverified |

All three use a sensor-control bus and separate pixel, sync and master-clock signals. Power, clock, register transport, buffer ownership, and flash routing are model-specific. The EL71 and S75 both contain PMB8876 CIF code. On the S75 schematic, pins that would carry the PMB8876 CIF camera inputs instead form part of the W2182 host bus. The sensor itself connects to the W2182.

The common sequence is to reserve the camera resources, enable sensor power and clock, probe in board order, apply the matching module script, configure geometry and destination buffers, start capture, drain completion events, then release ownership. The portable part is the sensor operation and transition sequence. EL71's frame destination is host SDRAM, S75's is banked W2182 memory, and S66's preview goes straight to the panel with still output read through a FIFO. The two AU70 names on S75 and S66 refer to different sensor interfaces. S75 shares the paged 0x5D sensor protocol with EL71's MT9M111-family candidate, while S66 talks to a module controller at 0x45 with 16-bit subaddresses.

## Firmware, addresses and confidence

| Label used here | Ghidra project and program | Image file | Image SHA-256 |
|---|---|---|---|
| EL71 | `ghidra-projects/es89/EL71.gpr`, `/EL71` (v45-addressed SE89 dump with RAM and SRAM) | `es89/EL71_2022-01-29_22-45-49.bin` | `0c042e2956c600a9530e03d8727a289aa9bc00b20e8c0b2106188eb84a9713fb` |
| S75 | `ghidra-projects/S75v47/S75v47.gpr`, `/rSIEMENS_S75_v47_clean.bin` | `fullflashes-untracked/rSIEMENS_S75_v47_clean.bin` | `89a5f6b7298f7aad9321fc36f2a31bdc3d50a7546669e34d75d0e4eaee97bc04` |
| S66 | `ghidra-projects/S66/S66.gpr`, `/s66.bin` (Cingular p11) | `fullflashes-untracked/Cingular S66_0010473000304029_2026-08-30_00-09-24_From_00.bin` | `c965c3c0dee4e2fea20540acaa3a8f119011c3ff0554123dbc67cd49e018eb03` |

All firmware addresses are virtual flash or RAM addresses in Ghidra. Flash file offsets are `address - 0xA0000000`. Function names in the reference tables are reverse-engineering labels. Bridge register numbers are offsets in the bridge's own register map. An expression like `R &= ~mask` means a read-modify-write. The register sequences come from stock Ghidra disassembly and data tables. Schematic and trace evidence is cited at the applicable step.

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

CIF port purposes at `A08719CC` are 14 consecutive 12-byte entries (purpose LE16, pin LE16, configuration LE32, final word). Purposes `0x109..0x110` use pins 78–85, config `0x11`. Purposes `0x111..0x113` use pins 86–88, config `0x1`. Purpose `0x114` is pin 89, config `0x10`. Purposes `0x115/0x116` are pins 90/113, config `0x500`. Resource acquire writes the old GPIO word with ENAQ (bit 15), then the new configuration, adding bit 9 for an initially high output. Linked flex pins identify GPIO113 as the supply gate even though its SoC name is CIF_PD. See `gpio_resource_acquire` at `A04D17E0` and `gpio_resource_set_level` at `A04D1B6C` (sets or clears GPIO bit 9 and returns the previous level).

`A06030D4` allocates two independent clock requests, CLKOUT2 and CAMIF-AHBPER, registers the pin table, and installs IRQs 138–140. `A06035A4` acquires all 14 pins low where applicable, requests AHBPER level 5, initializes CIF and primes the interrupt status. `A0603874(on, level)` sets CLKOUT2 level 0, drives purpose `0x116` high, then selects the requested MCLK. The stock factory commands at `A0522578` identify levels 1, 2 and 3 as 12, 24 and 48 MHz. The probe uses level 1 (`A0606A30`). Normal startup uses level 1 for either OmniVision module (`A06E9358/A06E9C14`) and level 3 for Micron (`A06EA5AC`). CLKOUT2 uses PHASE4 (96 MHz in stock) and CGU_CON3 enable bit 16 with divider bits 21:20. `A0603874(0,0)` switches off MCLK before setting the supply gate low. `A0603764` masks and clears the CIF sources, drops AHBPER to level 0 and releases the pin purposes. See [clocks.md](clocks.md) and `pmb887x-dev/lib/data/modules/CGU.cfg`.

Stock reserves a power budget before enabling CIF. `A051A6A4/A051A73C` read the table that selector `A01AA618` (called only from `A01A4880`) stored in `A8E072E8`, and pass it with mode 0 to `A01A5B2C` before enabling CIF. On EL71 HWIDs 0x27/0x28 the slot at `A8E072E8` points to the `swCam1` table at `A01D7C4C`. Its 24-byte records begin with LE16 pairs `{0x140,1}` and `{0x32,0xFFFF}`, for a peak reservation of 320 and a sustained reservation of 50 in the stock supply-budget units. `A01A4ABC/A01A5404/A01A564C` register, check and account for the budget against battery supply capacity. `A01A5B2C` updates the shared power manager. `A051A644 → A01A52A4` releases the reservation after camera shutdown. GPIO113 controls the physical supply.

### Probe and sensor tables

| Stock sensor | Board selection | Probe on the wire | Normal initialization and table writer |
|---|---|---|---|
| 9, OmniVision OV9650 | HWIDs 0x27, 0x28, 0x2D | 8-bit reads of 0x0A/0x0B expect 0x96/0x52. Firmware bus address 0xB0. | Constructor `A06E8DEC`, setup `A06E8F58`, byte-pair executor `A06E8EF0`, EEPROM overlays `A077D0CC` |
| 10, Micron MT9M111-family | HWIDs 0x27, 0x28, 0x2D | Write page 0 through register 0xF0 with two zero bytes. Read 0xFF as MSB then LSB, expect 0x143A. Firmware bus address 0xDD. | Constructor `A06E9F64`, setup `A06EA168`, paged table executor `A06EA0C4`, EEPROM overlays `A077D9FC` |
| 8, OmniVision OV9655 | HWID 0x2D, the shared binary's E71 branch | 8-bit reads of 0x0A/0x0B expect 0x96/0x57. Firmware bus address 0xB0. | Constructor `A06E96A8`, setup `A06E9814`, byte-pair executor `A06E97AC`, EEPROM overlays `A077D564` |

`A060695C` picks ordered lists `[9,10,0]` for HWIDs 0x27/0x28, `[8,9,10,0]` for 0x2D, and a null pointer otherwise. Tables start at `A083E910`. `A060698C` stops at the first passing probe and caches the sensor. Capabilities (`A0606D20`, table `A083E928`) are `0x2721BB` for 0x27/0x28, `0x2721AB` for 0x2D and zero for other HWIDs. `A051A6A4` powers down again after probing. The active-session power-up uses the selected sensor's clock request from vtable slot `+0x28`, calls its slot `+0x10` then setup slot `+0x14`, and unwinds on error. Relative vtables are `A08063A0` (9), `A08063D4` (8), `A08061C0` (10). An entry is a signed LE32 displacement from the vtable base.

`A077CF60` sets the camera register-read transaction flag and creates the completion semaphore. OmniVision probe/constructor use flag 4 and Micron uses flag 0. `A077CFA8` submits register write with flag 0. `A077D030` submits a register read with the selected flag. Both submit register, data pointer and byte count and wait for the completion callback. `A077D0BC` destroys the semaphore. The seven-bit sensor identities are 0x30 and 0x5D respectively. Preserve the selected SCCB/I²C transaction style, including the address phase and big-endian two-byte payload for Micron. The physical address mapping and transfer flag are distinct from the ID data. [MT9M111 datasheet](https://files.niemo.de/aptina_pdfs/MT9M111_DG_A.book.pdf)

The address parameter's bit 7 selects the camera pin pair through `A057AC1C`. The camera switch first selects purposes 0x45/0x44 in place of 0x47/0x46, then 0x42/0x43 in place of 0x40/0x41. **0x42/0x43 park the primary pair**, GPIO28/29 at 0x8000. The active camera pair is 0x44 GPIO54 SCL = 0x1244 and 0x45 GPIO52 SDA = 0x1222. Returning to the primary bus selects 0x40/0x41 (GPIO28/29 = 0x1211) then 0x47/0x46 (GPIO52/54 = 0x8000). Verified in the loaded purpose map at A8E27248 (pointer A8D94C88 + 4 times purpose, four bytes per record, pin/owner/LE16 configuration), decoded inside gpio_resource_acquire `A04D17E0` (the record read at `A04D181C`). `A057AD4C` forms the wire address as `(address_parameter & 0x7F) << 1`. Thus 0xB0 becomes write/read bytes 0x60/0x61 and 0xDD becomes 0xBA/0xBB.

- For a register write, use a START, the write address, the single subaddress byte, the payload, and STOP. The PMB8876 driver puts the address and all data bytes into one TX packet.
- For an OmniVision read (flag 4, driver mode 3), send START, write address and subaddress, then STOP. On TX_END, send a new START and the read address, read one byte (this path forces MRPSCTRL to 1 whatever was requested) and issue STOP. This path sets address configuration to 0x00280000, with SOPE set.
- For a Micron read (flag 0, driver mode 1), send START, write address and subaddress, then repeated START and the read address. Keep SOPE clear with address configuration 0x00080000. The handler explicitly sets ENDDCTRL bit 1 to terminate the read. `A057A45C/A057A810` handle the transition to the read packet.

The stock controller at 0xF7600000 is initialized by `i2c_init` at `A04F956C`. At the stock clock configuration byte 0x0A, use CLC (+0x00) = 0x400, RUNCTRL (+0x10) = 0, ADDRCFG (+0x20) as above, FIFOCFG (+0x28) = 0x00030022 and FDIVCFG (+0x18) = 0x0004003D. Set RUNCTRL to 1, write 0x3F to ICR (+0x8C), 0x7F to PIRQSC (+0x78), 0xF to ERRIRQSC (+0x68) and 0x3F to IMSC (+0x84) for interrupt mode. TXD/RXD are at +0x8000/+0xC000 with little-endian byte lanes. Set TPSCTRL (+0x34) to the number of TX bytes including the wire address. Before sending the one-byte read-address packet, set MRPSCTRL (+0x2C) to 1 for the OmniVision flag-4 path or the requested read length for the Micron path. PIRQSS (+0x74) reports NACK, arbitration loss, TX_END and RX mode in bits 4, 3, 5 and 6 respectively. IRQs 155–158 service the bus.

| Sensor | ROM descriptor array | Loaded RAM descriptors | First table |
|---|---|---|---|
| 9 | `A12EC84C`, 29 entries | `A8F63090` | `A088A94F`, 0x87 byte pairs |
| 8 | `A12EC934`, 29 entries | `A8F63178` | `A088AC52`, 0x99 byte pairs |
| 10 | `A12ECA1C`, 30 entries | `A8F63260` | `A088AE97`, 0x72 four-byte entries |

Each descriptor has an LE32 flash pointer and a count consumed as a byte at offset 4, stride 8. For OmniVision the table entry is `reg,value`, with `FF,n` sleeping n OS ticks. Default OV9650 starts `12=80`, delay 2, `12=80`, delay 2. Default OV9655 starts `12=80`, delay 4. For Micron entries are `reg,page,lo,hi`. When the page changes, write `F0=00,page`, then write the register with payload `hi,lo`. `FF,FF,lo,hi` sleeps the LE16 count in ticks. The first Micron entry writes 0x0029 to register 0x0D, page 0.

Use the ROM descriptor bases to recover complete sequences from the corresponding stock file. The RAM entries are mutable. EEPROM block `0x0131` can replace individual sequences after checking sensor and format version. The stock's own overlay handlers are listed in the probe table. Preserve the per-sensor table choice and timing, including mode changes. An OV9650 table is not a suitable generic replacement for the OV9655 or Micron table.

The descriptor index starts at zero and selects an entry in that sensor’s ROM array. To recover the bytes from a stock image, read the pointer and count at the descriptor location minus 0xA0000000, then apply the same address conversion to the pointer. EEPROM overlays replace entries at the same indices.

| Sensor | Cold startup | Normal mode selection |
|---|---|---|
| OV9650 | Write table 0, call relative slots +8 with 0, +4 with 7 and +0 with 0, then write table 19. Startup literals `A06E95FC`. | Mode 0 reruns table 0 and reapplies saved settings through slots +4, +0, +0xC and +8 in order (`A06E911C`). Modes 1/2 call +0xC with 1/0. Mode 3 keeps the current setup. Modes 4/5 use `A06E9058`. With either transition flag (bits 1 and 2) set, write table 24 when saved byte +6 is nonzero or table 25 when zero, then tables 26 and 22 for bit 1, or 27 and 23 for bit 2 (`A06E9058`: RAM descriptors `A8F63150`/`A8F63158` = 24/25, `A8F63160` then `A8F63140` = 26, 22, `A8F63168` then `A8F63148` = 27, 23, base `A8F63090`). With both clear, stock calls slot +0x20 with 3, the mode 3 path. Mode 6 writes table 15. |
| OV9655 | Same slot order and table numbers, with the OV9655 array and literal block `A06E9EB8`. | Same mode structure and table indices, using `A06E99D8/A06E9914/A06E990C`: the literals at `A06E9EC4..A06E9ED8` are `A8F63238/40/48/28/50/30`, tables 24, 25, 26, 22, 27 and 23 of the base `A8F63178`. |
| Micron | Write tables 0, 23, 28, 1, 17 and 13 from the six pointers at `A06EA8AC..A06EA8C0`. Then reapply saved settings through slots +4, +0 and +0xC. | Mode 0 repeats startup. Modes 1–3 keep the current setup. Modes 4/5 use `A06EA318`. With both transition flags clear, write table 23. Otherwise write table 25, require bit 1, then write table 27 if bit 2 is set or 26 otherwise. Mode 6 writes table 18. |

#### Power and default settings checked in Ghidra

- Detection A051A6A4 uses camera_probe_clock_level A0606A30 (1), then camera_wait_probe_power A0606A44 sleeps **32 ticks** before the first ID read. After detection, power down. On the next power-up, slot +0x10 sleeps **21 ticks** before setup (ov9650_wait_power A06E8EDC, ov9655_wait_power A06E9798, mt9m111_wait_power A06EA04C). One tick is about 4.615 ms ([display.md](display.md)). Clock returns at A06E9358/A06E9C14/A06EA5AC are 1/1/3.
- ov9650_create A06E8DEC, ov9655_create A06E96A8 and mt9m111_create A06E9F64 call camera_sensor_defaults A0606930 (bytes +4 through +8 = 0,7,0,0,1). Both OV cold paths resolve to tables **0,12,1,9,19**, from the selectors at A06E94CC/A06E93FC/A06E9368 and A06E9D88/A06E9CB8/A06E9C24. The writers ov9650_apply_register_table A06E8EF0 and ov9655_apply_register_table A06E97AC return the last write result, so an earlier error can be hidden. FW89 stops at the first failed write.
- Micron slot +0x14 branches at A06EA248 to A06EA168. For the defaults, A06EA650/A06EA5BC/A06EA914 append **2,10,16** to 0,23,28,1,17,13. mt9m111_select_page A06EA090 and mt9m111_write_word A06EA060 confirm page and payload byte order. A06EA0C4 starts each table with unknown page.
- E71 v45 Ghidra bytes at A0836262 confirm 8,9,10,0. Its OV9650/OV9655/Micron ROM descriptors start at A12E0064/A12E014C/A12E0234, first tables A0880F9F (140), A088134E (153), A0881593 (114). OV9650 and Micron defaults differ from the shared EL71 v45 image.

E71 v45 independently confirms all 14 pin records at A08675D4. `camera_sensor_list_by_hwid` A0604D2C loads A0836262 from A06050E4 for 0x2D. The constructors pass IDs 9, 8 and 10 respectively and install these relative tables. Slot +0x28 returns the clock level and +0x2C returns the CIF input selector.

| E71 constructor | Table | Clock | Input |
|---|---|---|---|
| ov9650_create A06DCA9C | A07FF998 | ov9650_clock_level A06DD008 = 1 | ov9650_cif_input A06DD010 = 2 |
| ov9655_create A06DD358 | A07FF9CC | ov9655_clock_level A06DD8C4 = 1 | ov9655_cif_input A06DD8CC = 2 |
| mt9m111_create A06DDC14 | A07FF7B8 | mt9m111_clock_level A06DE25C = 3 | mt9m111_cif_input A06DE264 = 2 |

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
| 10 | IRQ regs | `A4 = 7`, `AC = 7`, `90 &= ~7`, `98 \|= 7`, `90 \|= 6`, `A4 \|= 7` | `A06036D8..A060371C`, helpers `A0548668/A0548690` |

The register mask literals are at `A0603734..A060374C`. The firmware ISR at `A0602A64` snapshots +0xA8, writes 7 to +0xA4, signals the deferred handler, writes 7 to +0xAC, then ORs 7 into +0xA4. A06036D4 and A06037B0 also pass 7 directly to both helpers. A0548668 (irq_write_readback_vic_sync) stores the argument, reads back the register and reads VIC_ID. A0548690 (irq_write_readback) stores the argument and reads back the register. Neither helper performs a read-modify-write. The bit polarity of +0xA4 is unconfirmed. `A0602C3C` consumes the saved pending value.

1. Set the sensor mode first, then configure the CIF crop and output. `A0603B40` derives even crop origins/heights, width aligned to 32, and an optional reduced output. It aligns output width to 16 for requests below 177 pixels, otherwise to 32, and takes the reduction branch only for a smaller, nonzero output of at most 352 × 288. `A0603CE8` writes crop X, Y, width and height to +0x80, +0x84, +0x88 and +0x8C. It sets +0x20 bit 8, writes the horizontal and vertical fixed-point scale quotients to +0x70/+0x74, copies output width to +0x48/+0x7C, sets +0x20 bit 4 for the reduced branch and inserts the format field at bit 5. The helper at `A0FBC694` takes divisor in r0, dividend in r1. Stock computes `(output_width << 22) / crop_width` and `(output_height << 22) / crop_height` with a 32-bit shift, checked at `A0603DB8..A0603DD8`. Format values 4 and 5 are lowered to 2 and 3 when output area exceeds `0x6300` pixels.
2. Queue a writable image buffer before starting. One stock descriptor is 0x20 bytes. Three plane addresses and the **total byte count** at descriptor +4, +8, +0xC and +0x10 are copied to +0x2C, +0x30, +0x34 and +0x38 in that order. Descriptor +0x14 is a timestamp and +0x18 is valid. `A0519C78` shows the stock's plane layout starting at buffer plus the allocator-provided offset. For its 3/2-sized buffer with a clean division, the starts are `base + offset`, `base + offset + size - (size/3)`, and that second address plus `(size/3)/2`. In format 2 the CIF ignores the second and third addresses and writes the whole frame from the first (see "What the CIF writes" below). Keep DMA backing memory live until completion and synchronize the CPU cache at the ownership boundaries. The fourth value is the size loaded from the frame header +0xC in A0519C78, passed on the stack to A06038EC, copied to descriptor +0x10 and written to CIF +0x38. A0519C3C computes width × height × 3/2. The stock cleans the capture span before submission at `A0519DB0`; the queue call is at `A0519DD4`. Descriptor enqueue is `A06038EC`, software ring base `A8EA8110`, eight slots, 0x20 stride, current/next/producer indices at +0x100/+0x104/+0x108 and free count +0x10C. Ring indices wrap with `& 7`.
3. Start with `A060397C(mode)`. Modes 1 and 3 require a valid next descriptor and load the address registers. Set mode via `(+0x20 & 0xFF9) | (mode << 1)`. Mode 0 stops. The ISR defers work to `A0602C3C`. Pending mask bits 0, 1 and 2 feed the buffer advance, frame completion and error paths respectively. At buffer advance `A0602AC8` can preload the next addresses. Frame completion retires the descriptor in `A0602BA8` and invokes the registered consumer callback. Error details come from +0x94 bits 1 and 2. Three source names in the PMB8876 signal list are MBL, FRAME and ERR. Stock IRQ install order is 139, 138, 140.
4. On stop, request mode 0 and use +0x28 bit 16 as the busy check before recycling buffers. `A0603A54` waits up to 500,000 µs (0x7A120 ticks at the 1 MHz STM), returns outstanding descriptors through the callbacks when idle and reinitializes the ring. The combined shutdown at `A051A644` first drops sensor MCLK and power through `A0603874(0,0)`, then drains CIF, masks/releases CIF and releases the power-service resource. A buffer still owned by active hardware must remain allocated through drain or reset.

Stock viewfinder and recording both start CIF mode 3, after queue setup and a successful crop/format write (`A051A890` for viewfinder, `A051AD98` for recording). Recording first selects sensor mode 6 through vtable +0x20. The still preparation at `A051AA98` stops the stream, changes sensor mode to 3, 4 or 5 according to request flags, configures the crop and one still buffer, clears the callbacks, then selects CIF mode 2. The actual trigger at `A051AD50` installs the frame callback and writes CIF mode 1 with the queued addresses. The cancel/reset path at `A051AFC4` stops, drains and restores sensor mode 0. These are distinct transitions, so mode 2 is a preparation state, while mode 1 takes the single frame.

For a 320 × 240 still, A0819A74 has 1280 × 1024 input and a centered 1280 × 960 crop (Y=32). A051A14C normalizes **before** calling camdrv_configure_cif A0519EEC, so format 4 has already become 2. After crop programming, slot +0x2C returns 2 for all three sensors (A06E9360/A06E9C1C/A06EA5B4), passed to A0603350 (+0x24 bits 8:7). A06031FC writes 2 for format 4 or **1 otherwise** to +0x20 bits 11:10, then A060326C clears bit 9. The queued addresses come from camdrv_queue_planar_buffer A0519C78 and camdrv_frame_bytes A0519C3C. FW89's 320 × 240 setup writes the same values to every register as this path (checked through A0519EEC → A0603CE8, A0603350(2), A06031FC(1), A060326C(0), and A060397C/A0602AC8 loading +0x2C..+0x38 from the A06038EC descriptor). The stock frame consumer behind the completion callback was not found (frames go to CamAE through MOPI; the display merge client uses format 7 through A051DD28), so how the stock reads format 2 is not established from code. The still trigger `A051AD50` (called from `A04B95A8` and `A04B9FAC`) installs the CIF completion callback `A0519E38` (literal at `A051A138`) and stores the client's handler at context +0x58; for completion code 2 `A0519E38` copies the 0x18-byte frame descriptor (`A058C0B4`) and calls that handler, which is `A04B9520` (literal at `A04B9BC4`): it posts the 0x20-byte descriptor as MOPI message 0x3402 and does not touch the pixels (read 2026-12-19, Ghidra /EL71, read only). The layout below is from hardware.

The stock geometry table is `A0819A34` with 0x20-byte stride (`A051AFB8` and the loaded pointer at `A8F5918C`). Input width and height are LE32 at +8/+0xC. The stock default requested format is 4 (`A051A14C`), with the large-area fallback in `A0603B40`. The callbacks installed by `A0603E34/A0603E44/A0603E50` carry the frame completion, buffer-pressure and error contexts respectively. Sensor-mode transitions are exposed by relative vtable slot +0x20 (`A06E91C0` for OV9650, `A06E9A7C` for OV9655, `A06EA3F0` for MT9M111).

### What the CIF writes (format 2)

The bsp names CTRL bits 7:5 = 2 `MBL420` (lib/data/modules/CIF.cfg, commit `dcbb44a`). An EL71 with sensor 10 captured frames with exactly the stock's register values above (owner's handset, 2026-12-19: 320 × 240 BMPs that FW89 saved by reading the frames as I420, then 1280 × 1024 stills read with the first version of the layout below). Per pair of rows, 3W bytes:

- bytes 0 .. W-1: the first row's luma;
- bytes W .. 3W-1: W/16 groups of 32 bytes, one per 16 pixels of the second row: their 16 luma samples, 8 Cb, 8 Cr (for the stock's setup of the MT9M111; the first 8 are the chroma the sensor sends first).

This is also the bsp's reading, from its hardware probes on an OV9650 (unit/cif/input.c `mbl420_chroma`, commit `dcbb44a`: "per line pair the even luma line, then per 16 pixels 16 odd-line luma, 8 Cb and 8 Cr bytes").

Evidence: in the 320 × 240 frames, autocorrelation 0.995 at a lag of 960 bytes and about 0.12 at 320 and 640; the luma bursts match the luma row above to 0.1 of a level; the pattern holds over all 120 periods, so the write is linear from +0x2C and +0x30/+0x34 are unused. Inside each 16-byte chroma burst the two halves are the two planes: over every group, the 8-sample means of the first halves of neighbouring bursts correlate 0.77 to 0.93 and the two halves of one burst -0.13 to -0.90 (five pictures; doc/format.md in siecamera has the table). The first version of the decoder (2026-12-19) read each burst as 16 samples of one plane: in its 1280 × 1024 stills Cb and Cr were equal to within 0.5 of a level in every 16-column block while neighbouring blocks differed by 3 to 8 levels (green and magenta stripes); read as halves, the steps fall to 0.2 to 0.4 levels. A fingertip in one still comes out with Cb 121, Cr 131 (skin) with Cb first, teal with Cr first. The frame is 4:2:0: the first row of each pair carries no chroma. siecamera (`third_party/siecamera`, `doc/format.md`) decodes it; `tools/siecamera_raw.py render IMG.bmp --from-bmp` reproduces the decode from the I420 BMPs and `unstripe` repairs the striped stills.

### Register names and the bsp's probes

The bsp (commit `dcbb44a`, unit/cif/*.c, run on a PMB8876 board with an OV9650) names the registers FW89 writes; the stock's values above in those names:

| Register | Stock / FW89 value | Fields |
|---|---|---|
| CTRL (0x20) | 0x540 (1280 × 1024 and 640 × 480), 0x550 (320 × 240) | WIN_EN, FORMAT = MBL420, PLANES = ONE; SCALE_EN for the reduced output; MODE (bits 2:1) STOP 0, SINGLE 1, PREPARE 2, CONTINUOUS 3 |
| INPUT_CONFIG (0x24) | 0x511 | EN, UNK4, MODE = YUV (2), SYNC_PCLK; ORDER = YCBYCR (0), CBCR_FIRST 0, CHROMA_FLT 0, HREF_POL high, VSYNC_POL low |
| STAT (0x28) | | LINE (15:0, input lines since VSYNC), BUSY (16) |
| BUF_Y/CB/CR, BUF_SIZE (0x2C..0x38) | | writes stop at BUF_SIZE |
| OUT_WIDTH0/1 (0x48, 0x7C), HSCALE/VSCALE (0x70, 0x74), WIN_X/Y/W/H (0x80..0x8C) | | an OUT_WIDTH below the scaled width raises OVERRUN |
| ERRIRQSM/SS/SC (0x90..0x98) | SM = 6 | INPUT_END (0), OVERRUN (1), UNK2 (2) |
| RIS/IMSC/MIS/ICR/ISR (0xA0..0xB0) | IMSC = 7 | MBL (each 16 output lines), FRAME, ERR |

What the probes established that bears on format 2 (unit/cif/format.c, input.c): MBL420 writes W × H × 3/2 bytes into one buffer and raises MBL every 16 lines; with Y_ONLY it keeps the 3W stride per pair and leaves the pair's last W bytes unwritten; FORMAT 4 (PLANAR420) writes three planes with PLANES = THREE; ORDER = YCRYCB swaps Cb and Cr, ORDER = CBYCRY and CBCR_FIRST shift the byte phase (luma taken from chroma positions), ORDER 3 behaves as YCBYCR; CHROMA_FLT filters chroma horizontally (changes it at colour edges only); INPUT_CONFIG MODE 3 and 0 write nothing. FW89's values match the stock's in every field; no register mismatch explains the stripes, which came from the decoder. siecamera mirrors these names in `src/cif_regs.h`.

Chroma order, from the stock's tables (the images cannot tell Cb from Cr):

| Sensor | Stock output-format writes | Order |
|---|---|---|
| 9 OV9650 (EL71 `A12EC84C`, E71 `A12E0064`) | TSLB 0x3A = 0x0D, COM13 0x3D = 0x92, COM15 0x40 = 0xC1 | UYVY: Cb first, full range (COM15 bits 7:6 = 11) |
| 8 OV9655 (E71 `A12E014C`) | TSLB 0x3A = 0x8C, COM13 0x3D = 0x99, COM15 0x40 = 0xC0 | Cr first (TSLB bit 3 with COM13 bit 0), full range. Needs one hardware dump. |
| 10 MT9M111/AU70C | the startup tables never write page 1 0x08, 0x3A or 0x9B | the reset default, Cb first (as Linux's mt9m111 driver documents it); confirmed by the 2026-12-19 stills (a fingertip has skin chroma only with Cb first). |

With INPUT_CONFIG ORDER = YCBYCR the first half of each chroma burst is the sensor's first chroma byte. The 1280 × 1024 stills of 2026-12-19 confirm Cb first for sensor 10 (skin tones). FW89 converts as full-range BT.601 (JFIF).

### Still sizes

CamAE offers five still sizes (`A08548A8`: `E_CAMAE_RESOLUTION_PREMIUM/HIGH/MEDIUM/LOW/BACKGROUND`): 1280 × 1024, 640 × 480, 320 × 240, 160 × 120 and the 240 × 320 wallpaper. `A067A0BC` maps each to the smallest enclosing driver row flagged for stills in `A08548E4`; the rows are in the geometry table `A0819A34`:

| Row | Output | Sensor crop | CIF |
|---|---|---|---|
| 0 | 1280 × 1024 | whole sensor | not scaled, format 2, 1966080 bytes |
| 1 | 640 × 480 | 1280 × 960 at y = 32 | not scaled (over 352 × 288): it writes 1280 × 960, format 2, 1843200 bytes |
| 2 | 320 × 240 | 1280 × 960 at y = 32 | scaled, format 2, 115200 bytes |
| 6 | 176 × 144 | 1252 × 1024 at x = 14 | scaled, area under 0x6300: format 4 |

160 × 120 maps to row 6 (format 4, whose layout is unknown) and 240 × 320 to row 1. FW89 offers the four others, not 160 × 120 (D138). The stock's default size was not found. A still without flash selects sensor mode 3, which keeps the setup (`A051AA98`; modes 4 and 5 follow flash flags 0 and 1).

### Stock JPEG encoding

The stock encodes stills in software on the ARM with IJG libjpeg 6b. Its message table is at `A10B4818..` (compressor messages such as "Caution: quantization tables are too coarse for baseline JPEG" at `A10B5129`). `A0D6FC80` is jpeg_set_quality's shape: it adds the luminance table `A0FF72A0` (the standard's table as 32-bit words, 16, 11, 10, 16, 24, 40 …) and the chrominance table `A0FF73A0` through `A0D6FB30`. `A0D119CC` runs a compression: create (library version 62, structure size 0x164, `A0D6F4BC`), defaults (`A0D700C0`), quality, start, then a scanline loop. A second branch repeats the encode at lower qualities until the file fits a limit in KiB. Its callers `A0D11D8C` and `A0D18DB0` are reached only through the object service's converter tables at `A0FF1848/A0FF1854` and `A0FF20E0/A0FF20EC` (entries `0x8200, operation, handler`), next to the type strings "image/jpeg image/x-siemens-pict" and "image/jpeg image/x-siemens-rgb". No DSP call was found in this path and no code refers to the string "e_obs_err_no_prog_jpeg" (`A0CC50E0`), so the DSP's part, if any, is not established. The CIF and the sensors produce only raw YCbCr.

### Video recording (EL71 v45, SE89 dump, 2026-12-19)

Read-only analysis of `/es89/EL71`; nothing was renamed or saved. Confidence: the strings and
constants are certain; the meaning of the unnamed parameter fields is marked as inferred.

- **Layers.** The Camera application's recorder is CamAE's video part (`cam_ae/camae_video.c`,
  strings from `A067BAB8` to `A067DD68`) over the object server (Obs): CamAE sets up an Obs
  conversion whose input is the camera's picture stream plus the microphone's sound and whose
  output is a file. The conversions in the Obs descriptor table around `A0FEC6D0` are
  `video/x-h263 audio/amr`, `video/x-siemens-mjpeg audio/amr` and `video/x-siemens-yuv420
  audio/amr` (and each without `audio/amr`), all to **`video/3gpp` `file`**. So the stock writes
  **3GP with H.263 video and AMR(-NB) sound**; MJPEG and YUV 4:2:0 are alternative inputs to the
  same 3GP writer.
- **Input picture format.** `A067C74C` (CamAE_VideoObsSetup) picks the camera's picture object by
  flag bits of the word at `A8E37694` (CamAE's state `+0x14C`): bit 11 `OBJECT_ID_PICTURE_H263`,
  else bit 10 `OBJECT_ID_PICTURE_MJPEG`, else `OBJECT_ID_PICTURE_YUV420`. The H.263 picture object
  means the pictures arrive encoded at the Obs. The encoder has no symbol names, but it is
  found (next item). The `dequant_h263_*` and Xvid-like strings at `A2C93F88` and around
  `A2C9xxxx` lie in the filesystem region, not in the stock's code.
- **The H.263 encoder is PacketVideo's M4V/H.263 encoder, as ARM code in the main image.** It is
  the same lineage as AOSP's Apache-2.0 `m4v_h263/enc`. Its structure, constants and tables match
  that source, and no DSP stream or hardware block is involved. Addresses (unnamed in the
  project), with what each matches:
  - Obs converter wrapper `A0D68C6C`, with the string "Converter_INIT encoder object %p,
    FormatType %d" at `A0D68FD4`. It checks for 0x80000 + 0x3B800 bytes of free RAM (about
    750 KB), then sets the encoder up through `A0CD8E60`, `A0CD26B8`, `A0CD3F4C`, `A0CD3464`,
    `A0CD4C28` and `A0CD8E28`. `A0D69B04` is Converter_CONVERT.
  - Encoder set-up `A11CE57C`. It maps the converter's parameters onto PacketVideo's options
    through `A11F3560` (PVGetDefaultEncOption). That copies a default table at `A12C17B4` holding
    176 × 144, 15 and 30 frames/s, 64 and 128 kbit/s, and I and P quantisers 10 and 12.
    `A11F42D0` (PVInitVideoEncoder) follows: it allocates 0x185C and 0x150 bytes, sets
    half-pel search on (`encParams + 0x114` = 1) and switches on the encoding mode (0 to 6).
    The rate-control type comes from the parameter byte `+0x3D` (0, 1 or 2: constant Q, CBR,
    VBR in PacketVideo's enum, inferred). The search range comes from parameter word 0x17, and
    4-MV from word 0x18. The values CamAE passes for these were not traced.
  - Bitstream: `A1210128` is BitstreamPutBits. `A12322F4` is PutCoeff_Inter, using the H.263
    TCOEF code tables at `A12C705C` and `A12C711C` through the literal pool `A1232B04`–`A1232B58`.
  - Motion estimation:
    - `A1228FB4` is MotionEstimation, with HTFM statistics (`A1228CD0`, `A1228F08`, floating
      point) and a checkerboard first pass for scene detection.
    - It calls the integer search `A1227ED0` (MBMotionSearch, with the exclusion table at
      `A12C342C`) and the half-pel refinement `A122FAD0` (FindHalfPel, gated on the half-pel
      flag, with its distance table at `A12C655C`).
    - `A122FE0C` is the 8 × 8 (4-MV) search, run when the gain passes 0x81. The zero vector
      gets the 0x81 bias back (PREF_NULL_VEC 129).
  - Quantisers `A1239DDC` and `A123A790`, reached through function pointers. They use the
    ARMv5TE multiplies SMLABB (`A1239F04`) and SMULBB (`A1239F18`, `A123A8DC`), PacketVideo's
    `PV_ARM_GCC_V5`-style fast quantiser. No other SMLAxy was found in `A11F0000`–`A1250000`,
    and the DCT was not located.
  - So the stock's 15 frames/s at 176 × 144 is PacketVideo's fast search (HTFM, candidate
    vectors, zero-vector bias, skipped half-pel and 4-MV when the gain is small) with its partial
    DCTs, on the ARM926 alone. PacketVideo's rate control can also skip frames; whether CamAE uses
    a skipping mode was not traced. FW89 uses the same encoder (`third_party/codecs/pvm4venc`,
    D140).
- **Parameters.** `A067C5EC` (CamAE_VideoDataSetup) fills a parameter block: width and height from
  the size table at `A06757EC` (u16 pairs, 0x3C bytes per row, selected by CamAE `+0x139` and
  `+0x13B` through `A06765EC`/`A0676628`), **15** (`+0x10`, the frame rate, inferred), 0x80
  (`+0x14`, meaning not found), and 1500 (`+0x18`, constant `A067C70C`), halved to 750 when the
  input is MJPEG (inferred: the bit rate in kbit/s or a buffer size). The recording size is the
  CIF's row 6, 176 × 144 (QCIF) in format 4 (above, "Still sizes"), which is the size H.263's
  baseline allows.
- **Limits.** `A067B2C0` (CamAE_VideoRecordingFileSize) by the mode at `A8E37689`: 0 *MMS_LOW*
  95000 bytes, 1 *MMS_HIGH* 295000 bytes, 2 *TECHMAX* 107481504 bytes. CamAE_VideoDataSetup also
  derives `max_file_size` from a time limit (CamAE object `+0xC`, ms): 17920 bytes a second × the
  limit / 1000 + 4000; 0 or 5999000 (the constant at `A067C710`) means none. 17920 bytes a second is
  about 143 kbit/s for picture and sound together.
- **Sound.** CamAE_VideoRecordingHandler handles `M_CAMAE_SOUND` sub-messages (`A067DD68`); the
  sound is AMR as above, from the DSP's speech path (8 kHz).
- **Storage.** CamAE_Video_Initialise checks the target folder on the card
  (`CAM_AE_STORAGE_MEDIUM_MMC`, `A0854AA4`) through CamAE_Video_CheckPath (`A067B9B4`), which
  creates it when missing.
- **Where photos and videos go (2026-12-19, read only).** The stock has one choice for both, a
  storage medium, not a folder. The medium names are the strings `CAM_AE_STORAGE_MEDIUM_MMC` and
  `CAM_AE_STORAGE_MEDIUM_FFS` (`A087935C`, `A0879376`); the medium table at `A0854832` has 3-byte
  entries, medium 0 the phone's FFS and 1 the card. `A067B148` probes each medium's availability
  into the byte array at `A8E376C0`. `A067B0E4` gives the medium in use: the saved choice (byte
  `+0x143` of the settings block at `A8E37548`) when the extended camera state is set and that
  medium is available, else the first available one, 3 for none; the initialiser `A05C81D4` sets
  the current medium (`A8E376C8`) to 3. The folders themselves are fixed, from the well-known
  folder table around `A083263E` (`0:\Pictures`, `0:\Videos`, the same names on the card). FW89's
  Camera has one *Save location* for photos and videos alike, a folder rather than a medium
  (D140, amended 2026-12-19).
- **Format 4.** Its byte layout is still unknown: the CIF's consumer of format-4 frames in the
  recording path (`camdrv_start_recording`, `A051AD98`, and the frame callback it installs) was not
  traced to its reader. FW89 records from format 2 instead (D140): MPEG-4 Part 2 at 176 × 144
  (cropped from the 320 × 240 row) with AAC-LC 8 kHz in fragmented MP4, encoded on the ARM by
  `services/encode` with PacketVideo's encoder (MPEG-4 mode rather than the stock's H.263 short
  header); the stock's H.263 + AMR 3GP is not reproduced.

### Flash output

Only HWIDs 0x27 and 0x28 take the EL71 flash path. `A0521424` claims purpose 0x59 (GPIO63, manual output) and 0x5B (GPIO112, alternate output 5). The GPIO112 manual purpose 0x5A is used by `A0521674` for a direct trigger level. `A052160C` changes GPIO63 enable. `A0521734` switches 112 back to alternate output, installs the timer pulse schedule, and uses stock timing values 2000 and 320000 from the configuration at `A0521C50` through its pointer. `A0521A10` disables the output, disarms the timer and releases the pins. Start preview and verify capture with flash disabled. The flash cathode switch shares the LED boost supply with the other lights.

## S75, ATI W2182

### Board topology and bridge setup

S75 sheet 35 routes camera-clock, PCLK, D0–D7, SDA/SCL and HSYNC/VSYNC from X3500 to sheet 54, the W2182. X3500 uses pin 20 for DVDD_CAMERA, 4 for PCLK, 2 for MCLK, 6/7 for SDA/SCL, 19 down to 12 for D0–D7, and 9/10 for HSYNC/VSYNC. GPIO113/CIF_PD still enables the 2.9 V N3500 regulator. PMB8876 GPIO78–85 are W2182 DQ0–7, GPIO86 is WAITB, GPIO87 is DIF_BYPASS, GPIO89 is DIF_RESET and GPIO90 is MM_INT0. This explains why the internal CIF can be present in the binary while the S75 capture path uses the companion chip. Stock peripheral configuration at `A0434C9C` is three words `{1,1,0}` consumed by `A02B12DC`, which leaves the internal CIF request off. The separate direct-CIF code remains useful for comparison by using `A031E3B8` (init), `A031E81C` (start), `A031E8C4` (drain), `A031EBE0` (window setup) and `A031E578` (release). [Siemens S75 service schematic](https://firmware.center/firmware/Siemens/S75%20%28Minos%29/Service%20Docs/TD_Repair_L2.5_S75_R1.0.pdf#page=34)

The shared bridge startup, including CLK32K, MM_EN, reset and MMICIF bus timing, is in [w2182.md](w2182.md), facts 1–14, 26 and 64–67. Those steps are prerequisites for camera I/O. The bridge identifies as `0x574B1002` and the setup expects index 4 = 0x01 and index 5 = 0x11. V47 data window `0xFA000000`, library select/status `0xFA020000`. `A03F106C` selects 16-bit mode 0, writes 32-bit command `0x10000 + reg`, then 32-bit value. `A03F0FFC` selects mode 0, sends the command, polls bit 7 when the wait flag permits, then reads a 32-bit result. The skip-poll flag is bridge context +0x132D0 and stock v40 sets it to 1 (see fact 46 in the bridge notes). The separate startup/ID path uses status window `0xFA0F0000`. Keep bridge display and camera users serialized.

### Probe, sensor scripts and W2182 I²C

1. Create a bridge context with the camera use requested and take the bus (`A0206F24 → A02AD00C`). `A02080E0` raises the camera supply through `A02B10B0(1)` (purpose 0xF3, GPIO113), waits 0x15 stock ticks, then prepares the W2182 camera path via `A02AC750`. It drops the supply at `A020810C` after probing. Session-time power and sensor enable are separate from that short detect window. `A02AC750` supplies 12,000,000 Hz to the W2182 VIP clock property 0xA004 unless the OEM sensor word is 0x3A14, when it supplies 48,000,000 Hz. It supplies 1 to property 0xA005 and waits 15,000 in the library delay helper. The clock property literals are at `A02ACAB8..A02ACAC8`. The frequency request words are `{0x10,3,hz,10}`, with 10 consumed as the percentage tolerance. `A03CE388` tests integer divisors in the order `floor(source/hz)`, one less, one more. Reject divisors above the context's limit byte (`cfg+0x194D8`; 16 in the bridge notes) and output rates outside the permitted range. `A03AB554` clears 0x0C0 bits 6:0, puts VCLK source (0 crystal, 1 PLL) in bits 1:0, divisor-minus-one in bits 5:2 and enable in bit 6. On the PLL branch it first sets 0x09C bit 13. Clock source frequencies come from the bridge clock context (+0x132E0/+0x132E4). Set property 0xA005 with `{0xC,3,1}` to enable VIP. Its hardware path at `A03ACC50` sets 0x0C0 bit 6, then sets 0x083C bits 4 and 16 and inserts the OEM interface flag bits at 5–7 and nibbles at 8–11 and 12–15. Its final release clears 0x083C bits 4/16 and 0x0C0 bit 6. The stock releases the last camera clock user before removing shared bridge power.
2. `A02ADD6C` selects the sensor candidate list for HWIDs 0x20, 0x25 and 0x2E. Both initialized arrays have the same stock contents, `[A0434C28, A0434C70, 0]`. Flash initializer copies are `A13AA3C8` and `A13AA3D4`, loaded at `A8E93004` and `A8E93010`. `A0208030` probes in order, runs the first successful candidate's setup callback, and retains its descriptor pointer. For other HWIDs the selector returns null.
3. The sensor I²C reads used for identification are a write transaction followed by a read transaction. Register/device bytes below are on-wire bytes where specified. `A0364C84` and `A0364CF8` increase the address byte by one for the read phase. `A02AC6C0/A02AC720` serialize the transaction on the W2182 context.

| ID | Module | Probe | Setup, descriptors |
|---|---|---|---|
| 9 | OmniVision OV9650 | `A0316D30` passes the record's address byte (+4, 0x60), a two-byte buffer holding record +5/+6 (0x0A, 0x0B), a read buffer and the lengths 1, 2, 2 to `A0364C84`. The helper submits a write request with +8 = 1, +0xC = that buffer and +0x10 = 2, then increments the address byte (0x61) and submits a read request with +0xC = the read buffer and +0x10 = 2 (`A0364CB0..A0364CEC`). The byte after the two-byte buffer is not initialized by the probe. The two bytes read, low first, must equal the record's LE16 at +2 (0x5296, that is 0x96 then 0x52). | `A0316D30` probe, `A0317918` setup. Sensor record `A0434C28`. Default table array `A13B0F20` → RAM `A8E99B5C`. First table `A043DB08`, 0x8B entries. |
| 10 | SEMCO AU70, 0x143A paged protocol | Write `F0 00 00` using address byte 0xBA, select register 0xFF, read two bytes via 0xBB. Expect 0x14, 0x3A. | `A03181D0` probe, `A0318674` setup. Sensor record `A0434C70`. Default table array `A13B1008` → RAM `A8E99C44`. First table `A043DEEE`, 0x72 entries. |

The sensor table descriptors are eight bytes (LE32 pointer, entry count at +4). OV9650 uses byte pairs with delays, AU70 uses paged four-byte entries with a big-endian bus value. The parsers are `A0364DB8` and `A0364E64`. OV9650 starts with `12=80`, delay 4, repeated, compared with delay 2 on EL71. AU70 starts with page 0 `0D=0029`, as the EL71 Micron path does. Use S75's table addresses for S75. For OV9650 startup, write tables 0 and 14, then set controls through `A031704C(0)`, `A03172D0(0x32)`, `A03171B4(0)` and call `A03174EC` for mode 1. The AU70 startup writes tables 0, 1 and 17 before controls `A031863C(0)`, `A0318394(0x32)`, `A0318278(0)` and table 16. The sensor records hold the mode callback at +0x28 (`A03174EC/A0318BC4`). Probe also installs the active sensor ID for the bridge OEM parameter query `A0316874`, which copies one of two 16-byte records at `A0434BF0`. ID 9 gets `{0x13CCC,1000,800,1}`, ID 10 gets `{0x103BC,1000,800,1}`. Pass the four fields together when reproducing the stock property query.

| W2182 register | Stock camera I²C operation |
|---|---|
| 0xF10 | Write each bus address, subaddress and outgoing data byte to the FIFO, in order. For a completed read, read the received bytes from this register. |
| 0xF0C | `(R & 0xFFFFF8E0) \| (data_length & 0x1F) \| ((prefix_length & 7) << 8)`. Stock allows at most two prefix bytes and 16 total bytes per operation. |
| 0xF08 | Set/clear bits 8 and 9 according to descriptor flags at +0x14 (a clear flag sets the respective bit). Read command ORs 0x1400. Write command clears bit 10 and sets bit 12. |
| 0xF08 completion | Poll completion/error bits 0–2 for at most `20 * (prefix_length + data_length + 1)` attempts. Bit 0 is success, bit 2 is the first error branch and bit 1 is the second. The handler separately waits for bit 12 to clear, writes status OR 7, and waits for acknowledgment while all three low bits are set, with a bound near 10,000 polls. Read data only on successful completed read. |

References are `A0354DF4` (read), `A0354F84` (write), `A0354C50` (completion). Register literals are `A0355350` and `A035535C`. The documented boot harness observes I²C FIFO writes on stock v47 and its responses are synthetic. See [w2182.md](w2182.md), fact 64.

### Viewfinder, still capture and flash

- The normal preview entry `A02073A4` configures the capture context, selects input and output rectangles, and supplies display destination geometry. Stock converts inclusive bounds to exclusive ends. Zoom modes 1–4 scale sensor coordinates by 2, 4, 8 or 16 with a 32-line vertical bias before programming the input rectangle. The W2182 capture open path is `A03CE698 → A03E3E64`. The input enable operation at `A03CAC90` writes bit 7 of 0x810. Runtime capture starts via `A03CF6AC → A03E2CB4`, and `A03CB10C` is the 0x820 bit-0 VIP run switch. Configure the VIP buffers and routes before enabling streaming. `A03E2CB4` polls status 0x1350 with mask 0x1F on the continuous path, or bit 0 on the other path, before considering the pipeline started.
- Stock allocates or looks up W2182-managed buffers before capture. `A03E7EEC` reads completed-buffer status 0x1350, uses bits 6:5 for the selected buffer and low event bits for completion, rotates buffer state and calls the consumer with the selected handle. The special JPEG-stream case polls the completion path and consults 0xC20 for progress. Physical addresses are resolved by the bridge buffer service. The handle is not a PMB8876 CIF DMA destination.
- The still-JPEG path is `A03CF814 → A03E37CC`. It looks up the current capture buffer and JPEG destination, derives the image dimensions and crop, selects the active buffer from 0x1350 when using a set, locks the JPEG engine, sends a 0x1C-byte command 0x40000C03 (`A03964C8`), and submits the source configuration via command 8 (0x60-byte request) then destination via command 9 (4-byte request). It writes 0x1FFFFFFF to 0x139C and releases the engine. The bridge encoder command dispatcher `A035B0C8` sends command 8 to `A03964B8` and stores the command 9 destination in the encoder context via `A0396F2C`. `A03964B8` programs source and output geometry through `A0399150` and `A0399014`. Source planes are in the low 24 bits of the words at 0x13A4, 0x13A8 and 0x13AC (`A0397234`), and the backing buffers are resolved through `A0359FA4/A035A054`. Encoder control 0xC10 uses bits 3:1 for the selected source operating mode (`A0393F04`), bits 5:4 from the format word at +0x20 (`A0394090`; 8 sets bit 4, 9 clears it), with the +0x28 word going to `A0393F04`, bits 9:8 for the selected encoder operation (`A0394020`), and bits 12:10 for quality-table selection (`A039598C`). The captured data remains in W2182-managed memory until the host-transfer path reads it. The streaming JPEG submit path `A03C2A70 → A03C21A4` uses four source-handle slots and four JPEG-bank-handle slots in the zero-initialized 0x60-byte command 8 structure. It then submits command 9 and enables the write-path service. This is the path used by the bank-to-host drain below. In that structure the source handle array starts at +0 and the output handles at +0x10. The source surface format and destination format are the LE32 values at +0x20/+0x24. Stock uses destination format 9. The LE16 source and output width/height pairs begin at +0x38 and +0x3C. The bank count is LE16 at +0x42. `A03D22AC` acknowledges 0x139C/0x13E8 before `A035B2A0` starts the encoder through `A03993B4`. The first start pulses 0x148 bit 3 and 0x0C10 bit 0, restores encoder geometry and tables, then restores selected quality bits in 0x0C10. In `A03993B4` the interrupt path disables bit 0 at 0x13E4 and 0x1398, acknowledges the corresponding status words, then reenables both sources. Both paths share the encoder.
- Stop at `A03CFAD0 → A03E3AF4`. Disable VIP run, wait for 0x1350 bit 8 and normally 0x139C bit 8, with 50 poll attempts. The library wait value is 10000. Then disable active DMA/interrupt state and clear status at 0x13E8, 0x1350 and 0x139C. The forced reset at `A03E48EC` pulses bits 0x408 in 0x148 and bit 0 in 0xC10. Release the sensor, bus and buffer handles only after quiescence.
- W2182 GPIO3, 17 and 18 start as outputs low, and are the LED enable, trigger and external trigger respectively. The bridge GPIO layouts, pin mux and LED boost dependency are in [w2182.md](w2182.md), facts 13–14 and 37, and [board-s75.md](board-s75.md), facts 25–32 and 45–47. At capture time `A03E5FF0` queries OEM property 0x12, applies flash timing (`A03E5B18`) and sets 0x858 bit 0. It is called from `A03CF6AC` when flash is requested. `A03E6174` clears the flash state. `A03E589C` selects the trigger outputs with 0x85C. `A03E5B18` writes the flash timing registers in this order: 0x860 with the divisor argument in the upper half and the VIP clock in kHz in the lower half, 0x864 red-eye width in the upper half and delay in the lower half, 0x868 flash width in the upper half, 0x86C flash delay in the upper half, 0x870 pulse-count field (limited to 15) with bit 8 set, then 0x85C flash control. It derives timing from the active VIP clock in kHz and rescales pulse widths/delays with rounding when the clock divisors exceed the 16-bit range. The I/O mux and timing literals sit at `A03E5990`, `A03E5DE4..A03E5E74`. The camera flash shares the boost supply with the display backlight, so the idle-low pin setup must precede enabling the boost.

### W2182 buffer layout, IRQ and host transfer

| Offset | Stock programming | Reference |
|---|---|---|
| 0x1308 | Bits 1:0 hold bank count minus 1, bits 3:2 the third argument, bits 5:4 the fourth argument minus 1, bit 6 distinguishes format 9 from 8, and bit 8 comes from the sixth argument. Bits 10:9 encode seventh-argument values 0, 1, 2, 3 as 0, 2, 1, 3. | `A0398150` |
| 0x130C/10/14, 0x1318/1C/20, 0x1324/28/2C, 0x1330/34/38 | Three plane start offsets per bank in low 24 bits, preserving high bits. The four bank writers resolve the plane allocations and adjust the start for orientation. | `A039821C/A0398550/A039890C/A0398C40` |
| 0x133C | Low 13 bits are stride. | `A0399C80` |
| 0x1340 | Mask existing word with 0xF000F000. Place `(even(width)-1)&0xFFF` in the low half and `(even(height)-1)&0xFFF` in the high half. | `A0399CBC` |
| 0x1348/0x134C | Pixel mode in low four bits and secondary mode in low three bits. `A03E2164` uses 8 and 0 respectively. | `A0399D24/A0399D58` |
| 0x1398/0x13E4 | OR 0x101 into 0x1398 to enable write-path events. The optional auxiliary source sets 0x13E4 bit 0. | `A03D220C` |

1. Resolve bridge surface handles before programming offsets or copying a frame. `A035A054 → A038F648` uses region `handle & 7` and index `(handle & 0xFFFFF) >> 3`. The normal mapped-pointer result adds the device base to a memory offset. `A035A234` is a stock consumer for generic surfaces. `A03D8CBC` dispatches the copy by memory ownership, using `A03F0814` for bridge-to-host and `A03F0B58` for host-to-bridge. For an ordinary captured surface use the actual plane starts, stride and format, and retain the completed bank until the copy finishes.
2. On the JPEG path, `A03D238C` reads and writes back 0x139C to acknowledge observed events. It repeats up to five times while the bits under mask 0x11F change and accumulates observed bits. With bit 0 set, bits 4:1 identify newly completed write banks. Bit 8 marks encoder idle/completion. The helper also samples auxiliary state at 0x13E8 and, on the relevant branch, 0x1350. It reads 0x0C20 for the cumulative output **word** count. Multiply that count by four for bytes.
3. `A03DE56C` advances the JPEG ring in capture order, using the configured bank count (up to four, context +0x4C8) and bank size in bytes (+0x4D4). Queue only the words produced in each bank, bounding the last bank by the cumulative count and subtracting words already delivered. A completed encoder with no outstanding words is EOF. Detect a bank overwritten before it is retired. `A03DDE78` queues the bridge pointer, produced word count, consumed word count and flags. `A03DE090` consumes this queue and copies through `A03D8CBC(ctx,dst,src,1,nbytes)`; stock can also hand a bridge buffer to an internal consumer. Preserve the bank until all its valid words have been consumed. The completion callback reports the copied byte count.
4. For each host read use D = 0xFA000000 and S = 0xFA020000. Select 6 with a halfword write to S and read D as a byte. Select 6 again and write that byte back to D with bit 7 set, then select and read index 6 back. Select 0 with a halfword write to S and write `(bridge_pointer - D) & ~3` as a word to D. Wait for S bit 7, then read successive 32-bit words from D. The bridge increments its memory pointer. For an unaligned start, discard the leading little-endian byte lanes. For a partial final word, retain only the requested bytes. Clear index 6 bit 7 with the same select/read/write/readback sequence when the burst ends. The bridge memory command uses a memory offset. The separate register protocol adds 0x10000 to its offset.
5. `A03F0814` chunks reads at 0xA000 **bytes** in byte, halfword and word modes and calls the 1000-unit delay helper between nonfinal chunks. The tuning flags at context +0x1329C and +0x132D0 select burst mode and optional ready-poll skip. In the stock nonburst byte path `A03EFEF0` selects 0x10 instead of 0, sends the exact memory offset, reads bytes at `D + ((offset+i)&1)` and waits at word boundaries. Nonburst word path `A03F02C8` selects 0 and polls ready for each word. Use the encoder's valid word count to bound the transfer and the JPEG marker stream to identify any byte padding in the final word.

## S66, Epson S1D13716

The R65 board support identifies the host interface as S1D13716. The S65-family service circuit labels its D3501 drawing S1D13732B01 and shows the host serial link, panel link, camera pixel bus and separate I²C bus. The S66 p11 binary's serial DIF operations and camera registers match the architecture. The normal display can be transparent through the bridge. Stock viewfinder mode sends resized camera pixels from the bridge to the panel, while still output returns through the host serial bus. The S1D13716 supports YUV input, a resizer and hardware JPEG encoding. S65 schematic wiring is family evidence for S66, whose exact camera flex revision was not inspected. [Siemens S65 repair manual, camera interface](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65%20-%20SRD%20L2.5e.pdf#page=28) · [Epson S1D13716 product brief](https://www.mikrocontroller.net/attachment/10212/x53ac001.pdf)

### Serial transport, power and detection

Wake the shared bridge before accessing the sensor. Bridge wake `A12E522C` and identification (`reg 0x0000 & 0xFC == 0x68`), plus CLK32K, GPIO54/25 select/RS and GPIO58 panel select, are documented in [sgold-s66-card.md](sgold-s66-card.md), facts 1–10. Use `bridge_reg_write` at `A096E7B0` and `bridge_reg_read` at `A096E8D4` as the serial wire reference. The write sends command 0, register, value. The read sends 0x4000, register, dummy zero and finally a read word clocked by 0x8000. Register words are 16-bit. The stock arbitrates those transactions against active display pixel DMA. Do not power off the shared bridge while panel or card work still holds it.

Camera sensor bring-up sequence at `A0B30B28`, with an OS tick of about 4.6 ms:

1. Assert reset by clearing Epson GPIO1 (0x030C bit 1). Enable camera regulators by setting GPIO0 (0x030C bit 0), then sleep 6 ticks.
2. Ungate the camera block by clearing 0x0110 bit 3, then sleep 6 ticks.
3. Release reset by setting 0x030C bit 1, then sleep 0x62 ticks.
4. I²C setup through `A096F174(0)` and `A096F15C`: OR 0x0700 and then 0x0880 into bridge 0x0180.
5. Probe the board-selected sensor array (`A0B30ACC`, provider `A0ABAF9C`), with the candidate's function pointer at +0x10. On success write the clock/input field from descriptor +8 via `A096EB10`, then run its init at descriptor +0x14. On failure set 0x0110 bit 3 and clear 0x030C bit 0.

The S65-family schematic places `CAM_SENSOR_RESET` on Epson GPIO1 and `CAM_SENSOR_PD` on GPIO0. The latter feeds both enable inputs of the N3500 LP1986 camera regulator and is active high. VOUT1 is DVDD_CAMERA (2 V) and VOUT2 is AVDD_CAMERA (2.85 V) on the family drawing. The bridge controls sensor reset, regulator enable and MCLK. `A096EB10` writes `descriptor[+8] & 0x1F` to 0x0102, with stock records selecting 0x10 for OV9640 and 0x00 for AU70. Use these settings on their respective modules. [Siemens S65/SP65 service schematic, page 30](https://firmware.center/firmware/Siemens/S65%20%28Penelope%29/Service%20Docs/S65_SP65_L25e_R1.1.pdf#page=30)

After preview/JPEG is idle, request 1 reaches `A0B30BC4` and invokes selected descriptor slot +0x18. OV9640 (`A11D3BE4`) waits 0x14 ticks and AU70 (`A0ABBDCC`) waits 0x1E. Both then clear 0x0180 bit 7, set 0x0110 bit 3, wait 8 ticks, assert reset by clearing 0x030C bit 1, wait 3 ticks and drop the regulator enable by clearing 0x030C bit 0.

The production S66 accepts mobile type **6** (`hwid_check` at `A140BF28`). Type 6 selects `A87284F8` with count 2. The initializer at `A009D840` has `[A0C1D048, A15A5A50]` in that order. The ROM-to-RAM map at `A0837EA0` copies from `A0095348` to `A8720000`, which establishes this mapping even without a camera RAM dump. Read the entries' +2 and +4 halfwords for sensor dimensions and +6/+7 bytes for bus address and probe register.

| Active sensor | Record and geometry | Probe | Init and mode tables |
|---|---|---|---|
| 7, OmniVision OV9640-family | `A0C1D048`, 1280 × 1024, device 0x30 | `A11D3798` first reads the descriptor's register (+7) at its address (+6) and requires success, then reads 0x0A through `A11D3778` and expects 0x96, and caches 0x0B and the manufacturer bytes 0x1C/0x1D (`A11D37B0..A11D37F8`). EEPROM block 0x0131 can replace register tables for sensor ID 7, format 1. | `A11D3AA0` writes OV register/value pairs via `A11D3A7C`. Init table descriptors, in the order `A11D3AA0` writes them, are RAM `A872597C, A8725A1C, A87259FC, A8725A24, A87259F4, A8725A04`; the same scatter map gives ROM `A009ACC4, A009AD64, A009AD44, A009AD6C, A009AD3C, A009AD4C`. Descriptor is a LE32 pointer and LE16 byte count, stride 8. The six scripts start at `A0CB6EBD` (0xC4 bytes), `A0B8A1D8` (0x18), `A09B805C` (0x0A), `A0A63CBE` (0x18), `A122E4A8` (2) and `A147C654` (4). Mode callback `A11D405C` at +0x30. |
| 6, SEMCO AU70-family | `A15A5A50`, 1280 × 960, device 0x45 | `A0ABB050` reads device 0x45 register 0x0A, queries indirect sensor property 0x60 through `A0ABCDD0`, and accepts values 0x0E or 0x0F. The latter has a further subtype check (`A0ABB030`). EEPROM block 0x0131 with sensor ID 6 can override table descriptors. | `A0ABBA48` initializes the bridge-connected module, with a command prelude through `A0ABB9E8` followed by LE16 register/value entries through `A0ABB4D0`. Only the low data byte is transmitted, with a 16-bit subaddress. The indirect command prelude writes 0 to 0x2221, the command to 0x2223 and value to 0x2224. An indirect read writes the command to 0x2223 and 0 to 0x2226, polls 0x2226 until nonzero (a 100-iteration timeout raises a firmware error), then reads 0x2225. Default descriptor base `A872850C` (ROM `A009D854`), beginning with `A0B8C5AA`, 0x74 bytes. When property 0x60 reads 0x0F and the subtype read (`A0ABB030`) returns 1, the probe replaces ten descriptors with the tables at `A15A54EA`, `A15A5576`, `A15A55E6`, `A15A5656`, `A15A5692`, `A15A583E`, `A15A5852`, `A15A56A6`, `A15A5866` and `A15A58F2`. Mode callback `A0ABBF50` at +0x30. |

The shared stock binary also has a CIF-size candidate array. Mobile types 7–10 use `A87284F0` (ROM `A009D838`), Hitachi then Agilent. Types 0–5, 11 and 12 point to a separate three-record VGA array at `A8728500`. Those are different mobile types from a production S66. See [sgold-hwid.md](sgold-hwid.md), facts 4–7.

| Sensor ID | Module and reference | Probe | Init and modes |
|---|---|---|---|
| 4 | Agilent ADCM1700, descriptor `A0B00BB4`, name `A0B00945` | `A14D6AD8` reads 7-bit device 0x51 register 0 through bridge. The shim uses read completion as success. | `A14D6D08` configures the bus, checks internal register 4, writes 90 LE16 register/value pairs from `A0B0095A`, writes internal reg 2 = 4 and polls its readback at 4-tick intervals, then selects page 0 and writes sensor reg 4 = 1. Per-register access at `A14D6B04/A14D6BCC` selects page through 0xFE with `address >> 7` and uses subaddress `(address & 0x7F) << 1` with bit 0 set for reads. |
| 5 | Hitachi HAM49002H0-family, descriptor `A0B00C34`, name `A0B00BF8` | `A10E6E8C` reads device 0x3C register 4, expects 0x13. | `A10E6F60` configures I²C, tests sensor reg 0x3C for value 1, conditionally writes `3D=01` and waits 0x16 ticks, applies five byte pairs at `A0B00C0F` with one tick between them, then writes `3D=00`. |

These CIF records both advertise 352 × 288. The production S66 mobile-type check selects the two SXGA candidates above. The CIF records remain useful only when analyzing other mobile types in the shared binary. The sensor modes for preview and still are selected at `A0B30C74`, calling descriptor slot +0x30. Sensor read/write command builders and crop/format tables differ by module.

### Bridge sensor bus

For one-byte read with 8-bit subaddress (`A096F1FC`), each command below polls 0x0180 bit 0 clear after writing 0x0182.

| Step | 0x0188 data | 0x0184 control | 0x0182 command |
|---|---|---:|---:|
| 1 | `7-bit address << 1` | 3 | 1 |
| 2 | subaddress | 1 | 1 |
| 3 | `(address << 1) \| 1` | 3 | 1 |
| 4 | leave unchanged | 1 | 7 |

Read the byte from 0x0186 after step 4. For a one-byte write (`A096F49C`), send the shifted address with control 3, the subaddress with control 0, then the data byte with control 1. Each command is 1. Check 0x0180 bit 1 clear after the data command.

For a 16-bit subaddress write (`A096F56C`), the four data bytes are address-W, subaddress high, subaddress low and data, with control 3, 0, 0, 1 respectively. Each command is 1. For a 16-bit subaddress read (`A096F2FC`), the first four bytes are address-W, subaddress high, subaddress low and address-R with control 3, 0, 1, 3, all command 1. Next, set control 0 and issue command 3, wait for idle, and read the wanted byte from 0x0186. Finish with control 1, command 7 and another idle wait. Use bounded busy waits and preserve the serial bus lock.

### Preview

1. Preview request 2 of the stock hardware dispatcher `A10A10C0` calls `A12E60AC`. It clears 0x003C bit 0, takes the display bridge, sets 0x0240 bit 14, clears 0x2050 bit 15, writes 0x0114 = 1 then 8, and sets 0x0110 bit 0.
2. `A12E5660` uses the sensor/display descriptor for I/O mode, interface polarity and format. It writes 0x0202 = 0x0800, writes 0x0030 with 0x0101, 0x0201 or 0x0301, 0x0032/0x003C = 0, 0x0058 = 0x41 and 0x005A = 0xAF, then 0x005C with a combination from the width class, sync flags and the low two format bits. The 8-bit input starts that field at 0, 9-bit at 0x20 and 16-bit at 0x80. The two low bits are conditional on the descriptor sync flags. The exact display branch depends on panel state. See `A12E4C98` for the panel-specific serial control sequence.
3. `A12E6C30` supplies the bridge display buffer and offsets. Normal path starts at zero in 0x0210/0x0212, writes 0x0216 = 0x0108 and 0x0218 = 0xB580, then 0x021A = 0, 0x021E = 0x0100, 0x0242 = 0xB580, 0x0244 = 0, 0x022A/0x0246 = 0x1580 and 0x022C/0x0248 = 1. Literal block `A12E6E28`.
4. `A12E583C` gets a panel/sensor-specific crop from `A12FC364`, sets 0x094E bit 0 and clears bit 1, programs the resize factors equally in the low 6 bits of both bytes of 0x094C, and writes the inclusive crop in order to 0x0944, 0x0946, 0x0948 and 0x094A through `A096EC98`. It programs 0x0220=2, 0x0224=0x81, 0x0222=0x28, 0x0226=0x87, 0x0200=0x1335, 0x0208=8, 0x0328=1, 0x0240=0x25 and sets the resizer control at 0x0940. The Epson side pushes the viewfinder to its panel interface. The host receives control events. Preview pixels stay on the bridge-to-panel path.
5. Start/route sets and at once clears 0x0240 bit 14, ORs 0xC000 into 0x2050, then sets 0x0940 bits 0 and 7, writing 0x0100=1, 0x0110=0x0401, 0x0980=0, and programming interrupt/bridge state including 0x0A06=0xFF, 0x0A08=0 and 0x0A20=0x2000. The exact ordering of route writes is at `A12E6160..A12E6274`, literals `A12E6A54`.
6. Preview stop request 3 uses `A12E63B4`: clear 0x003C bit 0, write 0x0114=8 and poll 0x0A06 bit 3 for up to 50 one-tick sleeps. Clear 0x0940 bit 0 and restore the display path. Other requests can stop preview before switching to JPEG. See register literals below and the Epson sibling register map for context. [Epson S1D13719 register map](https://media.digikey.com/pdf/data%20sheets/epson%20pdfs/s1d13719_spec_rev1.5.pdf#page=116)

Preview mode sizes come from `A13E23A4`, indexed by mode as LE16 width/height pairs. Indices 0–10 are 1280×960, 640×480, 320×240, 160×120, 80×60, 352×288, 117×96, 176×144, 88×72, 44×36 and 128×96. `A12FC364` uses the full requested mode when both end coordinates are zero and inclusive bounds otherwise. It takes the sensor-mode and capture-mode widths from the table and divides each by the width of the mode in use (`A12E502C`), giving the sensor reduction factor and the display factor. For zoom step `z=zoom-1`, if `0<z<sensor_width/display_width`, center a crop with width and height `(display_factor-z)*floor(original_extent/display_factor)`. If the original reduction plus `z` exceeds the display factor, use `display_factor-z` for the resizer. `A0836F4C` takes divisor first.

### JPEG output

`A10A10C0` request 4 stops preview, selects the still sensor mode (mode 3, 4 or 6 according to the capture request), and calls `A12E5C1C`. The JPEG path uses bridge-generated bytes.

| Phase | Stock operation and reference |
|---|---|
| Seed the encoder | `A0A0D454` takes the resizer/encoder path with 0x0240 bit 14, sets 0x0940 to `(R & 0x18) \| 1`, then writes register/value pairs `09BC:C0, 09D2:0, 0F02:2, 0980:1, 1002:80, 1000:1, 1006:6, 1008:3C, 100A:0, 100C:0, 0F00:0F` in that order. Program six tables into registers stepping by two, respectively `{1200: A0C1E322, 1280: A0C1E362, 1400: A12304F8, 1440: A15A4F76, 1600: A15A5028, 1640: A163AB16}` with entry counts `{0x40,0x40,0x1C,0xB2,0x1C,0xB2}`. `A096ED30` writes one byte as a 16-bit register value. |
| Geometry and start | `A0A0D454` sets 0x0F04 to selected value 0xC4, 0x32 or 0x8F and takes dimensions from the six-byte entries at `A1633404`, indexed by sensor input selection and requested still mode. Source mode codes 0/1, 2, 3, 4 and 5 select rows 0–4. Still request 1, 2, 3 and 5 selects columns 1, 2, 3 and 4, with other values selecting column 0. In the selected six-byte entry, bytes 0 and 1 are the two reductions and LE16 at +2/+4 is width/height. `A0A0D874` seeds 0x0964/66/68/6A from the eight-byte row (four halfwords) selected by the sensor input at `A16333B4`, or at `A16333DC` when the request column is 4, then writes the packed reductions to 0x096C and 1 to 0x096E. Write 0x09D0=0x2803, then height/width to 0x100E–0x1014 (high then low for each). It writes 0x0980=0x81, 0x09A4=0x3D, zeros 0x09B0/0x09B2, writes 0x09A0=4 then 0x20 and sets 0x0960 bits 0 and 7. |
| Trigger and wait | `A12E5C1C` writes 0x0114=8 then 2, arms the bridge path, waits frame boundaries through `A12E4E1C` and triggers 0x0114=4 through `A096EB60`. It iterates with stock wait limit 0x6E ticks and 0x0A02 bit 2 as the per-wait gate. After each wait clear bit 2 in 0x0A02 before reading status 0x0982. Bit 10 is a chunk event, bit 1 is EOF and bit 9 is an error. When bit 10 is set and data is available, clear 0x0986 bit 10, copy the chunk, clear bit 10 at 0x09A0 by RMW, then set 0x0986 bit 10. Otherwise on EOF, wait for 0x1004 bit 0 to clear, drain available bytes, and clear bit 1 at 0x09A0 by RMW if data was drained. An error overrides EOF. |
| Drain | Available bytes = `4 * (read(0x09A8) + ((read(0x09AE) & 0x0300) << 8))`. For short reads use the 0x09A6 burst accessor with halfword count = bytes/2. At 501 bytes or more `A0A0D348` uses DIF DMA, waits through `A12E4F3C(500)`, and advances the destination by the completed byte count. On exit from the loop, re-read available bytes and copy them, then read two successive eight-byte groups from 0x09A6, using four explicit halfword reads per group (`A0A0D414`). Allow room for these 16 bytes even if the final callback reports fewer valid bytes. The encoded count is 0x09B4 plus 0x09B6 shifted 16 (`A0A0D3F4`). The success callback reports base pointer and encoded count plus 4. |
| Stop and restore | `A0A0D7F0` restores the saved resizer bits in 0x0960, clears 0x0240 bit 14, writes 0x09A0=4, drains two FIFO words, resets JPEG state, and returns panel ownership through the display sequence. Error or timeout takes cleanup before notification. |

The parameter and table literals for the whole JPEG sequence are together at `A0A0D938..A0A0D9E8`. Bridge IRQ enable/status/ack ordering is shared with display/card operations. Consult `A12E5C1C`, particularly `A12E5D90..A12E5F80`, for the branch-specific acknowledgments and exact final FIFO handling. The bridge product brief advertises a strobe output. The type-6 capture path uses `A0C5E87C` around a delayed trigger when the request selects that branch. Keep the default trigger path for a first capture. The camera-rail schematic is the S65 family source and a board-specific flash wiring confirmation for S66 remains open.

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
| Mobile types 0–5, 11, 12 in S66 image | ROM array `A009D848`, records `A11AC55C/A1481C34/A09CF7A0` | Three VGA modules, first ID 1, second ID 8 (Renesas M64286), third ID 3 Samsung S5X437-family. The sensor transport and default scripts for these records are below. |

For the shared S66-image VGA list, all three descriptor geometries are 640×480 and descriptor +8 selects 0x20 (the bridge clock writer retains the low five bits). Descriptors share the S66 bridge transport and ordered probing above.

| Sensor ID | Probe | Default scripts and transition entry |
|---|---|---|
| 1 | `A0BF50C0` addresses 0x3C, reads subaddress 0x01, and requires a successful read with low nibble zero. | `A0BF5118` calls the I²C configuration helper with 2, then writes 45 register/value byte pairs at `A11AC4B4`. Transition pointer +0x30 is `A0BF5460`. |
| 8, Renesas M64286 | `A1454F94` addresses 0x3C, reads subaddress 0xF0 and compares the result buffer against 0x32/0x36/0x32. The p11 read shim writes one byte even when that caller passes 3, so the final two byte comparisons depend on the caller-provided buffer. Validate this probe with an M64286 module before using the tuple as a hardware identity. | `A1455014` calls the I²C configuration helper with 2, writes three byte pairs at `A1481AC8`, waits one tick, then writes 91 pairs at `A1481AFB`. Transition pointer +0x30 is `A1455384`. |
| 3, Samsung S5X437-family | `A10E72B8` reads device 0x2D subaddress 0x2F. The probe checks transaction success. | `A10E7358` writes 127 byte pairs at `A09CF69F`, selects page 2 through register 0xEC and reads 0x1E, then selects page 0 and reads 0x23/0x24. Transition pointer +0x30 is `A10E77BC`. |

The local reference-image scan also found OV766x and PixelPlus PO2030 strings in C75, C72, CF75, CX75 and M75 stock, and W2182 `vidcap_v2.cpp` plus OV965x/AU70 module strings in SL75 v52, C81 v51 and M81 v51. S68 v52 also contains CIF initialization `A01CB178` and a sensor-ID-10 constructor `A0280F0C`. This provides no evidence that the S68 board has a populated camera. Treat those as leads. Establish the actual selector and physical bus on each model before applying any of the three board sequences above.

## Implementation checks

| Platform | First sensor transaction | First frame and teardown checks |
|---|---|---|
| EL71 | Start with 12 MHz at probe and check the appropriate ID and STOP/repeated-START pattern. Set the selected sensor's runtime clock before writing its mode table. | Queue a cache-synchronized buffer and check frame and error IRQs, plane order and reported dimensions. Drain with +0x28 bit 16 clear before recycling. |
| S75 | Check bridge identity, GPIO113 supply enable, VIP clock and the FIFO address bytes. | Check 0x1350 bank rotation in preview, then 0x139C events and monotonic 0x0C20 progress for JPEG. Read the selected banks through the memory command and validate one SOI-to-EOI image before enabling flash. |
| S66 | Check reset, supply enable and 0x0180 busy transitions, then probe the type-6 list in order. | Check bridge-to-panel preview first, then JPEG FIFO size and completion IRQs. Validate received JPEG bytes and restore panel ownership before returning from capture. |

The stock code, register commands and wiring are traced statically. The available S75 harness supplies synthetic I²C completion, and the S66 bridge emulator lacks camera frame generation. Physical capture, electrical timing and image byte order remain bench checks.

## Saved Ghidra function names

The addresses and names below were checked in reopened programs after saving.

### EL71

| Address | Function |
|---|---|
| `A01AA618` | `camera_select_power_budget` |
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
| `A057AC1C` | `i2c_select_pin_pair` |
| `A057AD4C` | `i2c_transfer_worker` |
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
| `A06E91C0` | `ov9650_set_camera_mode` |
| `A06E9710` | `ov9655_probe` |
| `A06E9814` | `ov9655_sensor_init` |
| `A06E9A7C` | `ov9655_set_camera_mode` |
| `A06E9FBC` | `mt9m111_probe` |
| `A06EA0C4` | `mt9m111_apply_register_table` |
| `A06EA168` | `mt9m111_sensor_init` |
| `A06EA3F0` | `mt9m111_set_camera_mode` |
| `A077CF60` | `camera_i2c_session_init` |
| `A077CFA8` | `camera_i2c_write_register` |
| `A077D030` | `camera_i2c_read_register` |
| `A077D0BC` | `camera_i2c_session_release` |

### S75 v47

Additional helpers confirmed by the probe and setup callers

- `A0364C84 w2182_sensor_read_registers` builds the outgoing and incoming requests with separate lengths. `A0364CF8 w2182_sensor_paged_read` adds the optional 0xF0 page select.
- `A0364DB8 w2182_sensor_apply_byte_table` walks the OV byte pairs. `A0364E64 w2182_sensor_apply_paged_table` walks the four-byte AU70 records.

| Address | Function |
|---|---|
| `A02073A4` | `w2182_configure_viewfinder` |
| `A0208030` | `w2182_sensor_probe` |
| `A0208474` | `w2182_get_sensor_id` |
| `A02AC750` | `w2182_camera_configure_vip_clock` |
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
| `A0398150` | `w2182_vp_configure_banks` |
| `A03C21A4` | `w2182_jpeg_submit_banked` |
| `A03AB554` | `w2182_program_vclk` |
| `A03C2A70` | `w2182_jpeg_submit` |
| `A03CAC90` | `w2182_vip_set_input_enable` |
| `A03CB10C` | `w2182_vip_set_run` |
| `A03D220C` | `w2182_jpeg_enable_write_irqs` |
| `A03D238C` | `w2182_jpeg_read_and_ack_status` |
| `A03D8CBC` | `w2182_copy_memory` |
| `A03DDE78` | `w2182_jpeg_enqueue_bank` |
| `A03DE090` | `w2182_jpeg_drain_to_host` |
| `A03DE56C` | `w2182_jpeg_queue_completed_banks` |
| `A03E2CB4` | `w2182_vidcap_start` |
| `A03E37CC` | `w2182_vidcap_request_jpeg` |
| `A03E3AF4` | `w2182_vidcap_stop` |
| `A03E48EC` | `w2182_vidcap_force_reset` |
| `A03E589C` | `w2182_flash_select_outputs` |
| `A03E5B18` | `w2182_flash_program_timing` |
| `A03E5FF0` | `w2182_flash_enable_and_configure` |
| `A03E6174` | `w2182_flash_disable` |
| `A03E7EEC` | `w2182_vidcap_service_banks` |
| `A03EFEF0` | `w2182_read_memory_bytes` |
| `A03F02C8` | `w2182_read_memory_words` |
| `A03F06F8` | `w2182_set_memory_burst` |
| `A03F0814` | `w2182_read_memory` |
| `A03F0FFC` | `w2182_read_reg` |
| `A03F106C` | `w2182_write_reg` |

### S66 p11

- `A096EA7C epson_camera_enable_supply` and `A096EAD4 epson_camera_disable_supply` set and clear 0x030C bit 0.
- `A096EAEC epson_camera_assert_reset` and `A096EAE0 epson_camera_release_reset` clear and set 0x030C bit 1.
- `A096EAF8 epson_camera_clear_gate_bit` and `A096EB04 epson_camera_set_gate_bit` clear and set 0x0110 bit 3.
- `A0ABCDD0 au70_read_indirect` polls 0x2226 before reading 0x2225 in the property probe described above.

| Address | Function |
|---|---|
| `A096EB10` | `epson_camera_set_input_config` |
| `A096EC98` | `epson_camera_set_crop` |
| `A096F174` | `epson_camera_i2c_reset` |
| `A096F1FC` | `epson_camera_i2c_read_reg8` |
| `A096F2FC` | `epson_camera_i2c_read_reg16` |
| `A096F49C` | `epson_camera_i2c_write_reg8` |
| `A096F56C` | `epson_camera_i2c_write_reg16` |
| `A0A0D348` | `epson_jpeg_read_fifo` |
| `A0A0D3CC` | `epson_jpeg_fifo_available` |
| `A0A0D3F4` | `epson_jpeg_get_encoded_size` |
| `A0A0D414` | `epson_jpeg_read_tail_word` |
| `A0A0D454` | `epson_jpeg_init_encoder` |
| `A0A0D7F0` | `epson_jpeg_stop_encoder` |
| `A0ABAF9C` | `epson_sensor_list_by_mobile_type` |
| `A0ABB050` | `au70_probe` |
| `A0ABBA48` | `au70_sensor_init` |
| `A0ABBDCC` | `au70_sensor_shutdown` |
| `A0B30ACC` | `epson_camera_probe_sensors` |
| `A0B30B28` | `epson_camera_power_up_and_probe` |
| `A0B30BC4` | `epson_camera_sensor_shutdown` |
| `A0BF50C0` | `epson_vga_id1_probe` |
| `A0BF5118` | `epson_vga_id1_init` |
| `A10E6E8C` | `ham49002_probe` |
| `A10E6F60` | `ham49002_sensor_init` |
| `A10E72B8` | `s5x437_probe` |
| `A10E7358` | `s5x437_sensor_init` |
| `A11D3798` | `ov9640_probe` |
| `A11D3AA0` | `ov9640_sensor_init` |
| `A11D3BE4` | `ov9640_sensor_shutdown` |
| `A11D405C` | `ov9640_set_mode` |
| `A12E5660` | `epson_camera_configure_input` |
| `A12E5C1C` | `epson_camera_capture_jpeg` |
| `A12E60AC` | `epson_camera_start_preview` |
| `A12E63B4` | `epson_camera_stop_preview` |
| `A12FC2E0` | `epson_camera_get_mode_dimensions` |
| `A12FC364` | `epson_camera_compute_view_crop` |
| `A1454F94` | `m64286_probe` |
| `A1455014` | `m64286_sensor_init` |
| `A14D6AD8` | `adcm1700_probe` |
| `A14D6B04` | `adcm1700_write_register` |
| `A14D6BCC` | `adcm1700_read_register` |
| `A14D6D08` | `adcm1700_sensor_init` |

## FW89 handset checks for EL71 and E71

1. [Back up the fullflash](../ramboot.md) before the first write-enabled RAM boot. RAM boot can write to phone storage. Use the debug RAM image for the correct model, or install the matching Camera package with the flash build. Check the v45 stock inputs with `python3 tools/re/stock_camera.py --check` with both fullflash variables set. The build accepts only the verified list and script hashes for that phone. A missing profile leaves the camera unavailable.
2. Capture serial output from launch. Open **Other → Camera**, or use the EL71 camera key. dmesg shows `camera: sensor N NAME, M MHz` (9 or 10 on EL71; 8, 9 or 10 on E71), `camera: NAME tables … applied, N writes` and `camera: CIF crop 0,32 1280x960 -> 320x240 reduced format 2 ctrl … input …`. A failed earlier candidate is normal. A zero CIF ID is the [emulator result](../emu-gaps/README.md#fixed-upstream).
3. With the Camera open, run `fw89 camera-dump` (320 × 240), then `fw89 camera-dump 0` (1280 × 1024) and `fw89 camera-dump 1` (the 1280 × 960 frame behind 640 × 480), pointing at a chart with red, green, blue, white and black patches. Each prints its file, `/card/fw89var/camera/dump-NNN-WxH.raw` (or under /data/fw89var without a card). `third_party/siecamera/tools/siecamera_raw.py render FILE --out DIR` writes every interpretation; `line420-cb-*.png` must show the chart in its colours (if `line420-cr` does, the sensor sends Cr first: report which sensor). `info FILE` lists the CIF's and the sensor's registers.
4. Check the preview's colours and orientation. Press the centre key: a JPEG at the size chosen in **Settings** (left soft key; default 1280 × 1024) goes to `/card/Pictures/IMG_NNNN.jpg`, or `/data/Pictures` without a card. dmesg shows `camera: still WxH JPEG qN: capture N ms, encode N ms`. Take one at each size; check that they open on a computer. Settings → File format also offers BMP (24-bit, `IMG_NNNN.bmp`) on every build; take one at 1280 × 1024 and check that it opens in Pictures.
5. Exit and reopen. Exit must be prompt, without the former 245 ms wait for the frame in progress. Confirm the card and PMIC still work and GPIO113 drops on exit. Keep any startup register, frame timeout or CIF error log. A drain timeout blocks further opens until reboot to keep the DMA allocation isolated.

Send the dump files, the JPEGs and dmesg.

### Corrections from the 2026-12-19 review

Checked against EL71 and E71 v45 in Ghidra. Wrong before this review:

- OV9650/OV9655 modes 4 and 5 with flag bit 1 write tables 26 then **22**, not 26 and 28 (`A06E9058`, `A06E9914`). The older text, tables "15/24, 25/26, 22/27", was also wrong.
- The capture descriptor holds three plane addresses and the total byte count, not "four output address words" (`A06038EC`, `A0519C78`).
- gpio_resource_acquire starts at `A04D17E0`, not `A04D181C`.
- FW89 read the frame as planar I420 with studio-range levels; the CIF writes format 2 as above, and the stock's sensor setup is full range.

Confirmed: the flag-4 read path forces MRPSCTRL = 1 (`A057AD4C`); i2c_init is `A04F956C`; `A01AA618` is called only from `A01A4880`; `A06031FC` inserts +0x20 bits 11:10; the Micron modes 4/5 (`A06EA318`); the RAM descriptors equal the ROM at `A12EC84C`; the S66 OV9640 probe and the S75 OV9650 probe. Not explained: a flag-4 read-modify-write block at `A057AFB0`. The S75 and S66 rows of the verification branch other than those two probes were not rechecked.
