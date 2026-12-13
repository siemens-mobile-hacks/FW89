# One bare diagnostic for S66, S75 and S68

2026-12-13. The first feasibility check used pmb887x-emu, the Cingular S66 dump
of 2026-08-30, S75v40lg1 and S68v52. See [startup evidence](../hw/sgold-startup.md).
This is an emulator diagnostic. Production and hardware installation are outside
this result.

`os/bare/build.sh 132x176-bare` builds `build/132x176-bare/fw89-132x176.img`.
Boardgen supplies the existing S75/S68 image header (132x176) and descriptors.
The diagnostic adds a minimal S66 descriptor for the verified startup fields.
The linker limits static SDRAM to 8 MiB. SDRAM tests use the matched board's limit.

The first executable was 14,180 bytes. Each disposable flash copy contained those
same bytes from offset 0x80000, with all other bytes compared against the original.
The stock bootcores launched them normally with no PC override. All reached HB 60
after both walking-bit and own-address sweeps. GPIO62 writes covered 61 seconds of
emulator time. The last column is the longest gap in that trace.

| Profile | SCU | NOR CS0 / CS2 | HWID | CPU | SDRAM tested | Gap |
|---|---|---|---:|---:|---:|---:|
| S66 | 1A05 | 0089:880D / absent | 333 | 104 MHz | 8 MiB | 1.012 s |
| S75 | 1B10 | 0089:880D / 0089:881C | 400 | 208 MHz | 16 MiB | 1.006 s |
| S68 | 1B10 | 0020:8819 / absent | 404 | 208 MHz | 16 MiB | 1.006 s |

`FW89_BARE_HEARTBEATS=0 os/bare/build.sh --ram s66` builds the cable-only
`build/s66-ram/fw89-bare.bin`. The first payload was 22,152 bytes including the
CRC tables. The BSP loader detected PMB8875 at 115200 baud, loaded the image
at B0000000 and both checks verified 21,712 bytes at 26 MHz. The first scratch
page was A8006000. The two memory tests included A87FFFFC and reported 7 whole
MiB. No flash driver is linked. The RAM path deliberately retains the loader's
clock pending verification of self-refresh on this chip.

This supports sharing the early flash entry. It does not qualify a production
memory map, NuttX, the remaining boards or any physical device. S66 cable testing
uses the loader's memory probe before FW89 gains control. No writable filesystems
are mounted. No changes to the three existing production image memberships.
