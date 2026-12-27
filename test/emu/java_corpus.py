#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs third-party J2ME jars on FW89 in the emulator, one at a time (doc/java.md).

The jars are test inputs only: none is committed, nor anything taken from one. Everything this
writes goes to tmp/java-corpus/ (git ignores tmp/).

  java_corpus.py index ROOT... [--out CSV] [--api JAR...] [-j N]
      every *.jar under the roots, deduplicated by SHA-256, the MIDlet suites only (MIDlet-1 in
      the manifest, or a .jad beside the jar): its vendor family (siemens, nokia, samsung,
      motorola, sonyericsson, midp2, midp1) and the classes and methods it names that FW89's
      MIDP and the VM's ROM do not have (--api: midp20.jar and the CLDC classes.zip).
  java_corpus.py sample INDEX --per N [--seed S] [--out LIST]
      a stratified sample: N jars of each family.
  java_corpus.py missing INDEX [--top N]
      the missing classes and methods, by the number of jars that name them.
  java_corpus.py run LIST --board B [--name NAME] [--out DIR] [--batch N] [--no-build]
                     [--shard K/N] [--flash FILE]
      runs each jar of LIST (a file of paths) on build/<board>-debug, which must be built first
      (tools/fw89.py build --board B --debug): the run packs that image into the flash
      (tmp/java-corpus/flash-B.bin, or FILE) unless --no-build reuses one. The jars of a batch
      are on the memory card (on a phone without a card slot, the S68: on /data, in a flash
      packed for the batch), the emulator is restarted for each batch and after a run that is
      stuck.
      Each jar is opened from the card, screenshots at 3, 3.7, 10 and 20 s with keys pressed in
      between, then the switcher closes it. The results go to OUT/results.csv, one sheet of
      screenshots per batch.
