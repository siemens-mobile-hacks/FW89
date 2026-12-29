# SPDX-License-Identifier: MIT
"""Reproduce third_party/stock-resources from the reference kit.env and generated board maps."""
import argparse
import json
import os
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bt_script
import kit
import imei_cipher
import stock_resources as stock
import stock_camera
import stock_sgold_camera as camera
import vibra
import vibra_patterns
from sgold import routes, audio, ntc


def extract(out):
    manifest = {}

    def save(name, data):
        (out / name).write_bytes(data)
        manifest[name] = stock.sha(data)

    patterns = {}
    for phone in stock.MAPS:
        data = kit.base(os.environ, phone).read_bytes()
        m = json.loads((kit.ROOT / f'build/{phone}/gen/flashmap.json').read_bytes())
        stock.check_map(phone, m)
        stock.check_base(phone, data, m)
        patterns.update(vibra_patterns.read(data, False))
        if curve := vibra.extract(data):
            save('vibra.curve', curve)
        bank = stock.stock_area(data, m, midi=True)
        save(f'{phone}.f89s', bank[:stock.index_size(bank)])
        _, version, commands = bt_script.newest(data)
        payload = b''.join(struct.pack('<HB', op, len(p)) + p
                           for op, p in bt_script.vendor_commands(commands))
        name = 's68.bts' if phone == 's68' else 'common.bts'
        if name in manifest and manifest[name] != stock.sha(payload):
            raise ValueError(f'{phone}: unexpected Bluetooth commands ({version})')
        save(name, payload)
        if phone in ('s75', 'e71', 'el71'):
            for sensor, (start, exposure) in stock_camera.extract(phone, data).items():
                save(f'{phone}-{sensor}.camera', struct.pack('<H', len(start)) + start + exposure)

    if patterns.keys() != vibra_patterns.SEFF.keys():
        raise ValueError('missing vibration patterns')
    save('vibra.json', json.dumps(patterns, sort_keys=True).encode())
    dumps = routes.dumps()
    missing = sorted(routes.TYPES.keys() - dumps.keys())
    if missing:
        raise ValueError(f'missing SGOLD dumps: {", ".join(missing)}')
    s66 = dumps['s66'].read_bytes()
    audio.plan(s66)
    save('s66.audio', audio.resources(s66))
    if audio.tones(s66) != stock.srt_tones((out / 'e71.f89s').read_bytes())[-1]:
        raise ValueError('S66 tones differ from the shared table')
    table = ntc.find(s66)
    if table is None:
        raise ValueError('missing S66 temperature table')
    save('s66.ntc', table)
    steps = vibra_patterns.read(s66, True)
    if steps.keys() != vibra_patterns.TUNES.keys():
        raise ValueError('missing SGOLD vibration patterns')
    save('sgold-vibra.json', json.dumps(steps, sort_keys=True).encode())
    # Only the shared, hash-pinned firmware constants. No EEPROM bytes.
    save('imei.tables', b''.join(imei_cipher.check('s66', s66, kit.ROOT / 'build/sgold-132x176/gen')))
    tables = {}
    models = {}
    for phone, sensors in camera.SENSORS.items():
        if not sensors:
            continue
        data = dumps[phone].read_bytes()
        records = camera.records(data)
        area = camera.initialised(data)
        models[phone] = []
        for sensor in sensors:
            raw = camera.tables_of(data, sensor, records, area)
            digest = camera._digest(raw.values())
            tables[digest] = {name: value.hex() for name, value in raw.items()}
            models[phone].append([sensor, *records[sensor][1:], digest])
    save('sgold-camera.json', json.dumps([models, tables], indent=2).encode())
    for phone in routes.TYPES:
        path = dumps[phone]
        words = routes.take(phone, path)
        save(f'{phone}.sgold', struct.pack(f'<{len(words)}H', *words))
    streams = audio.collect()
    for phone in ('s65', 'cx75', 'c6v'):
        save(f'{phone}.dsp', streams[audio.R65_DSP_STREAM[phone]])
    (out / 'sha256.json').write_text(json.dumps(manifest, sort_keys=True, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kit', type=Path)
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    os.environ.update(kit.load_env(args.kit))
    args.out.mkdir(parents=True, exist_ok=True)
    extract(args.out)
