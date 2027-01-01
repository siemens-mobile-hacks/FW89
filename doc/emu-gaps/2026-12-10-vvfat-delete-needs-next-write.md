# Directory card: a deleted file stays in the host directory until the next write

- Phones: any with `--sdcard DIR` (QEMU's vvfat, `fat:rw:16:DIR`)
- Status: open; `block/vvfat.c` is unchanged in 631b8405c5

## What happens

The phone deletes a file on the card: the directory entry is marked 0xE5, the clusters are freed and
the sectors are written at once. vvfat keeps the file in the host directory and removes it only when
the phone writes again. A delete that is the last write of a session never reaches the host
directory. Writes and renames are committed at once.

QEMU ends with `block/vvfat.c:2034: check_directory_consistency: Assertion 'mapping->mode &
MODE_DELETED' failed` after the phone moved a folder that has files. Seen once per run with
`packages/nano/test.py`, whose card is an image since.

## What should happen

The host directory mirrors the card as the guest leaves it. The same sequence on a raw FAT image
card shows only the remaining file in `mdir` after the instance is stopped, and `fsck.vfat -n`
passes, so the phone does write the delete at once.

## Minimal reproducer

An EL71 RAM-boot debug payload, booted with a directory card holding `keep.txt`:

```
fw89 fs write /card/a.bin 65536 1   # host: a.bin keep.txt
fw89 fs rm /card/a.bin              # fs: rm /card/a.bin ok; host: a.bin keep.txt
fw89 fs write /card/b.bin 65536 2   # host: b.bin keep.txt   (a.bin gone only now)
fw89 fs mv /card/b.bin /card/c.bin  # host: c.bin keep.txt
fw89 fs rm /card/c.bin              # host: c.bin keep.txt
```

[vvfat_repro.py](2026-12-10-vvfat-delete-needs-next-write.assets/vvfat_repro.py) drives it
(`FW89_FULLFLASH_EL71=… .venv/bin/python …/vvfat_repro.py <FW89 root>`).

## Effect on FW89

`test/emu/ramboot_test.py` checks on a directory card only that the original files are unchanged;
the full host-side check (nothing left behind, `fsck.vfat -n`) runs on the MMC image card
(`--card mmc`).
