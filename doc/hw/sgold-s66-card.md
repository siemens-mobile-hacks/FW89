# S66 removable storage controller

The Cingular S66 uses an external card controller through its display bridge.
This is distinct from the internal FFS volumes in [sgold-ffs.md](sgold-ffs.md).
The observations below are from Ghidra 12.1.3 DEV, ARM little-endian v5T,
base A0000000, and a trace of the same unmodified stock image in the emulator.
No physical card insertion or transfer was observed.

* The MMC initialization state machine references the CMD1 retry diagnostic
  at A11C2F00 from A11C2BE0. A11C2CC0 and A11C3028 enter the controller at
  A13953C4 and A1395760. The block paths near the read and write status
  diagnostics at A11C35D8 and A11C39B4 call A13957E0 at A11C349C, and
  A1395874 at A11C3804, respectively. A1395760 saves a command byte
  and four argument bytes for its worker.
* The worker at A1395084 reads status register 6106 via A096E8D4 and uses
  control register 6104. A13950D0–A1395154 updates 6102, sets 610A/6108,
  writes four argument bytes to 6110/6112/6114/6116 and the command to
  610C via A096E7B0. The register literals are at A1395544–A1395564.
  A1395428–A1395468 reads six or sixteen response bytes with a register
  stride of two, starting at 6134 or 6120.
* A096E804–A096E890 drives select and register/data through A0B31D64,
  using A0B31FD8 to send command 0000 followed by the selected register
  and value. The read sequence at A096E938 sends 4000 instead. The
  [serial DIF trace](sgold-s66-peripherals.md) shows the same transport,
  GPIO25 register/data and GPIO54 bridge select. At 1.412726–1.412730 s
  A0B30E38 (LR A0B31FE8) writes 4000 then 6102 to DIF_TB F1B00020.
  At 1.550376–1.550393 s it writes 0000, 600A, 0100, 4000, 6100.
  A13954BC uses register 600A and A13954FC selects 6100. The R65 BSP
  identifies the device on this chip select as the Epson S1D13716.
* The PMB8875 clock/reset field names alone do not establish an MMCI
  peripheral. An S66 backend needs the bridge's card interface. Its
  command completion, data transfers, presence detection, power and
  removal behavior remain unqualified. Do not substitute PMB8876 MMCI.

The [emulator gap](../emu-gaps/2026-12-13-s66-mmc.md) prevents insertion testing.

## RS-MMC command and read path

All addresses below refer to the same Cingular S66 build as above. Numbers
for registers, values and addresses are hexadecimal. Command numbers,
byte counts and rates are decimal. The observations describe this build's
legacy MMC path only.

### Transport and clock

GPIO54 selects the Epson when low. GPIO55 stays high, deselecting the
panel. GPIO25 is low for commands and high for data. At 1.412726 s in
the no-card trace each transmitted word has its own GPIO54 pulse.
A096E7B0 and A096E8D4 use the following DIF sequences.

| Operation | DIF_TB words with GPIO25 levels | Result |
| --- | --- | --- |
| Write | 0000 low, address high, value high | See A0B30E38, LR A0B31FE8 |
| Read | 4000 low, address high, 0000 high, 8000 low | A0B328A4 clocks the last word, A0B328B4 reads DIF_RB after BSY clears, LR A096E9E8 |

The controller shares the [panel bus](sgold-s66-peripherals.md).
Any future driver must serialize a whole bridge transaction with panel
updates and bound every wait, including command completion and removal.

* A1395B00–A1395B14 writes 6000 twice, first 0001 then 0009.
  At 1.41265 s the guest proceeds through 6104 bit 0, 6002=00E2 and
  6102. At 1.55037 s it writes 600C=FFFF and 600A=0100 and updates
  6100, 0A04 and 0A02. The last update sets 0A02 bit 7.
* A13956FC–A139575C uses 6104 resets 01 and 02, the initial clock
  request 390 and bit 0 of 6102. A1395668–A13956F8 divides 52000 by
  the requested rate (A0836F4C, constants at A1395D84–A1395D90).
  For integer quotient ranges 0–4, 5–62, 63–130, 131, 132–255 and
  above 255 it replaces 6100 bits 7–4 with 30, 50, 90, A0, E0 and F0
  respectively, writes 6104=80 and waits for bit 7 to clear.
  The trace shows 6100=00E0 at 3.76708 s, consistent with 133.
  The post-identification path uses ten times the decoded CSD rate
  field at A11C2E5C–A11C2E64. Neither the actual card pin frequency
  nor a safe divider at a different host clock has been measured.

### Initialization from Ghidra

1. A11C2C7C–A11C2CE8 schedules two CMD0 operations with zero argument.
2. A11C2CEC–A11C2D3C sends CMD1 with 00FF8000 (A11C2F24), checks
   response byte 0 for 3F and retries until bit 7 of byte 1 is set.
   The counter begins at 1 and A11C2BD8 rejects values above 50.
3. A11C2D40–A11C2D98 issues CMD2 with zero argument for the CID,
   then CMD3 with 00010000 to assign relative address 1.
4. A11C2E0C–A11C2E80 requests the CSD with CMD9, selects the rate,
   then sends CMD13. A11C2F70–A11C3028 selects the card with CMD7
   and requests 512-byte blocks with CMD16 argument 00000200.
   CMD9, CMD13 and CMD7 all use 00010000.

A11C2844 packs the argument most significant byte first.
A1394C20–A1394E14 sets the command mode in 6102, writes argument
bytes to 6110, 6112, 6114 and 6116, then the command index to 610C.
6104 starts CMD0 with 40, ordinary commands with 60 and CMD7 with 70.
The long response mode sets bit 2 of 6102 for CMD2, CMD9 or CMD10.
A139540C–A139546C reads one byte per register in ascending order,
6134–613E for six bytes or 6120–613E for sixteen.

A1394E18–A1394F64 programs the length in 610A (low byte) and 6108
(high byte), starts the read with 6104=68, waits for 6104 to clear and
requires (6106 & 1F) == 10 before transferring data. Subsequent blocks
use 6104=08 and repeat the status check. The stock guest's function
pointer A85151DC resolves to A096FE34. At A096FE4C–A096FE60 each byte
comes from a separate register read via A096E8D4, taking the low byte
at the same FIFO address 6118 for each iteration.

### No-card trace boundary

The stock trace reaches 6004 and reads 6134–613E, writes 600C=0070
and 600A=0070, resets via 6104=01, then launches CMD0 at 3.767918321 s.
It returns to controller cleanup at 4.76281 s and launches CMD13 with
00010000 at 4.793789545 s. Another cleanup follows at 5.78469 s.
There is no successful CMD1, response or read in this run. Zero-valued
register reads in this model cannot establish the electrical card detect
state. No card-specific PMIC transition was identified near either
launch. Card power sequencing, detection polarity, interrupts, actual
response status and safe removal still require a working stock control.

To check a local trace from a stock boot with the card argument omitted,
use the [gap reproducer](../emu-gaps/2026-12-13-s66-mmc.md) with
`--trace-io DIF,GPIO --trace-time`, then run the offline decoder.

```sh
python3 tools/sgold/mmc_trace.py build/run/sgp-card/trace.log
```

The decoder reports command launches only. In this run it printed
`CMD0 arg=00000000 start=40` and `CMD13 arg=00010000 start=60`.
It checks the GPIO selections, register write framing and ordered command
bytes. It does not infer completion or expose response or sector data.
