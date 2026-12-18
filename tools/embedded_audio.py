# SPDX-License-Identifier: MIT
"""Emit only allowlisted, hash-verified resources into the FW89 image: the phone's DSP stream,
temperature table, audio script, MIDI bank and SRT tones, from FW89_AUDIO_<PHONE> or
FW89_FULLFLASH_<PHONE>. The image reads them from here, never from the phone's flash; a build
without a fullflash for each of its phones fails."""
import json
import os
from pathlib import Path

if __package__:
    from . import stock_resources as f
else:
    import stock_resources as f


def generate(phones, gen):
    lines = ['/* Generated private resources. Do not commit. */', '#include <board.h>']
    cases = []
    for phone in phones:
        path = os.environ.get('FW89_AUDIO_' + phone.upper()) or os.environ.get(
            'FW89_FULLFLASH_' + phone.upper())
        if not path:
            raise ValueError(f'the {phone} image needs the stock resources of its fullflash: set '
                             f'FW89_FULLFLASH_{phone.upper()} (or FW89_AUDIO_{phone.upper()}) to it')
        name = 'flashmap.json' if len(phones) == 1 else f'flashmap-{phone}.json'
        m = json.loads((gen / name).read_bytes())
        f.check_map(phone, m)
        base = Path(path).read_bytes()
        f.check_base(phone, base, m)
        bank = f.stock_area(base, m, midi=True)
        data = f.marker(phone) + bank[:f.index_size(bank)]
        lines.append(f'static const uint8_t resources_{phone}[] __attribute__((aligned(16))) = {{')
        for at in range(0, len(data), 16):
            lines.append(','.join(f'0x{x:02x}' for x in data[at:at + 16]) + ',')
        lines.append('};')
        cases += [f'    if (fw89_board_is(FW89_PHONE_{phone.upper()})) {{',
                  f'        *bytes = sizeof(resources_{phone}) - 16;',
                  f'        return resources_{phone} + 16;', '    }']
    lines.extend(['static const uint8_t *fw89_bundled_index(size_t *bytes) {', *cases,
                  '    *bytes = 0;', '    return NULL;', '}', ''])
    target = gen / 'fw89_embedded.h'
    data = '\n'.join(lines).encode()
    if not target.exists() or target.read_bytes() != data:
        target.write_bytes(data)
