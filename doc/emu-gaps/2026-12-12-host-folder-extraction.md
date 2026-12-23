# Repeat extraction fails on a directory-backed memory card

- Phones: el71 (any directory card)
- Status: open; `block/vvfat.c` is unchanged in 631b8405c5, not rerun

## What happens

On a host directory exposed as a writable FAT16 card, creating a second extraction beside an
existing output directory can fail with a read or write error. The ZIP lists correctly; no second
folder appears on the host.

![Second extraction error](2026-12-12-host-folder-extraction.assets/error.png)

## What should happen

The second extraction creates a fresh folder and leaves the first intact. The same operation with a
nine-entry archive and twelve extra files on a FAT32 image produced two byte-identical trees. The
cause of the difference isn't confirmed.

## Minimal reproducer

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

Open Files → Memory card → example.zip and press Extract all twice, keeping the initial destination.

## Effect on FW89

Test extraction to a card on a FAT image, not on a host directory. Extraction to the phone works.
