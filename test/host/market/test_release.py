# SPDX-License-Identifier: MIT
"""Exercise the production verifier, planner and block reader against fake NOR."""
import hashlib
import io
import random
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/appstore'))
from release import component, encode, export_table, BASE, appstore, fw89pkg, migrations, records  # noqa: E402


def main(exe):
    assert list(migrations({'retired': {'packages': ['d']}, 'replacements': {'a': 'b', 'b': 'c'}},
                           {'c'})) == [['a','c'], ['b','c'], ['d',None]]
    try:
        list(migrations({'retired': {'packages': []}, 'replacements': {'a': 'b', 'b': 'a'}}, set()))
    except ValueError:
        pass
    else:
        raise AssertionError('replacement cycle accepted')
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        rng = random.Random(89)
        members = [('share/exact', rng.randbytes(32768)), ('share/file', rng.randbytes(53733)),
                   ('share/stored', b'stored!'), ('share/empty', b'')]
        specs = []
        for name, data in members:
            f = tmp / Path(name).name
            f.write_bytes(data)
            specs.append(f'{f.name}={f}')
        image = bytearray(b'\xff' * 131072)
        appstore.install(image, BASE, [(BASE, len(image), 65536, False)], 'core-version 0.104\n', [],
                         extra=[('res', 'demo', *specs)], managed=True)
        fields, = records(image)
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, 'w') as out:
            fw89pkg.write_manifest(out, ['fw89-package=2', 'name=demo', 'version=1',
                                         *(f'res={Path(n).name}' for n, _ in members),
                                         *(f'length={len(data)}' for _, data in members)], [])
            out.writestr('checksums', fw89pkg.checksums(members))
            index = hashlib.sha256(out.read('manifest') + out.read('checksums')).hexdigest()
            for name, data in members:
                method = zipfile.ZIP_STORED if name == 'share/stored' else zipfile.ZIP_DEFLATED
                out.writestr(name, data, method)
        root = hashlib.sha256(buf.getvalue()).hexdigest()
        (tmp / (root + '.pkg89')).write_bytes(buf.getvalue())
        exports = export_table(['export demo 0x1000 0'])
        (tmp / 'exports').write_bytes(exports)
        firmware = dict(bytes=9000, sha256='a'*64, exportsSha256=hashlib.sha256(exports).hexdigest())
        pkg = dict(id='demo', sha256=root, bytes=len(buf.getvalue()), indexSha256=index, parts=[component(fields)])
        (tmp / 'plan').write_bytes(encode(dict(format='FW89/2', platform='sgold', channel='stable',
            commit='abc1234', sdk='0.104', firmware=firmware, packages=[pkg],
            migrations=[['old','demo'],['sunset',None],['sunset-local',None]])))
        subprocess.run([exe], cwd=tmp, check=True)
        assert not (tmp / 'updates/pending').exists()
        assert (tmp / 'updates/omitted').read_bytes()[4:] == b'\0'


if __name__ == '__main__':
    main(sys.argv[1])