"""

import argparse
import csv
import hashlib
import io
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import time
import tomllib
import zipfile
from collections import Counter, defaultdict
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
OUT = ROOT / 'tmp/java-corpus'

FAMILIES = ('siemens', 'nokia', 'samsung', 'motorola', 'sonyericsson', 'lg', 'midp2', 'midp1')
VENDOR_PACKAGES = (('com/siemens/mp/', 'siemens'), ('com/nokia/mid/', 'nokia'),
                   ('com/samsung/', 'samsung'), ('com/motorola/', 'motorola'),
                   ('com/sonyericsson/', 'sonyericsson'), ('com/mascotcapsule/', 'sonyericsson'),
                   ('mmpp/', 'lg'), ('com/lge/', 'lg'))


def excluded(path, name=''):
    """bsReader is outside the game and application compatibility corpus."""
    return (Path(path).name.casefold() in ('bsreader.jar', '._bsreader.jar')
            or name.strip().casefold() == 'bsreader')


def jar_list(path):
    return [p for line in Path(path).read_text().splitlines()
            if (p := line.strip()) and not excluded(p)]


# ---------------------------------------------------------------- class files

def parse_class(data):
    """(this, super, interfaces, methods {name+desc}, fields {name}, refs) of a class file;
    refs: ('C', class) | ('M', class, name, desc) | ('F', class, name)."""
    if data[:4] != b'\xca\xfe\xba\xbe':
        raise ValueError('not a class file')
    n = struct.unpack_from('>H', data, 8)[0]
    pos = 10
    cp = [None] * n
    i = 1
    while i < n:
        tag = data[pos]
        if tag == 1:
            ln = struct.unpack_from('>H', data, pos + 1)[0]
            cp[i] = ('U', data[pos + 3:pos + 3 + ln].decode('utf-8', 'replace'))
            pos += 3 + ln
        elif tag in (3, 4):
            pos += 5
        elif tag in (5, 6):
            pos += 9
            i += 1
        elif tag in (7, 8, 16):
            cp[i] = ('C' if tag == 7 else 'S', struct.unpack_from('>H', data, pos + 1)[0])
            pos += 3
        elif tag in (9, 10, 11, 12, 18):
            a, b = struct.unpack_from('>HH', data, pos + 1)
            cp[i] = ({9: 'F', 10: 'M', 11: 'M', 12: 'N', 18: 'D'}[tag], a, b)
            pos += 5
        elif tag == 15:
            pos += 4
        else:
            raise ValueError(f'constant pool tag {tag}')
        i += 1

    def utf(k):
        return cp[k][1]

    def cls(k):
        return utf(cp[k][1])

    access, this, sup, nif = struct.unpack_from('>HHHH', data, pos)
    pos += 8
    ifaces = [cls(struct.unpack_from('>H', data, pos + 2 * j)[0]) for j in range(nif)]
    pos += 2 * nif

    def members():
        nonlocal pos
        cnt = struct.unpack_from('>H', data, pos)[0]
        pos += 2
        out = []
        for _ in range(cnt):
            _, nm, ds, na = struct.unpack_from('>HHHH', data, pos)
            pos += 8
            for _ in range(na):
                pos += 6 + struct.unpack_from('>I', data, pos + 2)[0]
            out.append((utf(nm), utf(ds)))
        return out

    fields = {nm for nm, _ in members()}
    methods = {nm + ds for nm, ds in members()}
    refs = []
    for e in cp:
        if not e:
            continue
        if e[0] == 'C':
            refs.append(('C', utf(e[1])))
        elif e[0] in ('F', 'M'):
            nt = cp[e[2]]
            if e[0] == 'M':
                refs.append(('M', cls(e[1]), utf(nt[1]), utf(nt[2])))
            else:
                refs.append(('F', cls(e[1]), utf(nt[1])))
    return (cls(this), cls(sup) if sup else None, ifaces, methods, fields, refs)


# Operand bytes of the JVM's opcodes, but the switches and wide (handled in code_constants).
_OPLEN = [0] * 256
for _ops, _n in (((0x10, 0x12, 0x15, 0x16, 0x17, 0x18, 0x19, 0x36, 0x37, 0x38, 0x39, 0x3a,
                   0xa9, 0xbc), 1),
                 ((0x11, 0x13, 0x14, 0x84, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa0, 0xa1,
                   0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
                   0xb8, 0xbb, 0xbd, 0xc0, 0xc1, 0xc6, 0xc7), 2),
                 ((0xc5,), 3), ((0xb9, 0xba, 0xc8, 0xc9), 4)):
    for _op in _ops:
        _OPLEN[_op] = _n


def code_constants(data):
    """The int constants a class's code pushes (iconst, bipush, sipush) or switches on."""
    out = set()
    n = struct.unpack_from('>H', data, 8)[0]
    pos, i, utf = 10, 1, {}
    while i < n:
        tag = data[pos]
        if tag == 1:
            ln = struct.unpack_from('>H', data, pos + 1)[0]
            utf[i] = data[pos + 3:pos + 3 + ln]
            pos += 3 + ln
        elif tag in (5, 6):
            pos += 9
            i += 1
        elif tag in (7, 8, 16):
            pos += 3
        elif tag == 15:
            pos += 4
        else:
            pos += 5
        i += 1
    pos += 6
    pos += 2 + 2 * struct.unpack_from('>H', data, pos)[0]
    for is_method in (False, True):
        cnt = struct.unpack_from('>H', data, pos)[0]
        pos += 2
        for _ in range(cnt):
            na = struct.unpack_from('>H', data, pos + 6)[0]
            pos += 8
            for _ in range(na):
                name, ln = struct.unpack_from('>HI', data, pos)
                if is_method and utf.get(name) == b'Code':
                    clen = struct.unpack_from('>I', data, pos + 10)[0]
                    code = data[pos + 14:pos + 14 + clen]
                    pc = 0
                    while pc < len(code):
                        op = code[pc]
                        if 0x02 <= op <= 0x08:
                            out.add(op - 3)
                        elif op == 0x10:
                            out.add(struct.unpack_from('>b', code, pc + 1)[0])
                        elif op == 0x11:
                            out.add(struct.unpack_from('>h', code, pc + 1)[0])
                        if op in (0xaa, 0xab):
                            p = pc + 1 + (3 - pc % 4)
                            if op == 0xaa:
                                lo, hi = struct.unpack_from('>ii', code, p + 4)
                                if hi - lo < 4096:
                                    out.update(range(lo, hi + 1))
                                pc = p + 12 + 4 * (hi - lo + 1)
                            else:
                                npairs = struct.unpack_from('>i', code, p + 4)[0]
                                for k in range(npairs):
                                    out.add(struct.unpack_from('>i', code, p + 8 + 8 * k)[0])
                                pc = p + 8 + 8 * npairs
                            continue
                        if op == 0xc4:
                            pc += 6 if code[pc + 1] == 0x84 else 4
                            continue
                        pc += 1 + _OPLEN[op]
                pos += 6 + ln
    return out


