# Installing FW89 on the S66

## Recommendation

Start with the standalone emulator fullflash using the original three stock
volumes. Use the owner’s own S66 backup for each installation. Keep a separate
untouched copy. A merged disk is a second, opt-in migration. It changes the
filesystem layout and the return path to stock. Neither procedure has been
qualified on a physical phone. This is a plan, not a hardware flash script.

The target is the 32 MiB S66, BC65, hardware ID 333. The map below is specific
to the checked S66 layout. Other phones, including S68, require their own maps.
All offsets are raw file offsets, hexadecimal, with **exclusive** end addresses.
The S66 maps this device at A0000000. Do not enter these offsets as CPU addresses.

## Map and authority to change sectors

| Contents | File range | Treatment |
|---|---|---|
| Stock bootcore | 000000–020000 | Never write |
| FW89 startup | 080000–0A0000 | One 128 KiB sector |
| EEFULL | 220000–260000 | Never write either sector |
| FFS_B, cache | 260000–2E0000 | 4 sectors, 512 KiB |
| FFS_C, configuration | 2E0000–4E0000 | 16 sectors, 2 MiB |
| FFS, user data | 4E0000–800000 and 1800000–2000000 | 89 sectors, 11.125 MiB |
| FW89 body | 840000–FE0000 maximum | Use only the image length and retain the tail of the last sector |
| EELITE | FE0000–1000000 | Never write |
| Every other byte | All gaps and unused sectors | Preserve, including partition tables and stock-derived resources |

[Flash evidence](hw/sgold-flash.md) and [volume tables](hw/sgold-ffs.md)
identify the source descriptors. Never treat 080000 through FE0000 as a
single writable span. Its middle contains calibration, data and stock tables.
The fullflash emulator file includes private information and **must never be
written wholesale to a phone**.

## Preflight on the host

Run these commands in the SGOLD checkout with a verified stock S66 dump and a
private output directory. The first command validates the model, EEPROM and
block tables, then emits a read-only map and reference hashes. The rehearsal
uses temporary copies and deletes them on exit.

```sh
python3 -m tools.sgold.layout_plan "$FW89_FULLFLASH_S66" > s66-map.json
make -C third_party/sieffs img build/sgold-pack
python3 -m tools.sgold.rehearse_volume "$FW89_FULLFLASH_S66"
```

1. Obtain two complete reads from the same handset, with a power cycle between
   sessions if needed. Compare all bytes and reconcile any differences before
   proceeding. Keep both backups and their SHA-256 values off the device.
2. Validate model, chip, region descriptors and every block address. Export
   files and metadata from all three filesystems. Require a clean journal and
   a complete readable tree. Stop on any mismatch, corruption or unknown layout.
3. Prepare a private package and its reverse from this exact base. Include a
   hash for each complete original and proposed erase sector, and the firmware
   length and revision. Rehearse both directions offline and in the emulator.
4. Verify an independent recovery connection with the BSP RAM diagnostic.
   Retain the stock bootcore and an offline restore path. Use stable power and
   defer any hardware writes until the owner is present and approves the
   specific package.

## A. Replace the OS while keeping the stock volumes

The default package changes the startup sector and the firmware body only.
The production installer must merge untouched bytes into the last partial
sector. Validate the stock table at 83Axxx, both 89-block data runs, cache,
config, bootcore and both EEPROM areas byte for byte before the first boot.

For a future hardware installer, program and verify the body before switching
the startup sector. This ordering does not guarantee a bootable intermediate
state. An interruption can require the independent cable recovery path.
On cold boot check image integrity, board ID, display and keypad. Check that
/data, /cache and /config mount with the expected counts and no unexpected
repairs. Save, reopen and delete a temporary test file on each volume. Reboot
without the cable and verify persistence, settings and clean shutdown. Check
the changed-sector list against the package and the three volume maps.

For rollback preserve any newer user files first. With verified stock-format
volumes, restoring the original OS sectors can keep those files. Test the
result on a disposable copy under stock firmware first. If an exact return
to the backup is required, separately restore the original volume sectors,
which discards later changes. Verify every changed sector. Never overwrite
bootcore or EEPROM as part of rollback.

## B. Opt in to one shared disk

Combine exactly the existing **109 × 128 KiB = 13.625 MiB raw**. Keep the
known discontiguous data map first, append FFS_B then FFS_C. Pooling increases
the space available to one workload by up to 2.5 MiB relative to FFS alone.
It does not increase physical capacity. Record tables, the spare sector,
filesystem overhead, cache and configuration reduce usable file space.

The offline rehearsal created a fresh volume, copied 539 Data, 17 Cache and
60 Config files, compared paths and SHA-256 values after remapping, and
restored the original 32 MiB image exactly. It exercises **file contents and
directories only**. The packer does not preserve all timestamps, attributes,
record IDs or proprietary metadata. It does not produce a deployable volume.

Before enabling this option in firmware and an installer:

1. Create one new volume **offline**. Copy all trees into Data, Cache and
   Config, preserving directory structure, attributes and timestamps. Verify
   every path, payload and supported metadata field. Reject unrepresentable
   names, duplicates and insufficient free space. Retain the original
   three raw volumes as a separate rollback set.
2. Add a versioned layout identifier to the FW89 package and verify the volume
   against it at mount. Mount the filesystem once and expose its three
   directories at /data, /cache and /config. Keep the normal app paths.
   Reserve space for settings and recovery so a full media library cannot
   block essential updates. Never autoformat an unrecognized layout.
3. Check disk-full handling, interrupted writes, garbage collection, repeated
   cold boots, file changes across mount paths and shutdown in the emulator.
   Refuse a merged image with a stock-layout firmware and vice versa.
4. Rehearse a sector-by-sector recovery after every installation phase.
   A stock OS cannot consume this combined layout. Restore **all three
   original volumes and the stock OS as a matched set** before booting stock.
   Export and migrate newer files separately. Do not boot stock against a
   partial migration.

## Current boundary

The RAM diagnostic remains read-only for the phone’s stock storage. The
standalone emulator build uses guarded NOR access to the original volumes.
The optional merged layout is an offline feasibility test. No physical
installation, reset during programming or physical power-loss recovery
has been tested. The other models' layouts cannot be inferred from this one.
