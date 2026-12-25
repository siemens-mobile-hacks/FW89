#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixed addresses for what packages link to (doc/apps-store.md, "Fixed slots").

sdk/slots.txt gives every function the core exports a slot: a place that stays the same in every
image, so an installed package keeps working after a firmware update without being linked again.
A function that fits its slot lives in it and is called directly; for any other the slot holds a
jump to it.

  slots.py link --out DIR --ldscript FILE --names FILE... -- CC ARGS...
      runs the image's link command with every export in its slot (the linker script includes
      DIR/slots-flash.ld and DIR/slots-sdram.ld), checks the ELF and writes DIR/slots.json
  slots.py assign [--relayout] SLOTS.JSON...
      gives new exports a slot after the existing ones, sized for the largest of these builds.
      --relayout lays everything out anew: every installed package is linked again then
  slots.py check
      sdk/slots.txt is sound, unchanged by hand and has every export
  slots.py report SLOTS.JSON
      how a build filled its slots

An export without a slot gets a provisional one after the last, with a warning: the image works,
but the address isn't kept until "assign" records it.
"""
import argparse
import fnmatch
import json
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf32  # noqa: E402
import layout  # noqa: E402

SLOTS = ROOT / 'sdk/slots.txt'
# What packages get in place of some exports (sdk/src/program.c, sdk/src/threads.c).
STANDINS = ('module_thread_create', 'module_thread_exit', 'program_calloc', 'program_free',
            'program_malloc', 'program_realloc', 'program_strdup', 'program_strndup')
AREAS = ('flash', 'sdram')
BODY_MAX = 512   # larger functions get a jump
BODY_ALIGN = 32  # a cache line
JUMP_SIZE = 8    # an ARM slot's "ldr pc, [pc, #-4]; .word FUNCTION"
THUMB_JUMP = 12  # "bx pc; nop" before it
PREFIX = 'fw89_slot_'

HEADER = '''\
# SPDX-License-Identifier: MIT
#
# The fixed places of the functions packages link to (tools/sdk/slots.py, doc/apps-store.md
# "Fixed slots"): name, area, offset in the area, size, instruction set. Written by "slots.py
# assign" only. A line changes only when its function outgrew it, and stays when it is gone.
'''


class Error(Exception):
    pass


def up(n, align):
    return (n + align - 1) // align * align


# --- sdk/slots.txt -------------------------------------------------------------------------------

def checksum(slots):
    return zlib.crc32('\n'.join(line_of(n, s) for n, s in slots.items()).encode())


def line_of(name, s):
    return f'{name} {s["area"]} {s["offset"]:#x} {s["size"]} {s["mode"]}'


def render(slots):
    return f'{HEADER}# checksum {checksum(slots):08x}\n' + \
        ''.join(line_of(n, s) + '\n' for n, s in slots.items())


def parse(text):
    """{name: {area, offset, size, mode}}, in the file's order."""
    slots, want = {}, None
    for number, line in enumerate(text.splitlines(), 1):
        if m := re.fullmatch(r'# checksum ([0-9a-f]{8})', line):
            want = int(m.group(1), 16)
        if not line.strip() or line.startswith('#'):
            continue
        f = line.split()
        if len(f) != 5 or f[1] not in AREAS or f[4] not in ('arm', 'thumb') or f[0] in slots:
            raise Error(f'slots.txt:{number}: bad line "{line}"')
        slots[f[0]] = {'area': f[1], 'offset': int(f[2], 0), 'size': int(f[3]), 'mode': f[4]}
    for area in AREAS:
        end = 0
        for name, s in sorted(((n, s) for n, s in slots.items() if s['area'] == area),
                              key=lambda x: x[1]['offset']):
            least = JUMP_SIZE if s['mode'] == 'arm' else THUMB_JUMP
            if s['offset'] < end or s['offset'] % 4 or s['size'] % 4 or s['size'] < least:
                raise Error(f'slots.txt: {name} overlaps the slot before it or is misplaced')
            end = s['offset'] + s['size']
    if slots and want != checksum(slots):
        raise Error('slots.txt was changed by hand: packages on phones depend on it. Use '
                    '"tools/sdk/slots.py assign"')
    return slots


