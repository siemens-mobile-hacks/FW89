# The EL71's flash takes any number of programs into one 1 KiB program region

- Phone(s): el71 (any board with an M58PR or Intel M18 part: 0020:8819, 0089:887E, 0089:88B0)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: spike S-lfs-block-size; again by the apps store (D115) on the owner's EL71,
  2026-12-18
- Status: open

## What happens

The emulated ST M58PR512LE (0020:8819) programs whatever it is given, wherever it is given:
a buffered program (0xE9) into a 1 KiB program region that was already programmed in object
mode succeeds, a program with 'B' half data into a region used in control mode succeeds, and an
object-mode program may start anywhere in its region. The model has no program-region state, and
nothing in `qemu/hw/block/cfi-flash/intel.c` sets the status bits SR8 or SR9
(`CFI_INTEL_STATUS_ERRORS` names them, but no path sets them).

## What should happen

ST datasheet M58PR256LE/M58PR512LE/M58PR001LE (STMicroelectronics, September 2007), sections 4.7
(Program command), 4.9 (Buffer Program command), 5.1 (Program regions), 5.2 (Program modes) and
6.1/6.2 (SR9, SR8):

- Every 256 KiB block has 256 program regions of 1 KiB, each of 32 segments of 32 bytes, each
  segment split into an 'A' half (word address bit A3 = 0: bytes 0-15) and a 'B' half (bytes
  16-31).
- A region whose first program has data only in 'A' halves is in **control mode**: it can be
  programmed again any number of times (word or buffered program), but only in 'A' halves; a zero
  in a 'B' half aborts the program with SR4 and SR9 set. It holds 512 bytes.
- A region that gets any programmed bit in a 'B' half is in **object mode**: it holds 1 KiB, takes
  only buffered programs that start on the region's first byte, and "cannot be re-programmed or
  have new data added without first erasing the entire block". A program into it aborts with SR4
  and SR8 set.
- The mode is fixed until the block is erased.

The chip's own CFI data, which the emulator serves (`parts.c` `flash_0020_8819_pri`, PRI v1.4),
declares it: the main array's erase-block record ends in `0A 00 10 00 10 00` (program region
2^10 = 1024 bytes, control-mode valid size 16 bytes, invalid size 16 bytes) and its bits-per-cell
byte is 0x12 (two bits per cell: MLC), against 0x01 for the EFA blocks. The same record is in the
emulator's 0089:887E and 0089:88B0 tables.

The stock EL71 firmware keeps to these rules on its own flash: see
[../spikes/S-lfs-block-size.md](../spikes/S-lfs-block-size.md), "The EL71's program regions"
(the stock trace replayed against them), and node-sie-ffs's description of the ELKA file system
(records up to 512 bytes in control-mode file index slots of which 16 of every 32 bytes hold
data, larger ones in 1 KiB data-area units).

Owner's EL71 (0089:887E), 2026-12-18, FW89 `9c74ef9b` with packages preinstalled by the kit:
all four packages ran, and uninstalling any of them failed. The phone's log:

```
apps: program at a1002200: programming region violation
store: Can't do it for shout: programming at a1002000 failed (-5)
```

The uninstall wrote a tombstone record: its 256-byte header at a1002000, then its body at
a1002200 in the same 1 KiB region, a second program into a region already in object mode. The
emulator completed the same uninstall (`test/emu/packages_test.py`). The store's layout now keeps
the rules by construction, and its host harness models them (D115).

## Minimal reproducer

FW89's own /data on a fresh EL71 flash, with the NOR trace, then the replay of the rules:

```sh
python3 tools/fw89.py flash --board el71 --debug
python3 tools/emu/emu.py start lfs-m18 --device siemens-el71 \
    --flash build/el71-debug/flash.bin --serial --rw --trace 'FLASH*' --trace-time
python3 tools/emu/emu.py wait lfs-m18 --serial 'fw89_main: bus OK' --timeout 120
python3 tools/emu/emu.py stop lfs-m18
python3 doc/spikes/S-lfs-block-size.assets/nortrace.py build/run/lfs-m18/trace.log --board el71
```

On the first boot (2026-12-07) the replay counts 11 buffered programs into regions already in
object mode and one object-mode program that doesn't start on its region, all of which the
emulator completed with status 0x80. On a real M58PR512LE each would end with SR4 and SR8 set.

## Effect on FW89

The emulator can't show whether a file system breaks the EL71's program regions. When this
was found, `/data` was littlefs with prog_size 16, which appended 16-byte-aligned commits into
regions it had already programmed in object mode. Since D68 `/data` is sieffs, whose layout keeps
the rules by itself and whose host simulator and trace replay check them
([../spikes/S-sieffs-data-fs.md](../spikes/S-sieffs-data-fs.md)); that the emulator accepts its
programs proves nothing about the hardware. Until the emulator models program regions, an EL71 /data change can
only be checked by replaying the trace (`nortrace.py`) or on the owner's phone. Nothing was
worked around.