# The key codes of the phones' own sets (doc/java.md, "Key codes").
KEY_SETS = {'siemens': {-59, -60, -61, -62}, 'nokia': {-6, -7}, 'motorola': {-20, -21, -22}}


def key_style(consts):
    """Which phones' key codes a jar's code compares with."""
    return ' '.join(k for k, v in KEY_SETS.items() if len(v & consts) >= len(v) - (k == 'siemens'))


def load_api(paths):
    api = {}
    for p in paths:
        with zipfile.ZipFile(p) as z:
            for n in z.namelist():
                if n.endswith('.class'):
                    try:
                        c = parse_class(z.read(n))
                    except Exception:
                        continue
                    api[c[0]] = c[:5]
    return api


def missing_refs(classes, api):
    """The refs of a jar's classes that neither the jar nor the API resolves."""
    def lookup(name):
        return classes.get(name) or api.get(name)

    def has(name, member, kind, seen=None):
        seen = seen if seen is not None else set()
        if name in seen:
            return None
        seen.add(name)
        c = lookup(name)
        if c is None:
            return None
        if member in (c[3] if kind == 'M' else c[4]):
            return True
        for s in ([c[1]] if c[1] else []) + list(c[2]):
            r = has(s, member, kind, seen)
            if r:
                return True
        return False

    miss = set()
    for c in classes.values():
        for r in c[5]:
            name = r[1]
            if name.startswith('['):
                continue
            if lookup(name) is None:
                miss.add('class ' + name)
                continue
            if r[0] == 'C':
                continue
            member = r[2] + r[3] if r[0] == 'M' else r[2]
            if has(name, member, r[0]) is False:
                miss.add(f'{"method" if r[0] == "M" else "field"} {name}.{member}')
    return miss


# ---------------------------------------------------------------- index

def read_manifest(z):
    try:
        raw = z.read('META-INF/MANIFEST.MF')
    except KeyError:
        return {}
    text = raw.decode('utf-8', 'replace').replace('\r\n', '\n').replace('\r', '\n')
    out, key = {}, None
    for line in text.split('\n'):
        if line.startswith(' ') and key:
            out[key] += line[1:]
        elif ':' in line:
            key, _, val = line.partition(':')
            key = key.strip()
            out[key] = val.strip()
    return out


def family(refs, manifest):
    pk = set()
    for r in refs:
        for prefix, fam in VENDOR_PACKAGES:
            if r[1].startswith(prefix):
                pk.add(fam)
    for fam in ('siemens', 'samsung', 'nokia', 'motorola', 'sonyericsson', 'lg'):
        if fam in pk:
            return fam
    prof = manifest.get('MicroEdition-Profile', '')
    uses2 = any(r[1].startswith('javax/microedition/lcdui/game/') or
                r[1].startswith('javax/microedition/media/') for r in refs)
    return 'midp2' if ('2.' in prof or uses2) else 'midp1'


_API = None


def _init(api_paths):
    global _API
    _API = load_api(api_paths) if api_paths else None


def index_one(path):
    try:
        data = Path(path).read_bytes()
    except OSError as e:
        return {'path': path, 'error': f'read: {e}'}
    sha = hashlib.sha256(data).hexdigest()
    row = {'path': path, 'sha256': sha, 'size': len(data)}
    try:
        z = zipfile.ZipFile(io.BytesIO(data))
        man = read_manifest(z)
        classes, bad, consts = {}, 0, set()
        for n in z.namelist():
            if n.endswith('.class'):
                try:
                    raw = z.read(n)
                    c = parse_class(raw)
                    classes[c[0]] = c
                    consts |= code_constants(raw)
                except Exception:
                    bad += 1
    except Exception as e:
        row['error'] = f'zip: {e}'[:120]
        return row
    jad = Path(path).with_suffix('.jad')
    row.update(name=man.get('MIDlet-Name', ''), midlet1=man.get('MIDlet-1', ''),
               profile=man.get('MicroEdition-Profile', ''),
               jad=int(jad.exists()), classes=len(classes), badclasses=bad)
    refs = [r for c in classes.values() for r in c[5]]
    row['family'] = family(refs, man)
    row['keys'] = key_style(consts)
    row['vendor_pkgs'] = ' '.join(sorted({'/'.join(r[1].split('/')[:3]) for r in refs
                                         if r[1].startswith(('com/', 'mmpp/'))
                                         and r[1] not in classes}))
    if _API is not None:
        row['missing'] = ' | '.join(sorted(missing_refs(classes, _API)))
    return row


