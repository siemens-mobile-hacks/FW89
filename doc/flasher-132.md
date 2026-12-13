# FW89 for S66, S75 and S68

One kit covers all three 132×176 models. It contains one shared S75/S68
firmware image and one S66 image. Use Python 3.10 or newer. Keep a verified
original stock backup for this specific handset and a second copy elsewhere.
All physical installations are experimental. Only emulator testing has been
performed. Prepare an independent cable recovery path before writing.

Extract the ZIP and run these commands from its directory. Replace
`original.bin` with the path to your complete 32 MiB or 64 MiB stock backup.

```sh
sha256sum -c SHA256SUMS
python3 prepare.py --base original.bin --out private
```

Check the detected phone. Open only files from **private/install** in Siemens
web-tools Flasher. Never write an .img or a fullflash directly. Follow
**private/README.txt** for order, From Address, Size and Use From Offset.
Verify each range after writing. Stop on any mismatch, and do not boot
between writes. Check a complete new read before the first boot.

```sh
python3 prepare.py --base original.bin --verify before-first-boot.bin
```

The install files preserve the stock disk areas, bootcore and EEPROM.
FW89 can write to the disks during use. Keep all generated buffers private.
The S75 and S68 use the same firmware bytes but require their own resources,
erase boundaries and restore files. Never reuse another phone's buffers.

On S75 or S68, **private/restore** restores firmware and stock resources only.
On S66 read [the recovery instructions](s66/README.md#return-to-stock).
After starting a drive reset, restore the original disk areas together with
the original operating system. The command below prepares those recovery
files and discards later changes when they are applied.

```sh
python3 prepare.py --base original.bin --recover current-s66.bin --out rollback
```