def load(path=SLOTS):
    return parse(path.read_text()) if path.exists() else {}


def outgrown(slots, needs):
    """The names whose function had its slot to itself and no longer fits in one of the builds."""
    return [n for n, found in needs.items() if n in slots and slots[n]['size'] > THUMB_JUMP and
            all(p['area'] == slots[n]['area'] and p['size'] <= BODY_MAX for p in found) and
            len({p['mode'] for p in found}) == 1 and not all(fits(slots[n], p) for p in found)]


def add(slots, needs):
    """SLOTS with a slot after the last for each name of NEEDS ({name: [placement, one per
    build]}) that has none. Function bodies first, then the jumps."""
    slots = dict(slots)
    end = {a: max((s['offset'] + s['size'] for s in slots.values() if s['area'] == a), default=0)
           for a in AREAS}
    new = []
    for name, found in needs.items():
        if name in slots:
            continue
        areas, modes = {p['area'] for p in found}, {p['mode'] for p in found}
        size = max(p['size'] for p in found)
        if len(areas) == 1 and areas <= set(AREAS) and len(modes) == 1 and size <= BODY_MAX:
            new.append((0, name, areas.pop(), up(max(size + size // 2, size + 32), BODY_ALIGN),
                        modes.pop()))
        else:
            # A jump lies beside a function that runs from SDRAM: no fetch from flash on the way.
            near = 'sdram' if all(p.get('near') == 'sdram' for p in found) else 'flash'
            new.append((1, name, near, JUMP_SIZE, 'arm'))
    for jump, name, area, size, mode in sorted(new):
        offset = up(end[area], 8 if jump else BODY_ALIGN)
        slots[name] = {'area': area, 'offset': offset, 'size': size, 'mode': mode}
        end[area] = offset + size
    return slots


# --- The libraries of the link -------------------------------------------------------------------

class Archive:
    """A static library: its symbol index and members, read on demand."""

    def __init__(self, path):
        self.path = path
        self.data = data = Path(path).read_bytes()
        if data[:8] != b'!<arch>\n':
            raise Error(f'{path}: not a plain archive')
        self.index, self.long = {}, b''
        at = 8
        while at + 60 <= len(data):
            name, size = data[at:at + 16].rstrip(), int(data[at + 48:at + 58])
            body = data[at + 60:at + 60 + size]
            if name == b'/':
                count = struct.unpack_from('>I', body)[0]
                offsets = struct.unpack_from(f'>{count}I', body, 4)
                names = body[4 + 4 * count:].split(b'\0')
                for n, o in zip(names, offsets):
                    self.index.setdefault(n.decode(), []).append(o)
            elif name == b'//':
                self.long = body
            else:
                break
            at += 60 + up(size, 2)

    def member(self, at):
        """(name, contents) of the member whose header is at AT."""
        name, size = self.data[at:at + 16].rstrip(), int(self.data[at + 48:at + 58])
        if name[:1] == b'/':
            start = int(name[1:])
            name = self.long[start:self.long.index(b'\n', start)]
        return name.rstrip(b'/').decode(), self.data[at + 60:at + 60 + size]


def section_text(script, name):
    """The body of output section NAME in a preprocessed linker script."""
    m = re.search(r'^\s*' + re.escape(name) + r'\s*[^{;]*\{', script, re.M)
    if not m:
        raise Error(f'the linker script has no {name}')
    depth, i = 1, m.end()
    while depth:
        depth += {'{': 1, '}': -1}.get(script[i], 0)
        i += 1
    return script[m.end():i - 1]


def code_patterns(text):
    return [m.group(1) for m in re.finditer(r'([^\s()]+)\(\.text[^)]*\)', text)
            if m.group(1) != '*']


class Libraries:
    """Where the link command's inputs define a function, and where the linker script puts it."""

    def __init__(self, command, script):
        self.archives, self.objects = [], {}
        # "--wrap=NAME" gives every caller of NAME, packages too, __wrap_NAME.
        self.wrapped = {n for a in command for n in re.findall(r'--wrap[=,]([^,]+)', a)}
        for arg in dict.fromkeys(a for a in command if not a.startswith('-')):
            if arg.endswith('.a'):
                self.archives.append(Archive(arg))
            elif arg.endswith(('.o', '.obj')):
                for name in elf32.Elf(Path(arg).read_bytes()).globals():
                    self.objects.setdefault(name, arg)
        text = section_text(script, '.text')
        include = text.find('INCLUDE slots-flash.ld')
        if include < 0:
            raise Error('the linker script does not include slots-flash.ld in .text')
        self.boot = code_patterns(text[:include])
        self.sdram = code_patterns(section_text(script, '.sdram_text'))
        self.elfs = {}

    def find(self, name):
        """{area, mode, size, file, section}; area "boot" or "other" for a function that can't
        lie in a slot, "symbol" what the image links for NAME."""
        symbol = f'__wrap_{name}' if name in self.wrapped else name
        return self.locate(symbol) | {'symbol': symbol}

    def locate(self, name):
        found = [(a, at) for a in self.archives for at in a.index.get(name, ())]
        if name in self.objects or len(found) != 1:
            if not found and name not in self.objects:
                raise Error(f'{name}: no library of the image defines it')
            return {'area': 'other', 'mode': 'arm', 'size': 0, 'why': 'defined more than once'
                    if found else 'in an object file'}
        archive, at = found[0]
        if (archive.path, at) not in self.elfs:
            member, data = archive.member(at)
            self.elfs[archive.path, at] = member, elf32.Elf(data)
        member, elf = self.elfs[archive.path, at]
        sym = elf.globals()[name]
        sec = elf.sections[sym.shndx] if sym.shndx < len(elf.sections) else None
        mode = 'thumb' if sym.value & 1 else 'arm'
        out = {'area': 'flash', 'mode': mode, 'size': sec.size if sec else 0,
               'file': f'*{Path(archive.path).name}:{member}', 'section': sec.name if sec else ''}
        path = f'{archive.path}:{member}'

        def listed(patterns):
            return any(fnmatch.fnmatchcase(path, p) for p in patterns)
        twins = [s for s in elf.sections if sec and s.name == sec.name]
        if not sec or not (sec.name == '.text' or sec.name.startswith('.text.')):
            out |= {'area': 'other', 'why': f'in {out["section"] or "no section"}'}
        elif listed(self.boot):
            out |= {'area': 'boot', 'why': 'needed at the image\'s start'}
        elif sym.value & ~1 or len(twins) > 1 or sec.align > BODY_ALIGN:
            out |= {'area': 'other', 'why': 'not at the start of a section of its own'}
        elif listed(self.sdram):
            out['area'] = 'sdram'
        if out['area'] == 'other' and sec and listed(self.sdram):
            out['near'] = 'sdram'
        return out


# --- The link ------------------------------------------------------------------------------------

def fits(slot, p):
    return p['area'] == slot['area'] and p['mode'] == slot['mode'] and \
        p['size'] <= slot['size']


def scripts(slots, placed):
    """(slots-flash.ld, slots-sdram.ld, extern.ld, stubs.S) for SLOTS filled with PLACED. The slot
    of a function that is gone answers -ENOSYS."""
    ld = {a: [f'_fw89_slots_{a} = .;'] for a in AREAS}
    asm = ['\t.syntax unified', '\t.arch armv5te']
    claimed = set()
    for name, s in sorted(slots.items(), key=lambda x: x[1]['offset']):
        out, p = ld[s['area']], placed.get(name)
        out.append(f'. = _fw89_slots_{s["area"]} + {s["offset"]:#x};')
        if p and fits(s, p) and (p['file'], p['section']) not in claimed:
            claimed.add((p['file'], p['section']))
            p['slot'] = 'body'
            out += [f'KEEP({p["file"]}({p["section"]}))', f'{PREFIX}{name} = {p["symbol"]};']
            continue
        if p:
            p['slot'] = 'jump'
        out.append(f'KEEP(*(.fw89.slot.{name}))')
        asm += [f'\t.section .fw89.slot.{name}, "ax", %progbits', '\t.balign 4',
                f'\t.global {PREFIX}{name}', f'\t.type {PREFIX}{name}, %function']
        if s['mode'] == 'thumb':
            asm += ['\t.thumb', '\t.thumb_func', f'{PREFIX}{name}:']
            if p:
                asm += ['\tbx pc', '\tnop']
        else:
            asm += ['\t.arm', f'{PREFIX}{name}:']
        if p:
            asm += ['\t.arm', '\tldr pc, [pc, #-4]', f'\t.word {p["symbol"]}']
        elif s['mode'] == 'thumb':
            asm += ['\tmovs r0, #38', '\trsbs r0, r0, #0', '\tbx lr']
        else:
            asm += ['\tmvn r0, #37', '\tbx lr']
    for a in AREAS:
        end = max((s['offset'] + s['size'] for s in slots.values() if s['area'] == a), default=0)
        ld[a].append(f'. = _fw89_slots_{a} + {end:#x};')
    extern = 'EXTERN(' + '\n'.join(sorted(p['symbol'] for p in placed.values())) + ')'
    return *('\n'.join(ld[a]) + '\n' for a in AREAS), extern + '\n', '\n'.join(asm) + '\n'


def image_symbols(path, wanted):
    """{name: value} of the global symbols WANTED, Thumb bit included."""
    data = Path(path).read_bytes()
    shoff, = struct.unpack_from('<I', data, 32)
    count, = struct.unpack_from('<H', data, 48)
    heads = [struct.unpack_from('<10I', data, shoff + 40 * i) for i in range(count)]
    tab = next(h for h in heads if h[1] == elf32.SHT_SYMTAB)
    names = heads[tab[6]]
    strtab = data[names[4]:names[4] + names[5]]
    out = {}
    # The local symbols come first; sh_info is the first global.
    for name, value, _, _, _, shndx in struct.iter_unpack(
            '<IIIBBH', data[tab[4] + 16 * tab[7]:tab[4] + tab[5]]):
        text = strtab[name:strtab.index(b'\0', name)].decode()
        if shndx and text in wanted:
            out[text] = value
    return out


def verify(elf, slots, placed):
    wanted = {f'_fw89_slots_{a}' for a in AREAS} | {p['symbol'] for p in placed.values()} | {PREFIX + n for n in slots}
    syms = image_symbols(elf, wanted)
    wrong = []
    for name, s in slots.items():
        want = syms[f'_fw89_slots_{s["area"]}'] + s['offset'] + (s['mode'] == 'thumb')
        if syms.get(PREFIX + name) != want:
            wrong.append(f'{name}: its slot is at {syms.get(PREFIX + name, 0):#x}, not {want:#x}')
        elif name in placed and placed[name]['slot'] == 'body' and \
                syms.get(placed[name]['symbol']) != want:
            wrong.append(f'{name}: not linked into its slot at {want:#x}')
    if wrong:
        raise Error('\n  '.join(wrong))


def link(a):
    command = a.command[1:] if a.command[:1] == ['--'] else a.command
    out = a.out
    out.mkdir(parents=True, exist_ok=True)
    names = list(STANDINS)
    for path in a.names:
        lines = path.read_text().splitlines()
        names += [n for n in lines if n and ' ' not in n]
    libs = Libraries(command, a.ldscript.read_text())
    placed = {n: libs.find(n) for n in dict.fromkeys(names)}
    slots = load(a.slots)
    missing = [n for n in placed if n not in slots]
    if missing:
        print(f'slots: {len(missing)} new exports ({", ".join(missing[:4])}'
              f'{", ..." if len(missing) > 4 else ""}) get their slots when the branch is merged',
              file=sys.stderr)
        slots = add(slots, {n: [placed[n]] for n in missing})
    flash, sdram, extern, asm = scripts(slots, placed)
    lds = {'slots-flash.ld': flash, 'slots-sdram.ld': sdram}
    for name, text in (*lds.items(), ('slots-extern.ld', extern), ('slots.S', asm)):
        (out / name).write_text(text)
    subprocess.run([a.cc, '-c', '-mcpu=arm926ej-s', out / 'slots.S', '-o', out / 'slots.o'],
                   check=True)
    # Before the libraries, so that the first search of each finds the exports.
    first = next(i for i, arg in enumerate(command)
                 if not arg.startswith('-') and arg.endswith(('.o', '.obj', '.a')))
    if a.layout:
        status = layout.link(command, out, lds, a.cc, a.layout, a.block)
    else:
        status = subprocess.run([*command[:first], f'-L{out}', out / 'slots-extern.ld',
                                 out / 'slots.o', *command[first:]]).returncode
    if status:
        return status
    elf = Path(command[command.index('-o') + 1])
    try:
        verify(elf, slots, placed)
    except Error:
        elf.unlink()
        raise
    (out / 'slots.json').write_text(json.dumps(placed, indent=1) + '\n')
    return 0


# --- Commands ------------------------------------------------------------------------------------

def exported():
    import gen_api_table as api
    _, names, fw = api.render_exports(api.INCLUDE, api.LIBC, api.FIRMWARE)
    return [*STANDINS, *names, *fw]


def assign(a):
    old = {} if a.relayout else load(a.slots)
    builds = [json.loads(p.read_text()) for p in a.builds]
    needs = {}
    for b in builds:
        for name, p in b.items():
            needs.setdefault(name, []).append(p)
    gone = outgrown(old, needs)
    slots = add({n: s for n, s in old.items() if n not in gone}, needs)
    a.slots.write_text(render(slots))
    sizes = [max((s['offset'] + s['size'] for s in slots.values() if s['area'] == area), default=0)
             for area in AREAS]
    print(f'{a.slots}: {len(slots)} slots, {len(slots) - len(old)} new, '
          f'{len(gone)} moved to larger ones{": " if gone else ""}{", ".join(gone)}; '
          f'{sizes[0]} bytes of flash, {sizes[1]} of SDRAM')
    return 0


def check(a):
    slots = load(a.slots)
    missing = [n for n in exported() if n not in slots]
    if missing:
        print(f'{len(missing)} exports get their slots at the next scripts/save-layout.sh: '
              f'{", ".join(missing[:8])}')
    return 0


def report(a):
    placed = json.loads(a.build.read_text())
    slots = load(a.slots)
    bodies = sum(p['slot'] == 'body' for p in placed.values())
    print(f'{len(placed)} exports: {bodies} in their slots, {len(placed) - bodies} through a jump')
    for name, p in sorted(placed.items()):
        s = slots.get(name)
        if p['slot'] == 'jump' and s and s['size'] > THUMB_JUMP:
            print(f'  {name}: {p.get("why") or "outgrown"} ({p["size"]} bytes {p["mode"]} '
                  f'{p["area"]}, slot {s["size"]} {s["mode"]} {s["area"]})')
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--slots', type=Path, default=SLOTS)
    sub = p.add_subparsers(dest='cmd', required=True)
    sp = sub.add_parser('link')
    sp.add_argument('--out', type=Path, required=True)
    sp.add_argument('--ldscript', type=Path, required=True)
    sp.add_argument('--names', type=Path, nargs='+', required=True)
    sp.add_argument('--layout', type=Path, help='every section at the place this file has for it '
                    '(tools/sdk/layout.py); new ones get theirs')
    sp.add_argument('--block', type=lambda x: int(x, 0), default=0x20000, help='the erase block')
    sp.add_argument('--cc', default='arm-none-eabi-gcc')
    sp.add_argument('command', nargs=argparse.REMAINDER)
    sp.set_defaults(run=link)
    sp = sub.add_parser('assign')
    sp.add_argument('--relayout', action='store_true')
    sp.add_argument('builds', type=Path, nargs='+')
    sp.set_defaults(run=assign)
    sub.add_parser('check').set_defaults(run=check)
    sp = sub.add_parser('report')
    sp.add_argument('build', type=Path)
    sp.set_defaults(run=report)
    a = p.parse_args()
    try:
        return a.run(a)
    except (Error, layout.Error) as exc:
        print(f'slots: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
