# SPDX-License-Identifier: MIT
"""Exercise the firmware readers, including compressed page streams and extraction boundaries."""
import base64
import binascii
import bz2
import gzip
import io
import random
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def text_pdf(streams, fonts):
    """A page with these streams, and with Identity-H fonts /F0 to that number."""
    cmap = b'1 beginbfrange <0001> <0002> <0041> endbfrange'
    objects = [b'<</Type/Catalog/Pages 2 0 R>>', b'<</Type/Pages/Count 1/Kids[3 0 R]>>',
               b'<</Type/Page/Parent 2 0 R/MediaBox[0 0 240 320]/Contents[%s]/Resources<</Font<<%s>>>>>>'
               % (b' '.join(b'%d 0 R' % (5 + i) for i in range(len(streams))),
                  b''.join(b'/F%d %d 0 R' % (i, 5 + len(streams) + i) for i in range(fonts)))]
    for body in (cmap, *streams):
        objects.append(b'<</Length %d>>\nstream\n%s\nendstream' % (len(body), body))
    objects += [b'<</Type/Font/Subtype/Type0/Encoding/Identity-H/ToUnicode 4 0 R>>'] * fonts
    return b'%PDF-1.4\n' + b''.join(
        b'%d 0 obj\n%s\nendobj\n' % (i, body) for i, body in enumerate(objects, 1))


