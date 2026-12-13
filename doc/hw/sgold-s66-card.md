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
