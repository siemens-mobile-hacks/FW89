# Directory card: a deleted file stays in the host directory until the next write

- Phone(s): el71, s75 (any `--sdcard DIR`)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `block/vvfat.c` unchanged. Filed on /workspace/pmb887x-emu, binary
  `build-fresh/pmb887x-emu`; a directory card is QEMU's vvfat, `fat:rw:16:DIR` (`src/main.cpp:589`)
- Found by: the RAM-boot card-write change (D38 amended 2026-12-10, `test/emu/ramboot_test.py`)
- Status: open

## What happens

The phone deletes a file on the card (`unlink()`, FAT marks the directory entry 0xE5 and frees
the clusters, the sectors are written at once). vvfat keeps the file in the host directory. It
removes it only when the phone writes again: in the reproducer below `a.bin` is still on the host
after `fs rm /card/a.bin ok` and disappears with the next file's write; the same happens to
`c.bin` after a rename and a delete. A delete that is the last write of a session never reaches
the host directory. Writes and renames are committed at once.

## What should happen

The host directory mirrors the card as the guest leaves it: after the delete's sectors are
written, the file is gone. Evidence that FW89 writes the delete at once: the same payload and
sequence on a raw FAT image card (QEMU's eMMC model) shows only the remaining file in `mdir`
right after the instance is stopped, and `fsck.vfat -n` passes.

## Minimal reproducer

The EL71 RAM-boot debug payload (`tools/fw89.py build --board el71 --ram --debug`), booted through
`boot.sh` with a directory card holding `keep.txt`, then on the console:

```
fw89 fs write /card/a.bin 65536 1   # host: a.bin keep.txt
fw89 fs rm /card/a.bin              # fs: rm /card/a.bin ok; host: a.bin keep.txt
fw89 fs write /card/b.bin 65536 2   # host: b.bin keep.txt   (a.bin gone only now)
fw89 fs mv /card/b.bin /card/c.bin  # host: c.bin keep.txt
fw89 fs rm /card/c.bin              # host: c.bin keep.txt
fw89 fs write /card/d.bin 65536 3   # host: d.bin keep.txt   (c.bin gone only now)
fw89 fs mv /card/d.bin /card/e.bin  # host: e.bin keep.txt
fw89 fs ls /card                    # fs: ls keep.txt 50, fs: ls e.bin 65536
```

The script that drives it: [2026-12-10-vvfat-delete-needs-next-write.assets/vvfat_repro.py](2026-12-10-vvfat-delete-needs-next-write.assets/vvfat_repro.py)
(`FW89_FULLFLASH_EL71=… .venv/bin/python …/vvfat_repro.py <FW89 root>`).

## Effect on FW89

`test/emu/ramboot_test.py` checks on the host only that a directory card's original files are
unchanged; the full host-side check (nothing left behind, `fsck.vfat -n`) runs on the MMC image
card (`--card mmc`). Nothing in FW89 works around it (D13).