def pdf(armored=False, glyphs=False, predictor=None, graphics=False):
    data = bytearray(b'%PDF-1.4\n')
    offsets = {}

    def obj(i, body):
        offsets[i] = len(data)
        data.extend(f'{i} 0 obj\n'.encode() + body + b'\nendobj\n')

    obj(1, b'<</Type/Catalog/Pages 2 0 R>>')
    obj(2, b'<</Type/Pages/Count 2/Kids[4 0 R 3 0 R]/MediaBox[0 0 240 320]'
           b'/Resources<</Font<</F1 7 0 R>>>>>>')
    obj(3, b'<</Type/Page/Parent 2 0 R/Contents 5 0 R>>')
    obj(4, b'<</Type/Page/Parent 2 0 R/Contents [6 0 R]>>')
    for i, text in [(5, rb'(Page two \(end\)) Tj'), (6, b'[(Hello) -300 <46573839>] TJ')]:
        stream = b'BT /F1 14 Tf 20 250 Td ' + text + b' ET'
        if graphics and i == 6:
            stream = (b'q 0.1 0.3 0.7 rg 0 285 240 35 re f 0.9 0.4 0 rg 20 180 100 40 re f '
                      b'0 0 1 RG 20 170 m 220 170 l S Q ' + stream)
        filt = b''
        if i == 6 and glyphs:
            stream = (b'BT 1 0 0 1 20 250 Tm (F) Tj ET BT 1 0 0 1 28 250 Tm (W) Tj '
                      b'8 0 Td (8) Tj 8 0 TD (9) Tj 0 -12 Td (Next) Tj ET')
            # Literal LZW codes between clear and end, most significant bit first.
            bits = ''.join(f'{code:09b}' for code in [256, *stream, 257])
            stream = int(bits.ljust((len(bits) + 7) // 8 * 8, '0'), 2).to_bytes((len(bits) + 7) // 8, 'big')
            filt = b'/Filter/LZWDecode'
        elif i == 6:
            if predictor:
                stream = stream.ljust((len(stream) + 4) // 5 * 5)
                encoded = bytearray()
                for pos, byte in enumerate(stream):
                    mode = 1 if predictor == 2 else (pos // 5) % 5
                    if predictor != 2 and not pos % 5:
                        encoded.append(mode)
                    a = stream[pos - 1] if pos % 5 else 0
                    b = stream[pos - 5] if pos >= 5 else 0
                    c = stream[pos - 6] if pos >= 5 and pos % 5 else 0
                    near = min((a, b, c), key=lambda x: abs(a + b - c - x))
                    encoded.append((byte - (0, a, b, (a + b) // 2, near)[mode]) % 256)
                stream = encoded
            stream = zlib.compress(stream)
            filt = b'/Filter/FlateDecode'
            if armored:
                stream = base64.a85encode(stream) + b'~>'
                filt = b'/Filter[/ASCII85Decode /FlateDecode]'
            if predictor:
                params = b'<</Predictor %d/Columns 5>>' % predictor
                filt += b'/DecodeParms' + (b'[null ' + params + b']' if armored else params)
        obj(i, b'<</Length %d%s>>\nstream\n' % (len(stream), filt) + stream + b'\nendstream')
    obj(7, b'<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>')
    xref = len(data)
    data.extend(b'xref\n0 8\n0000000000 65535 f \n')
    for i in range(1, 8):
        data.extend(b'%010d 00000 n \n' % offsets[i])
    return bytes(data) + b'trailer\n<</Size 8/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n' % xref


def large_pdf(pages=2000):
    """A PDF near the reader's page limit (pdf.c PAGE_LIMIT), one line of text a page."""
    data = bytearray(b'%PDF-1.4\n')
    offsets = {}

    def obj(i, body):
        offsets[i] = len(data)
        data.extend(f'{i} 0 obj\n'.encode() + body + b'\nendobj\n')

    kids = b' '.join(b'%d 0 R' % (4 + 2 * n) for n in range(pages))
    obj(1, b'<</Type/Catalog/Pages 2 0 R>>')
    obj(2, b'<</Type/Pages/Count %d/Kids[%s]/MediaBox[0 0 240 320]'
           b'/Resources<</Font<</F1 3 0 R>>>>>>' % (pages, kids))
    obj(3, b'<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>')
    for n in range(pages):
        obj(4 + 2 * n, b'<</Type/Page/Parent 2 0 R/Contents %d 0 R>>' % (5 + 2 * n))
        stream = b'BT /F1 14 Tf 20 250 Td (Page %d) Tj ET' % (n + 1)
        obj(5 + 2 * n, b'<</Length %d>>\nstream\n' % len(stream) + stream + b'\nendstream')
    size = 4 + 2 * pages
    xref = len(data)
    data.extend(b'xref\n0 %d\n0000000000 65535 f \n' % size)
    for i in range(1, size):
        data.extend(b'%010d 00000 n \n' % offsets[i])
    return bytes(data) + b'trailer\n<</Size %d/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n' % (size, xref)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        def run(*args, ok=True):
            result = subprocess.run([sys.argv[1], *args], cwd=root, stdout=subprocess.PIPE)
            assert result.returncode == (0 if ok else 1), (args, result)
            return result.stdout

        (root / 'a.pdf').write_bytes(pdf())
        assert run('a.pdf') == b'[0]Hello FW89\n[1]Page two (end)\n'
        (root / 'layout.pdf').write_bytes(pdf(graphics=True))
        size, pixels = run('--pixels', 'layout.pdf').split(b'\n', 1)
        assert size == b'240 320'

        def pixel(x, y):
            return struct.unpack_from('=H', pixels, 2 * (240 * y + x))[0]

        assert pixel(25, 110) == 0xe320 and pixel(50, 150) == 31
        assert pixel(22, 60) == 0 and pixel(0, 319) == 65535

        def stream(obj, attrs, body):
            return (b'%d 0 obj <<%s/Length %d>>stream\n' % (obj, attrs, len(body))
                    + body + b'\nendstream\nendobj\n')

        base = pdf().replace(b'/Font<<', b'/XObject<</Form1 8 0 R>>/Font<<')
        base += stream(6, b'', b'/Form1 Do')
        form = (b'/Subtype/Form/Resources<</XObject<</A 9 0 R/B 10 0 R>>>>'
                b'/Matrix[1 0 0 1 10 0]')
        base += stream(8, form, b'q 100 0 0 100 0 0 cm /A Do Q 100 0 0 100 110 0 cm /B Do '
                       b'BT 3 Tr (ocr) Tj ET')
        rgb = b'/Subtype/Image/Width 2/Height 1/ColorSpace/DeviceRGB/BitsPerComponent 8'
        base += stream(9, rgb + b'/Filter/FlateDecode', zlib.compress(b'\xff\0\0\0\xff\0'))
        gray = b'/Subtype/Image/Width 2/Height 1/ColorSpace/DeviceGray/BitsPerComponent 1'
        mixed = base + stream(10, gray, b'\x40')
        (root / 'mixed.pdf').write_bytes(mixed)
        assert run('mixed.pdf').startswith(b'[0]ocr\n')
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert [pixel(x, 270) for x in (5, 25, 80, 140, 200)] == [65535, 63488, 2016, 0, 65535]
        (root / 'mixed.pdf').write_bytes(base + stream(10, gray + b'/Decode[1 0]', b'\x40'))
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert pixel(140, 270) == 65535 and pixel(200, 270) == 0
        stencil = b'/Subtype/Image/Width 2/Height 1/ImageMask true'
        (root / 'mixed.pdf').write_bytes(base + stream(10, stencil, b'\x40'))
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert pixel(140, 270) == 0 and pixel(200, 270) == 65535
        (root / 'mixed.pdf').write_bytes(mixed.replace(b'/MediaBox', b'/Rotate 90/MediaBox'))
        assert run('--pixels', 'mixed.pdf').startswith(b'240 180\n')
        jpeg = (ROOT / 'test/host/java/data/halves.jpg').read_bytes()
        (root / 'mixed.pdf').write_bytes(base + stream(10, b'/Subtype/Image/Filter/DCTDecode', jpeg))
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert pixel(150, 270) != 65535
        wrapped = b'/Subtype/Image/Filter[/ASCII85Decode /DCTDecode]'
        (root / 'mixed.pdf').write_bytes(base + stream(10, wrapped, base64.a85encode(jpeg) + b'~>'))
        assert run('--pixels', 'mixed.pdf').endswith(pixels)
        large = (b'/Subtype/Image/Width 600/Height 400/ColorSpace/DeviceRGB'
                 b'/BitsPerComponent 8/Filter/FlateDecode')
        image = zlib.compress(b'\x00\x00\xff' * 242000)
        (root / 'mixed.pdf').write_bytes(base + stream(10, large, image))
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert pixel(150, 270) == 31
        (root / 'mixed.pdf').write_bytes(base + stream(10, rgb, b'\0'))
        size, pixels = run('--pixels', 'mixed.pdf').split(b'\n', 1)
        assert pixel(150, 270) == 65535
        # White paint alone must not hide a usable OCR layer. A form that invokes
        # itself and an impossible image size must both leave the next operators usable.
        white = b'1 g 0 0 240 320 re f BT 3 Tr (ocr) Tj ET'
        (root / 'white.pdf').write_bytes(pdf() + stream(6, b'', white))
        assert run('--pixels', 'white.pdf') == b''
        assert run('white.pdf').startswith(b'[0]ocr\n')
        nested = base + stream(8, b'/Subtype/Form/Resources<</XObject<</Loop 8 0 R>>>>',
                               b'/Loop Do 0 g 20 20 80 80 re f')
        (root / 'loop.pdf').write_bytes(nested)
        size, pixels = run('--pixels', 'loop.pdf').split(b'\n', 1)
        assert pixel(50, 270) == 0
        huge = base + stream(10, gray.replace(b'/Width 2', b'/Width 99999999'), b'\0')
        (root / 'huge.pdf').write_bytes(huge)
        size, pixels = run('--pixels', 'huge.pdf').split(b'\n', 1)
        assert pixel(140, 270) == 65535 and pixel(25, 270) == 63488
        (root / 'ascii.pdf').write_bytes(pdf(armored=True))
        assert run('ascii.pdf') == run('a.pdf')
        for pred in (2, 15):
            for armor in (False, True):
                (root / 'pred.pdf').write_bytes(pdf(armored=armor, predictor=pred))
                assert run('pred.pdf') == run('a.pdf')
        for width in (b'0', b'7', b'99999999'):
            bad = pdf(predictor=15).replace(b'/Columns 5', b'/Columns ' + width)
            (root / 'broken.pdf').write_bytes(bad)
            assert run('broken.pdf') == b'[0][1]Page two (end)\n'
        # An edited file appends new versions under the same numbers: the last one counts, however
        # many objects there are.
        def text(i, s):
            body = b'BT /F1 14 Tf 20 250 Td (' + s + b') Tj ET'
            return b'%d 0 obj\n<</Length %d>>\nstream\n' % (i, len(body)) + body + b'\nendstream\nendobj\n'
        for extra in (0, 1, 3, 10, 20, 40):
            filler = b''.join(b'%d 0 obj\n<</X 1>>\nendobj\n' % (100 + i) for i in range(extra))
            updated = pdf() + text(5, b'middle') + filler + text(5, b'newest')
            # A new catalog and page tree with one page, the catalog from an object stream.
            (root / 'updated.pdf').write_bytes(updated)
            assert run('updated.pdf') == b'[0]Hello FW89\n[1]newest\n', extra
            catalog = b'1 0 <</Type/Catalog/Pages 20 0 R>>'
            tree = (b'20 0 obj\n<</Type/Pages/Count 1/Kids[3 0 R]>>\nendobj\n21 0 obj\n<</Type/ObjStm'
                    b'/N 1/First 4/Length %d>>\nstream\n' % len(catalog) + catalog +
                    b'\nendstream\nendobj\n')
            (root / 'updated.pdf').write_bytes(updated + tree)
            assert run('updated.pdf') == b'[0]newest\n', extra
        spaced = pdf(glyphs=True).replace(b'(Page two', b'[(a)-250.5(b)-90.7(c)-.5(d)] TJ (Page two')
        (root / 'spaced.pdf').write_bytes(spaced)
        assert b'[1]a bcd' in run('spaced.pdf'), run('spaced.pdf')
        # A page whose /Contents names an object that is the array of its streams.
        listed = pdf().replace(b'/Contents [6 0 R]', b'/Contents 9 0 R')
        (root / 'listed.pdf').write_bytes(listed + b'9 0 obj\n[6 0 R 5 0 R]\nendobj\n')
        assert run('listed.pdf') == b'[0]Hello FW89\nPage two (end)\n[1]Page two (end)\n'
        # A page tree whose /Kids names an object that is the array; one that names itself.
        kids = pdf().replace(b'/Kids[4 0 R 3 0 R]', b'/Kids 12 0 R')
        (root / 'kids.pdf').write_bytes(kids + b'12 0 obj\n[4 0 R 3 0 R]\nendobj\n')
        assert run('kids.pdf') == run('a.pdf')
        for loop in (b'12 0 R', b'[2 0 R]'):
            (root / 'kids.pdf').write_bytes(kids + b'12 0 obj\n' + loop + b'\nendobj\n')
            run('kids.pdf', ok=False)
        # Encrypted, said by the trailer or by a cross-reference stream.
        body = pdf()[:pdf().index(b'xref\n')]
        for end in (b'trailer\n<</Root 1 0 R/Encrypt 9 0 R>>\n',
                    b'10 0 obj\n<</Type/XRef/Root 1 0 R/Encrypt 9 0 R/Length 1>>\nstream\nx\n'
                    b'endstream\nendobj\n'):
            (root / 'locked.pdf').write_bytes(body + end)
            assert run('--error', 'locked.pdf') == b'encrypted\n', end
        (root / 'large.pdf').write_bytes(pdf().ljust(6 * 1024 * 1024 + 1))
        assert run('--error', 'large.pdf') == b'large\n'
        (root / 'large.pdf').write_bytes(pdf().ljust(6 * 1024 * 1024))
        assert run('--error', 'large.pdf') == b'open\n'
        # One text object in two streams, the second of which goes on with its lines.
        first = b'BT /F1 18 Tf 20 250 Td (One) Tj'
        rest = b'0 -30 Td (Two) Tj 0 -30 Td (Three) Tj ET BT 20 100 Td (Four) Tj ET'
        for streams in [(first + b' ' + rest,), (first, rest)]:
            (root / 'parts.pdf').write_bytes(text_pdf(streams, 1))
            assert run('parts.pdf') == b'[0]One\nTwo\nThree\nFour\n', streams
        # A font chosen before the text object; more fonts than are kept, and the first again.
        (root / 'font.pdf').write_bytes(text_pdf([b'/F0 9 Tf BT 20 250 Td <00010002> Tj ET'], 1))
        assert run('font.pdf') == b'[0]AB\n'
        fonts = [*range(40), 0, 39, 1]
        lines = b' 0 -5 Td '.join(b'/F%d 9 Tf <00010002> Tj' % i for i in fonts)
        (root / 'fonts.pdf').write_bytes(text_pdf([b'BT 20 250 Td ' + lines + b' ET'], 40))
        assert run('fonts.pdf') == b'[0]' + b'AB\n' * len(fonts)
        nested = pdf(glyphs=True).replace(b'/Type/Page/', b'/Group<</Type/Group>>/Type/Page/')
        (root / 'glyphs.pdf').write_bytes(nested)
        assert run('glyphs.pdf') == b'[0]FW89\nNext\n[1]Page two (end)\n'
        scan = pdf().replace(b'/Font<</F1 7 0 R>>', b'/XObject<</Image 8 0 R>>')
        scan = scan.replace(b'/Contents 5 0 R', b'').replace(b'/Contents [6 0 R]', b'')
        scan += (b'8 0 obj <</Subtype/Image/Filter/DCTDecode/Length 4>>stream\n'
                 b'\xff\xd8\xff\xd9\nendstream endobj')
        (root / 'scan.pdf').write_bytes(scan)
        assert run('scan.pdf') == b'[0]\xff\xd8\xff\xd9[1]\xff\xd8\xff\xd9'
        catalog = b'1 0 <</Type/Catalog/Pages 2 0 R>>'
        compressed = zlib.compress(catalog)
        stream = (b'8 0 obj\n<</Type/ObjStm/N 1/First 4/Length %d/Filter/FlateDecode>>'
                  b'\nstream\n' % len(compressed) + compressed + b'\nendstream\nendobj\n')
        (root / 'objects.pdf').write_bytes(b'%PDF-1.5\n' + stream + pdf()[pdf().index(b'2 0 obj'):])
        assert run('objects.pdf') == run('a.pdf')
        mapping = b'1 beginbfchar <48> <0416> endbfchar 1 beginbfrange <65> <66> <0410> endbfrange'
        mapped = pdf().replace(b'/BaseFont', b'/ToUnicode 8 0 R/BaseFont')
        mapped += b'8 0 obj <</Length %d>> stream\n' % len(mapping) + mapping + b'\nendstream endobj'
        (root / 'mapped.pdf').write_bytes(mapped)
        assert run('mapped.pdf').decode().startswith('[0]ЖАllo')
        # Ligatures as letters: TeX's codes for them, which no table explains, and Unicode's.
        tex = pdf().replace(b'(Page two \\(end\\)) Tj', b'(o\\016ce \\014 \\033 b\rc) Tj    ')
        (root / 'ligatures.pdf').write_bytes(tex)
        assert run('ligatures.pdf').endswith(b'[1]office fi ff bc\n'), run('ligatures.pdf')
        (root / 'ligatures.pdf').write_bytes(mapped.replace(b'<0416>', b'<FB03>'))
        assert run('ligatures.pdf').decode().startswith('[0]ffi')
        (root / 'bad.pdf').write_bytes(pdf().replace(b'4 0 R 3', b'2 0 R 3'))
        run('bad.pdf', ok=False)
        data = b'hello world'
        with zipfile.ZipFile(root / 'a.zip', 'w', zipfile.ZIP_DEFLATED) as z:
            z.writestr('dir/a', data)
            z.writestr('other', data * 1024)
        assert run('a.zip', '-', '-1') == b'dir/a 11\nother 11264\n'
        with zipfile.ZipFile(root / 'bzip.zip', 'w', zipfile.ZIP_BZIP2) as z:
            z.writestr('member', data * 1024)
        run('bzip.zip', 'bzip', '-1')
        assert (root / 'bzip/member').read_bytes() == data * 1024
        run('a.zip', 'cancel', '-1', 'cancel', ok=False)
        assert not (root / 'cancel').exists()
        # What was there before stays, also when cancelled at once.
        (root / 'mine/dir').mkdir(parents=True)
        (root / 'mine/dir/a').write_bytes(b'mine')
        run('a.zip', 'mine', '-1', 'cancel', ok=False)
        run('a.zip', 'mine', '-1', ok=False)
        assert (root / 'mine/dir/a').read_bytes() == b'mine'
        assert run('--why', 'a.zip', 'told', '-1') == b'good, 2 entries, 11275 bytes\n'
        broken = bytearray((root / 'a.zip').read_bytes())
        with zipfile.ZipFile(root / 'a.zip') as z:
            info = max(z.infolist(), key=lambda i: i.compress_size)
        broken[info.header_offset + 30 + len(info.filename.encode()) + info.compress_size // 2] ^= 1
        (root / 'hurt.zip').write_bytes(broken)
        assert run('--why', 'hurt.zip', 'hurt', '-1').startswith(b'other is damaged\ndamaged,')
        # Damaged entries are left out and told of; the others follow, whether their data or only the
        # checksum is wrong.
        for method in zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED:
            with zipfile.ZipFile(root / 'five.zip', 'w', method) as z:
                for i in range(5):
                    z.writestr(f'd/{i}', random.Random(i).randbytes(9000) + bytes([48 + i]) * 9000)
            broken = bytearray((root / 'five.zip').read_bytes())
            with zipfile.ZipFile(root / 'five.zip') as z:
                for i in 1, 3:
                    info = z.getinfo(f'd/{i}')
                    at = info.header_offset + 30 + len(info.filename)
                    broken[at:at + 20] = bytes(20)
            (root / 'five-hurt.zip').write_bytes(broken)
            out = f'five-{method}'
            told = run('--why', 'five-hurt.zip', out, '-1')
            assert told.startswith(b'd/1 is damaged\nd/3 is damaged\ndamaged, 5 entries,'), told
            assert sorted(p.name for p in (root / out / 'd').iterdir()) == ['0', '2', '4']
            assert (root / out / 'd/4').read_bytes() == random.Random(4).randbytes(9000) + b'4' * 9000
            assert run('--why', 'five-hurt.zip', out + '-1', '1').startswith(b'd/1 is damaged\ndamaged,')
            assert not (root / (out + '-1')).exists()
        locked = bytearray((root / 'a.zip').read_bytes())
        for sign, flags in ((b'PK\3\4', 6), (b'PK\1\2', 8)):
            at = -1
            while (at := locked.find(sign, at + 1)) >= 0:
                locked[at + flags] |= 1
        (root / 'locked.zip').write_bytes(locked)
        assert run('--why', 'locked.zip', '-', '-1') == b'password, 0 entries, 0 bytes\n'
        run('--why', 'locked.zip', 'locked', '-1')
        assert not (root / 'locked').exists()
        # A path over 255 bytes, as Russian names on a card soon have.
        far = Path('п' * 70) / ('я' * 60)
        (root / far).mkdir(parents=True)
        (root / far / 'a.zip').write_bytes((root / 'a.zip').read_bytes())
        run(far / 'a.zip', far / 'out', '-1')
        run('pack', far / 'out')
        assert (root / far / 'out/dir/a').read_bytes() == (root / 'told/dir/a').read_bytes()
        # Nothing whole came out: the folder goes too. Something did: it stays.
        broken = bytearray((root / 'a.zip').read_bytes())
        broken[broken.index(b'dir/a') + 5] ^= 0xff
        (root / 'hurt.zip').write_bytes(broken)
        run('hurt.zip', 'hurt', '-1', ok=False)
        assert not (root / 'broken').exists()
        run('a.zip', 'one', '1')
        assert (root / 'one/other').read_bytes() == data * 1024
        assert not (root / 'one/dir').exists()
        run('a.zip', 'one', '-1', ok=False)
        with zipfile.ZipFile(root / 'dirs.zip', 'w') as z:
            z.writestr('dir/first', data)
            z.writestr('dir/', b'')
            z.writestr('dir/sub/last', data * 2)
            z.writestr('dir2/other', data)
        run('dirs.zip', 'selected', '1')
        assert (root / 'selected/dir/first').read_bytes() == data
        assert (root / 'selected/dir/sub/last').read_bytes() == data * 2
        assert not (root / 'selected/dir2').exists()
        run('dirs.zip', 'marked', '-2')
        assert (root / 'marked/dir/first').read_bytes() == data
        assert (root / 'marked/dir2/other').read_bytes() == data
        assert not (root / 'marked/dir/sub').exists()
        run('pack', f'multi.zip\n@9\n{root.resolve()}/selected/dir/first\n{root.resolve()}/one/other')
        with zipfile.ZipFile(root / 'multi.zip') as packed:
            assert sorted(packed.namelist()) == ['first', 'other']
            assert packed.read('first') == data
            assert packed.read('other') == data * 1024
        # Names the card's FAT refuses. Two that become the same: the first stays, and it ends.
        (root / 'card').mkdir()
        with zipfile.ZipFile(root / 'marks.zip', 'w') as z:
            z.writestr('why?/"a*b".txt', data)
            z.writestr('why?/<c>|d', data * 2)
        run('marks.zip', '/card/marks', '-1')
        assert (root / 'card/marks/why_/_a_b_.txt').read_bytes() == data
        assert (root / 'card/marks/why_/_c__d').read_bytes() == data * 2
        run('marks.zip', 'marks', '-1')
        assert (root / 'marks/why?/"a*b".txt').read_bytes() == data
        with zipfile.ZipFile(root / 'same.zip', 'w') as z:
            z.writestr('a?', data)
            z.writestr('a*', data * 2)
        run('same.zip', '/card/same', '-1', ok=False)
        assert (root / 'card/same/a_').read_bytes() == data
        assert run('--zip', 'one', 'full') == b'full\n'
        assert not (root / 'one.zip').exists()
        (root / 'deep' / '/'.join('d' * 17)).mkdir(parents=True)
        assert run('--zip', 'deep', '-') == b'deep\n'
        (root / 'many').mkdir()
        for i in range(2048):
            (root / 'many' / str(i)).touch()
        assert run('--zip', 'many', '-') == b'many\n'
        run('pack', 'one')
        run('pack', 'one', ok=False)
        with zipfile.ZipFile(root / 'one.zip') as packed:
            assert packed.read('one/other') == data * 1024
            assert packed.getinfo('one/other').compress_type == zipfile.ZIP_DEFLATED
        run('pack', f'store.zip\n@0\n{root.resolve()}/one/other')
        with zipfile.ZipFile(root / 'store.zip') as packed:
            assert packed.getinfo('other').compress_type == zipfile.ZIP_STORED
            assert packed.read('other') == data * 1024
        # Several entries of one folder; one that is missing leaves no archive.
        run('pack', 'some.zip\nselected/dir/\nsub\nfirst')
        with zipfile.ZipFile(root / 'some.zip') as packed:
            assert sorted(packed.namelist()) == ['first', 'sub/', 'sub/last']
            assert packed.read('sub/last') == data * 2
        run('pack', 'none.zip\nselected/dir/\nfirst\nmissing', ok=False)
        run('pack', 'none.zip\nselected/dir/', ok=False)
        assert not (root / 'none.zip').exists()
        with zipfile.ZipFile(root / 'utf.zip', 'w') as z:
            z.writestr('тест.txt', data)
        run('utf.zip', 'utf', '-1')
        assert (root / 'utf/тест.txt').read_bytes() == data
        run('pack', 'utf/тест.txt')
        with zipfile.ZipFile(root / 'utf/тест.txt.zip') as z:
            assert z.read('тест.txt') == data
        # Names that aren't UTF-8 are CP866. One that isn't although the archive says so gets a
        # number, and the entries after it are there too.
        names = [b'a.txt', 'Привет.txt'.encode('cp866'), 'Мир/ё.txt'.encode('cp866'),
                 bytes(range(0x80, 0x100)), b'z.txt']
        for flag in (0, 0x800):
            out, directory = b'', b''
            for name in names:
                sizes = struct.pack('<IIIHH', zlib.crc32(data), len(data), len(data), len(name), 0)
                local = len(out)
                out += struct.pack('<IHHHHH', 0x04034b50, 20, flag, 0, 0, 0x21) + sizes + name + data
                directory += (struct.pack('<IHHHHHH', 0x02014b50, 20, 20, flag, 0, 0, 0x21) + sizes +
                              struct.pack('<HHHII', 0, 0, 0, 0, local) + name)
            end = struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(names), len(names), len(directory),
                              len(out), 0)
            (root / 'cp866.zip').write_bytes(out + directory + end)
            want = [n.decode('cp866') for n in names]
            if flag:
                want[1:4] = ['file-2', 'file-3', 'file-4']
            assert run('cp866.zip', '-', '-1').decode() == ''.join(f'{n} 11\n' for n in want)
            run('cp866.zip', f'cp866-{flag}', '2')
            assert (root / f'cp866-{flag}' / want[2]).read_bytes() == data
        with tarfile.open(root / 'a.tar', 'w') as t:
            entry = tarfile.TarInfo('./dir/a')
            entry.size = len(data)
            t.addfile(entry, io.BytesIO(data))
        (root / 'a.tgz').write_bytes(gzip.compress((root / 'a.tar').read_bytes()))
        (root / 'a.bz2').write_bytes(bz2.compress(data))
        (root / 'a.tbz2').write_bytes(bz2.compress((root / 'a.tar').read_bytes()))
        (root / 'a.gz').write_bytes(gzip.compress(data))
        (root / 'a.zst').write_bytes(bytes.fromhex('28b52ffd200b59000068656c6c6f20776f726c64'))
        # Single-segment Zstandard frame with one raw block.
        tar = (root / 'a.tar').read_bytes()
        frame = bytes.fromhex('28b52ffd60') + (len(tar) - 256).to_bytes(2, 'little')
        (root / 'a.tzst').write_bytes(frame + (len(tar) * 8 + 1).to_bytes(3, 'little') + tar)
        for ext in ('tzst', 'zip', 'tar', 'tgz', 'tbz2', 'bz2', 'gz', 'zst'):
            run('a.' + ext, ext, '-1')
            assert (root / ext / ('a' if ext in ('gz', 'zst', 'bz2') else 'dir/a')).read_bytes() == data
        # Zstandard level 3, Huffman-coded literals followed by a long match.
        digits = b''.join(f'{i:02d}'.encode() for i in range(42)) * 1024
        (root / 'digits.zst').write_bytes(bytes.fromhex(
            '28b52ffda000500100bd010042050b0ab0b90164db649f49800b83a14a9d4aa3'
            'd0965d6f91381406812539ce1a6d268bc13a6e7b353dcb31dcf9fe010054ead3958728'))
        run('digits.zst', 'digits-out', '-1')
        assert (root / 'digits-out/digits').read_bytes() == digits
        # The gzip trailer's checksum and length, a trailer cut short, and what may follow it.
        noise = random.Random(2).randbytes(200000)
        with tarfile.open(root / 'noise.tar', 'w') as t:
            for name in ('one', 'two'):
                entry = tarfile.TarInfo(name)
                entry.size = len(noise)
                t.addfile(entry, io.BytesIO(noise))
        # Zeros after the archive's end: the trailer isn't in the last block the TAR reader takes.
        tar = (root / 'noise.tar').read_bytes() + bytes(300000)
        for ext, raw, out, listed in (
                ('gz', noise, {'t': noise}, b't -1\n'),
                ('tgz', tar, {'one': noise, 'two': noise}, b'one 200000\ntwo 200000\n')):
            whole = gzip.compress(raw)
            split = len(raw) // 2
            members = gzip.compress(raw[:split]) + gzip.compress(raw[split:])
            for i, good in enumerate((whole, members, whole + bytes(1000), members + bytes(1000))):
                (root / f't.{ext}').write_bytes(good)
                assert run(f't.{ext}', '-', '-1') == listed
                run(f't.{ext}', f'{ext}-good{i}', '-1')
                for name, data_out in out.items():
                    assert (root / f'{ext}-good{i}' / name).read_bytes() == data_out
            flipped = bytearray(whole)
            flipped[len(whole) // 3] ^= 1
            first = bytearray(members)
            first[len(gzip.compress(raw[:split])) - 6] ^= 1
            crc, size = bytearray(whole), bytearray(whole)
            crc[-8] ^= 1
            size[-1] ^= 1
            for i, bad in enumerate((flipped, first, crc, size, whole[:-1], whole[:-8])):
                (root / f't.{ext}').write_bytes(bad)
                run(f't.{ext}', f'{ext}-bad{i}', '-1', ok=False)
                assert ext == 'tgz' or not (root / f'{ext}-bad{i}/t').exists()
            # The list ends where the archive does.
            (root / f't.{ext}').write_bytes(crc)
            assert run(f't.{ext}', '-', '-1') == listed
            run(f't.{ext}', f'{ext}-one', '0', ok=False)
        # So does a small one, which one block of the filter holds.
        small = bytearray((root / 'a.tgz').read_bytes())
        small[-8] ^= 1
        (root / 'small.tgz').write_bytes(small)
        assert run('small.tgz', '-', '-1') == b'dir/a 11\n'
        run('small.tgz', 'small', '-1', ok=False)
        rar = ROOT / 'third_party/libarchive/test_read_format_rar5_compressed.rar.uu'
        (root / 'a.rar').write_bytes(b''.join(binascii.a2b_uu(line)
                                    for line in rar.read_bytes().splitlines()[1:] if line != b'end'))
        run('a.rar', 'rar', '-1')
        assert (root / 'rar/test.bin').read_bytes() == b''.join(
            max(0, i * i - 3 * i + 1).to_bytes(4, 'little') for i in range(1, 301))

        def cpio(name, payload):
            fields = (1, 0o100644, 0, 0, 1, 0, len(payload), 0, 0, 0, 0, len(name) + 1, 0)
            header = b'070701' + b''.join(b'%08x' % n for n in fields) + name + b'\0'
            return header + bytes(-len(header) % 4) + payload + bytes(-len(payload) % 4)

        (root / 'a.cpio').write_bytes(cpio(b'a', data) + cpio(b'TRAILER!!!', b''))
        run('a.cpio', 'cpio', '-1')
        assert (root / 'cpio/a').read_bytes() == data
        # Cancelled while a compressed TAR's first entry is skipped: the file isn't read on.
        noise = random.Random(1).randbytes(4 << 20)
        for ext in ('gz', 'bz2'):
            with tarfile.open(root / f'big.tar.{ext}', f'w:{ext}') as t:
                entry = tarfile.TarInfo('big')
                entry.size = len(noise)
                t.addfile(entry, io.BytesIO(noise))
            assert run('--stop', f'big.tar.{ext}') == b'big 4194304\ncancelled, read little\n', ext

        for name in ('../escape', 'dir/../escape', '/absolute', 'C:/drive', 'dir/.. /escape'):
            with zipfile.ZipFile(root / 'bad.zip', 'w') as z:
                z.writestr(name, data)
            run('bad.zip', 'bad', '-1', ok=False)
            assert not (root / 'bad').exists()
        with tarfile.open(root / 'link.tar', 'w') as t:
            entry = tarfile.TarInfo('link')
            entry.type, entry.linkname = tarfile.SYMTYPE, '../escape'
            t.addfile(entry)
        run('link.tar', 'bad', '-1', ok=False)
        with zipfile.ZipFile(root / 'duplicate.zip', 'w') as z:
            z.writestr('file', data)
            z.writestr('./file', b'changed')
        run('duplicate.zip', 'dup', '-1', ok=False)
        assert (root / 'dup/file').read_bytes() == data
        # The app's PDF job: dropped while it opens, it neither waits for the open nor reads a page.
        (root / 'large.pdf').write_bytes(large_pdf())
        assert run('--drop', 'large.pdf') == b'drop: 2000 pages, the last: Page 2000\ndrop: ok\n'


if __name__ == '__main__':
    main()