def cmd_index(a):
    paths = []
    for r in a.roots:
        for dp, _, files in os.walk(r):
            for f in files:
                if f.lower().endswith('.jar') and not excluded(f):
                    paths.append(os.path.join(dp, f))
    print(f'index: {len(paths)} jars', flush=True)
    rows, seen = [], {}
    fields = ['sha256', 'path', 'size', 'name', 'midlet1', 'profile', 'jad', 'family', 'keys',
              'classes', 'badclasses', 'vendor_pkgs', 'missing', 'dups', 'error']
    with ProcessPoolExecutor(a.jobs, initializer=_init, initargs=(a.api,)) as ex:
        for k, row in enumerate(ex.map(index_one, paths, chunksize=16)):
            if k % 1000 == 0:
                print(f'index: {k}', flush=True)
            if excluded(row['path'], row.get('name', '')):
                continue
            sha = row.get('sha256')
            if sha and sha in seen:
                seen[sha]['dups'] = seen[sha].get('dups', 0) + 1
                continue
            row['dups'] = 0
            if sha:
                seen[sha] = row
            rows.append(row)
    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open('w', newline='') as f:
        w = csv.DictWriter(f, fields)
        w.writeheader()
        for row in rows:
            w.writerow({k: row.get(k, '') for k in fields})
    mid = [r for r in rows if r.get('midlet1') or r.get('jad')]
    print(f'index: {len(rows)} distinct, {len(mid)} MIDlet suites: ' +
          ', '.join(f'{k} {v}' for k, v in Counter(r['family'] for r in mid).most_common()))


def read_index(path):
    with open(path, newline='') as f:
        return [r for r in csv.DictReader(f) if (r['midlet1'] or r['jad'] == '1')
                and not r['error'] and not excluded(r['path'], r['name'])]


def cmd_sample(a):
    rows = read_index(a.index)
    rnd = random.Random(a.seed)
    by = defaultdict(list)
    for r in rows:
        by[r['family']].append(r)
    picked = []
    for fam in FAMILIES:
        lst = sorted(by[fam], key=lambda r: r['sha256'])
        rnd.shuffle(lst)
        picked += lst[:a.per]
    Path(a.out).write_text(''.join(r['path'] + '\n' for r in picked))
    print(f'sample: {len(picked)} jars to {a.out}')


def cmd_missing(a):
    rows = read_index(a.index)
    cnt = Counter()
    for r in rows:
        for m in filter(None, r['missing'].split(' | ')):
            cnt[m] += 1
    print(f'{sum(1 for r in rows if r["missing"])} of {len(rows)} suites name something missing')
    for m, n in cnt.most_common(a.top):
        print(f'{n:6} {m}')


# ---------------------------------------------------------------- run

ANSI = re.compile(r'\x1b\[[0-9;]*m')
THROWN = re.compile(r'((?:java|javax|com|fw89)\.[\w.$]*(?:Exception|Error))(?::\s*(\S.*))?')
CRASH = re.compile(r'Assertion|arm_(?:syscall|prefetch|data)?abort|up_assert|PANIC|Syscall from')
NO_CARD = ('s68',)
CATEGORIES = ('draws+responds', 'draws+animates', 'draws only', 'black', 'exception', 'stuck',
              'out of memory', 'vm fatal', 'phone crash', 'bad jar')


