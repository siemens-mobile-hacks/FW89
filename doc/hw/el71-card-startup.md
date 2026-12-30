# EL71v45 stock startup and FAT32 allocation units

A large FAT32 card with small allocation units can stop the stock firmware during
startup, before FW89's card-boot loader runs. The stock stays at the BenQ-Siemens logo
for about two minutes, then reports exit 9 in `modeman_sm`, `P:43 A:0 CAF:3`, checksum
`0x8A01`. Seen on one EL71 and reproduced in the emulator with 1 KiB clusters. That
phone's card wasn't examined, so its cause is unknown.

## Stock evidence

- EL71v45 at 0xA0549C78 takes P and A from offsets 16 (word) and 8 (byte)
  of the state at 0xA8E2998C. The format string is at 0xA0549E38.
  The routine at 0xA0623C8C returns the callback table and count from
  0xA8EA9800. At 0xA0549CBC–0xA0549CD4 the indices of 12-byte entries
  whose byte at offset 8 is zero are appended. The exit code is 9 at
  0xA0549D0C. This reports a pending startup phase, without identifying a
  specific file or read error.
- During both a successful and failed card start, the emulator showed
  phase 43, action 0 and only callback 3 still pending. Its function
  pointer was 0xA08BC003. The phase 43 branch at 0xA08BC064 leads to
  0xA08BC1AC. Samples on the slow path included the stock's MMCI clock
  enable at 0xA054E960 and DMA clock enable at 0xA054EAB4. See
  [MMCI phase-4 startup](mmci.md#el71-phase-4-startup) for the clock setup order.
- The FW89 startup hook at the pointer 0xA083054C calls the stock file
  open routine at 0xA056E674. An emulator-only copy of the debug loader
  stored a nonzero sentinel at 0xA8D80010 immediately before open and
  updated the chunk counter after each completed chunk. With 32 KiB
  clusters the trace recorded 7,910,872 bytes and 121 of 121 chunks.
  With 1 KiB clusters all eight marker words stayed zero through exit.
  Removing the entire FW89 hook and file still reproduced the same serial
  exit record. A change to FW89's read size cannot shorten this stage.

## Controlled runs

Disposable EL71v45 copies in pmb887x-emu, Evgr SDHC patch 10541 and the
kit's 32 KiB reader unless stated. Each sparse SDHC card had one MBR
partition at sector 2048, FAT32, 512-byte sectors. The root file was read
back and compared byte for byte before boot. Times are emulator USART0 trace
seconds from startup. Successful runs reached both image checks and the UI.

| Capacity | Cluster | Image and placement | First serial | FW89 banner |
| --- | --- | --- | ---: | ---: |
| 4 GiB | 1 KiB | `ff308f30`, standard sdboot fixture | 32.212 | 32.387 |
| 32 GiB | 32 KiB | `85969baa` or `ff308f30`, contiguous | 15.510 | 15.685 |
| 32 GiB | 32 KiB | `ff308f30`, at 80% of the data area | 15.510 | 15.685 |
| 32 GiB | 32 KiB | `ff308f30`, 242 separate extents | 15.510 | 15.685 |
| 32 GiB | 32 KiB | `932c6b3c`, contiguous | 15.510 | 15.686 |
| 32 GiB | 4 KiB | `ff308f30`, contiguous | 55.137 | 55.312 |
| 32 GiB | 1 KiB | `ff308f30`, contiguous | 152.446, stock exit 9 | none |
| 32 GiB | 1 KiB | stock with 10541 only, no FW89 hook or file | 152.446, stock exit 9 | none |

The fragmented run kept 5,180 KiB resident after boot because there were too many extents for
paging. The [10541 large-read
problem](boot-handover.md#the-damaged-card-loads-evgrs-patch-10541-on-an-sdhc-card) arises after
file open and is a different failure.

A spare FAT32 card with 32 KiB allocation units is a useful control for the
physical phone. These measurements do not establish that any particular
allocation unit size guarantees success on the phone.
