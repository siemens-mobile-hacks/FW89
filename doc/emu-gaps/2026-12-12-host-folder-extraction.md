# Repeat extraction fails on a directory-backed memory card

- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `block/vvfat.c` unchanged.
- Phone(s) EL71
- Filed on emulator `/workspace/pmb887x-emu` at `6c57ccee4a`, binary `build-fresh/pmb887x-emu`
- Found during Documents testing
- Status open

## What happens

On a host directory exposed as a writable FAT16 card, creating a second extraction
beside a pre-existing output directory can fail with a read or write error.
The ZIP lists correctly. No second folder appears on the host in this test.

## What should happen

The second extraction should create a fresh folder and leave the original intact.
The same operation with a nine-entry archive and twelve extra files on a FAT32 image
produced two byte-identical trees. The cause of the backend difference is unconfirmed.

## Minimal reproducer

Use an EL71 debug build and a fresh directory. Set `FW89_FULLFLASH_EL71` and
`PMB887X_EMU` as for the viewer test.

```sh
python3 - <<'PY'
from pathlib import Path
import zipfile
root = Path('tmp/docfix-card')
root.mkdir(parents=True)
with zipfile.ZipFile(root / 'example.zip', 'w', zipfile.ZIP_DEFLATED) as z:
    z.mkdir('example/')
    for i in range(8):
        z.writestr(f'example/{i:02d}_some_long_name_of_a_file.txt', bytes(range(256)) * 200)
with zipfile.ZipFile(root / 'example.zip') as z:
    z.extractall(root / 'example.zip.out1')
for i in range(12):
    (root / f'test{i:02d}.txt').write_text('test')
PY
python3 tools/fw89.py flash --board el71 --debug --base "$FW89_FULLFLASH_EL71" --out tmp/docfix-test.bin
python3 tools/emu/emu.py start docfix-card --device siemens-el71 --flash tmp/docfix-test.bin --serial --sdcard tmp/docfix-card
```

Open Files → Memory card → example.zip. Press Extract all twice, keeping the initial
destination. After checking the result, run `python3 tools/emu/emu.py stop docfix-card`.

![Second extraction error](2026-12-12-host-folder-extraction.assets/error.png)

## Effect on FW89

The second copy on this card failed. Extraction to the phone succeeded in a separate
test with the same layout. No changes were made to the emulator or the card driver.