class Phone:
    """One emulator instance with a card of jars."""

    def __init__(self, name, board, flash, card):
        self.name, self.board, self.flash, self.card = name, board, flash, card
        self.log = ROOT / 'build/run' / name / 'serial.log'
        roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from key_log import QEMU_KEYS, qemu_keys
        self.keys = qemu_keys(board, roles)
        self.keys.update({f'{n}': str(n) for n in range(10)}, star=QEMU_KEYS['STAR'],
                         hash=QEMU_KEYS['HASH'])

    def emu(self, *args, quiet=True):
        r = subprocess.run([PY, 'tools/emu/emu.py', *[str(x) for x in args]], cwd=ROOT,
                           capture_output=quiet, text=True)
        return r.returncode == 0

    def start(self):
        card = ['--sdcard', self.card] if self.card else []
        self.emu('start', self.name, '--device', f'siemens-{self.board}', '--flash', self.flash,
                 '--serial', *card)
        ok = self.emu('serial', self.name, '--expect', 'input: END released', '--timeout', '150')
        phone_sleep(self.name, 3)
        self.emu('serial', self.name, '--send', r'fw89 test-cfg hold=1 noanim=1\n',
                 '--timeout', '3')
        return ok

    def stop(self):
        self.emu('stop', self.name)

    def mark(self):
        try:
            return self.log.stat().st_size
        except OSError:
            return 0

    def since(self, start):
        try:
            raw = self.log.read_bytes()[start:]
        except OSError:
            return []
        return [ln for ln in ANSI.sub('', raw.decode('utf-8', 'replace')).splitlines()
                if ln.strip()]

    def wait(self, regex, start, timeout):
        end = PhoneDeadline(self.name, timeout)
        while not end.expired():
            for ln in self.since(start):
                if re.search(regex, ln):
                    return ln
            time.sleep(0.2)
        return None

    def send(self, line, expect, timeout=10):
        return self.emu('serial', self.name, '--send', line + r'\n', '--expect', expect,
                        '--timeout', str(timeout))

    def key(self, *roles):
        for r in roles:
            self.emu('key', self.name, self.keys[r])
            time.sleep(0.35)

    def shot(self, path):
        return self.emu('shot', self.name, path)


def screen_stats(path):
    from PIL import Image
    try:
        im = Image.open(path).convert('RGB')
    except Exception:
        return None
    colors = im.getcolors(1 << 16) or []
    top = max(colors)[0] if colors else 0
    return {'uniform': top / (im.width * im.height), 'colors': len(colors) or 65536,
            'bytes': im.tobytes()}


def classify(lines, shots, stopped, crashed):
    text = '\n'.join(lines)
    thrown = [m.group(1) + (': ' + m.group(2)[:80] if m.group(2) else '')
              for ln in lines if (m := THROWN.search(ln))]
    detail = '; '.join(dict.fromkeys(thrown))[:300]
    ended = re.search(r'javad: \S+ MIDlet +(exited|failed) (-?\d+) in (\d+) ms', text)
    if crashed:
        return 'phone crash', detail
    if 'VM fatal error' in text:
        return 'vm fatal', detail
    if 'OutOfMemoryError' in text:
        return 'out of memory', detail
    if not stopped:
        return 'stuck', detail
    if re.search(r'MIDlet failed: java\.(io\.IOException|lang\.ClassNotFoundException)|'
                 r'no MIDlet-1|bad jar', text) and not any(shots):
        return 'bad jar', detail
    st = [screen_stats(s) if s else None for s in shots]
    drawn = [s for s in st if s and s['uniform'] < 0.97]
    # -4 (-EINTR) is the VM stopped by the switcher's close, this script's own end of the run:
    # with the dynamic compiler the emulator gives a run less phone time than host time.
    early_end = ended and int(ended.group(3)) < 19000 and ended.group(2) != '-4'
    failed = 'MIDlet failed:' in text or (ended and (ended.group(1) == 'failed' or
                                                    ended.group(2) != '0'))
    # A failed run leaves Java's output screen, which is drawn.
    if (early_end or 'MIDlet failed:' in text) and (failed or not drawn):
        return 'exception', detail or f'{ended.group(1)} {ended.group(2)}'
    if not drawn:
        return ('exception' if thrown else 'black'), detail
    a, a2, b, c = (s['bytes'] if s else None for s in st)
    animates = a is not None and a2 is not None and a != a2
    if not animates and a is not None and ((b is not None and b != a) or
                                          (c is not None and c != b)):
        return 'draws+responds', detail
    if animates:
        return 'draws+animates', detail
    return 'draws only', detail


def run_jar(ph, jar, shots_dir, tag):
    start = ph.mark()
    shots = [shots_dir / f'{tag}-{s}.png' for s in ('03', '04', '10', '20')]
    if not ph.send(f'fw89 j2me open {jar}', 'j2me: opened', 15):
        return 'phone crash', 'no console', shots
    t0 = time.monotonic()

    def at(t):
        d = t0 + t - time.monotonic()
        if d > 0:
            phone_sleep(ph.name, d)

    def ended():
        return any(re.search(r'javad: \S+ MIDlet +(exited|failed)', ln) for ln in ph.since(start))

    taken = [None] * 4
    for i, (t, keys) in enumerate(((3, ()), (3.7, ('soft_left', 'center', '5')),
                                   (10, ('up', 'down', 'left', 'right', '2', '8', '5', 'center',
                                         'soft_left', '1')),
                                   (20, ()))):
        at(t)
        if ph.shot(shots[i]):
            taken[i] = shots[i]
        if ended():
            break
        ph.key(*keys)
    crashed = any(CRASH.search(ln) for ln in ph.since(start))
    stopped = True
    if not crashed and not ended():
        mk = ph.mark()
        ph.key('app_switcher')  # on the card after Java's: Left to it, # closes it
        phone_sleep(ph.name, 1)
        ph.key('left')
        time.sleep(0.5)
        ph.key('hash')
        got = ph.wait(r'javad: stopped in \d+ ms|does not stop|javad: \S+ MIDlet +(exited|failed)',
                      mk, 20)
        stopped = bool(got) and 'does not stop' not in got
        if stopped:
            ph.wait(r'javad: \S+ MIDlet +(exited|failed)', mk, 8)
    lines = ph.since(start)
    crashed = crashed or any(CRASH.search(ln) for ln in lines)
    cat, detail = classify(lines, taken, stopped, crashed)
    (shots_dir / f'{tag}.log').write_text('\n'.join(lines) + '\n')
    return cat, detail, taken


def sheet(rows, out):
    from PIL import Image, ImageDraw
    if not rows:
        return
    w, h, lab = 120, 160, 150
    im = Image.new('RGB', (lab + 3 * (w + 4), len(rows) * (h + 4)), 'white')
    d = ImageDraw.Draw(im)
    for i, (name, cat, shots) in enumerate(rows):
        y = i * (h + 4)
        d.text((2, y + 2), name[:24], fill='black')
        d.text((2, y + 16), cat, fill='blue')
        for j, s in enumerate([shots[0], shots[2], shots[3]]):
            if s and Path(s).exists():
                im.paste(Image.open(s).convert('RGB').resize((w, h)), (lab + j * (w + 4), y))
    im.save(out)


def cmd_run(a):
    paths = jar_list(a.list)
    if a.shard:
        k, n = map(int, a.shard.split('/'))
        paths = paths[k::n]
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    flash = Path(a.flash) if a.flash else OUT / f'flash-{a.board}.bin'
    if not a.no_build or not flash.exists():
        if subprocess.run([PY, 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                           '--no-samples', '--out', flash], cwd=ROOT).returncode != 0:
            sys.exit('java_corpus: the flash failed')
    res_path = out / 'results.csv'
    done = set()
    if res_path.exists():
        with res_path.open(newline='') as f:
            done = {r['path'] for r in csv.DictReader(f)}
    fields = ['sha256', 'path', 'name', 'board', 'category', 'detail', 'seconds']
    new = not res_path.exists()
    resf = res_path.open('a', newline='')
    w = csv.DictWriter(resf, fields)
    if new:
        w.writeheader()
    todo = [p for p in paths if p not in done]
    name = a.name or f'jc-{a.board}'
    on_data = a.board in NO_CARD
    batch_no = 0
    while todo:
        batch, todo = todo[:a.batch], todo[a.batch:]
        batch_no += 1
        card = out / f'card-{name}'
        shutil.rmtree(card, ignore_errors=True)
        (card / 'j').mkdir(parents=True)
        tags = {}
        for p in batch:
            sha = hashlib.sha256(Path(p).read_bytes()).hexdigest()
            tags[p] = sha[:12]
            shutil.copyfile(p, card / 'j' / f'{sha[:12]}.jar')
            jad = Path(p).with_suffix('.jad')
            if jad.exists():
                shutil.copyfile(jad, card / 'j' / f'{sha[:12]}.jad')
        run_flash, root = flash, '/card'
        if on_data:
            # No card slot: the batch goes onto /data, in a flash of its own.
            run_flash, root = out / f'flash-{name}.bin', '/data'
            if subprocess.run([PY, 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                               '--no-samples', '--data-dir', card, '--out', run_flash],
                              cwd=ROOT, capture_output=True).returncode != 0:
                sys.exit('java_corpus: the flash with the batch on /data failed')
        ph = Phone(name, a.board, run_flash, None if on_data else card)
        shots_dir = out / 'shots'
        shots_dir.mkdir(exist_ok=True)
        rows = []
        ph.start()
        restart = []
        for i, p in enumerate(batch):
            t = time.monotonic()
            cat, detail, taken = run_jar(ph, f'{root}/j/{tags[p]}.jar', shots_dir, tags[p])
            secs = round(time.monotonic() - t)
            jname = Path(p).stem
            print(f'{name}: {jname[:40]:40} {cat:15} {detail[:100]}', flush=True)
            w.writerow({'sha256': tags[p], 'path': p, 'name': jname, 'board': a.board,
                        'category': cat, 'detail': detail, 'seconds': secs})
            resf.flush()
            rows.append((jname, cat, taken))
            if cat in ('stuck', 'phone crash'):
                restart = batch[i + 1:]
                break
        ph.stop()
        sheet(rows, out / f'sheet-{name}-{batch_no:03}.png')
        todo = restart + todo
    resf.close()


def cmd_reclassify(a):
    """Classifies the runs of results.csv again from their saved logs and screenshots."""
    for f in a.results:
        path = Path(f)
        shots_dir = path.parent / 'shots'
        with path.open(newline='') as fh:
            rows = list(csv.DictReader(fh))
            fields = list(rows[0].keys()) if rows else []
        for r in rows:
            if excluded(r['path'], r['name']):
                continue
            log = shots_dir / f'{r["sha256"]}.log'
            if not log.exists() or r['category'] in ('stuck', 'phone crash'):
                continue
            lines = log.read_text(errors='replace').splitlines()
            shots = [shots_dir / f'{r["sha256"]}-{s}.png' for s in ('03', '04', '10', '20')]
            r['category'], r['detail'] = classify(lines, [s if s.exists() else None for s in shots],
                                                  True, any(CRASH.search(ln) for ln in lines))
        with path.open('w', newline='') as fh:
            w = csv.DictWriter(fh, fields)
            w.writeheader()
            w.writerows(rows)


def cmd_summary(a):
    rows = []
    for f in a.results:
        with open(f, newline='') as fh:
            rows.extend(r for r in csv.DictReader(fh) if not excluded(r['path'], r['name']))
    cnt = Counter(r['category'] for r in rows)
    print(f'{len(rows)} runs')
    for c in CATEGORIES:
        if cnt[c]:
            print(f'{cnt[c]:5} {c}')
    if a.details:
        det = Counter()
        for r in rows:
            if r['category'] not in ('draws+responds', 'draws+animates'):
                m = THROWN.search(r['detail'] or '')
                det[(r['category'], (m.group(0)[:90] if m else r['detail'][:60]))] += 1
        for (c, d), n in det.most_common(a.details):
            print(f'{n:5} {c:14} {d}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    q = sub.add_parser('index')
    q.add_argument('roots', nargs='+')
    q.add_argument('--out', default=str(OUT / 'index.csv'))
    q.add_argument('--api', nargs='*', default=[])
    q.add_argument('-j', '--jobs', type=int, default=os.cpu_count())
    q = sub.add_parser('sample')
    q.add_argument('index')
    q.add_argument('--per', type=int, default=20)
    q.add_argument('--seed', type=int, default=89)
    q.add_argument('--out', default=str(OUT / 'sample.txt'))
    q = sub.add_parser('missing')
    q.add_argument('index')
    q.add_argument('--top', type=int, default=60)
    q = sub.add_parser('run')
    q.add_argument('list')
    q.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    q.add_argument('--name')
    q.add_argument('--out', default=str(OUT / 'run'))
    q.add_argument('--batch', type=int, default=20)
    q.add_argument('--shard', help='K/N: every Nth jar from the Kth')
    q.add_argument('--no-build', action='store_true', help='reuse the flash image instead of packing build/B-debug')
    q.add_argument('--flash', help='the flash image (default tmp/java-corpus/flash-BOARD.bin)')
    q = sub.add_parser('reclassify')
    q.add_argument('results', nargs='+')
    q = sub.add_parser('summary')
    q.add_argument('results', nargs='+')
    q.add_argument('--details', type=int, default=0)
    a = p.parse_args()
    {'index': cmd_index, 'sample': cmd_sample, 'missing': cmd_missing, 'run': cmd_run,
     'summary': cmd_summary, 'reclassify': cmd_reclassify}[a.cmd](a)


if __name__ == '__main__':
    main()
