# SPDX-License-Identifier: MIT
"""Links an image with every function, constant, string and variable at a place of its own that the
next image keeps, so that an update rewrites only the erase blocks with changes (doc/image-layout.md).
tools/sdk/slots.py calls link().

  layout.py save BUILD...   record the places of these build folders in sdk/layout/ (on main only)
  layout.py close MODULE    close the gaps that code removed from a large package left in its files
                            in sdk/layout/, after a build of every image without that code
  layout.py order           write how often each source changed to sdk/layout-order.txt
  layout.py diff OLD NEW [--block N]   the erase blocks an update from image OLD to NEW writes
"""
import argparse
import bisect
import hashlib
import collections
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAYOUTS = ROOT / 'sdk/layout'
ORDER = ROOT / 'sdk/layout-order.txt'
ORDER_DAYS = 60
SUBMODULES = ('third_party/sieffs', 'third_party/siegsm')
# Files the build makes, by what they are made of.
GENERATED = {'ui_strings.c': 'assets/strings/',
             'exports.c': 'sdk/exports', 'ui_images.c': 'tools/ui/gen_images.py'}
MODULE_AREAS = ('.text', '.rodata', '.data', '.bss')
AREAS = ('.boot', '.text', '.sdram_text', '.data', '.bss')
FIRST = {'.boot': '.text'}  # an area that isn't an output section of its own, and that section
KIND = re.compile(r'\.(text|rodata|data|bss)(\.|$)')
SHT_SYMTAB, SHT_REL, SHF_ALLOC, SHF_POOL = 2, 9, 2, 0x30  # SHF_MERGE | SHF_STRINGS
PC24, THM_CALL, CALL, JUMP24 = 1, 10, 28, 29
REACH = {THM_CALL: 0x3FFF00, PC24: 0x1FFFF00, CALL: 0x1FFFF00, JUMP24: 0x1FFFF00}
FAR_SIZE = {'.text': 0x3000, '.sdram_text': 0x1000}
FAR_AT = 0x200000  # in the middle of the largest .text a Thumb call crosses from both ends
PAGE = 0x1000
DETOURS = 2 * PAGE  # the linker's own, 8 bytes each, at the end of .text
CACHE_WAY = 0x2000  # 8 KiB, the larger of the ARM926's 4-way caches: 32 KiB
SLOTS = {'.text': '_fw89_slots_flash', '.sdram_text': '_fw89_slots_sdram'}
# Room for new slots, and for the SDRAM areas with others behind them: when one is full, what is there
# gives way once, all variables for example, and with them nearly every erase block.
SLOTS_SPARE = {'.text': 0x8000, '.sdram_text': 0x1000}
GROWTH = {'.sdram_text': 0x8000, '.data': 0x2000}

HEADER = '''\
# SPDX-License-Identifier: MIT
#
# Where this image has its functions, constants and variables (tools/sdk/layout.py,
# doc/image-layout.md): area, library, object, section, offset in the area, room. Written by
# "layout.py save" when a branch is merged into main.
'''


ORDER_HEADER = '''\
# SPDX-License-Identifier: MIT
#
# On how many of the last days each source changed (tools/sdk/layout.py order): an image that has no
# layout yet gets what changes often together (doc/image-layout.md).
'''


class Error(Exception):
    pass


def up(n, align):
    return (n + align - 1) // align * align


def room(n):
    """The bytes a section of N bytes gets: it may grow a little where it is."""
    return up(n + n // 64 if n > 4096 else n + max(n // 24, 4), 4)


# --- The link's inputs ---------------------------------------------------------------------------

class Object:
    """An ELF file of the link: of its own or in an archive."""

    def __init__(self, lib, member, data):
        self.lib, self.member, self.data, self.map = lib, member, bytearray(data), None
        self.names, self.heads, self.pools = [], [], set()
        if data[:4] != b'\x7fELF':
            return
        self.data += b'\0' * (-len(data) % 4)
        self.shoff, = struct.unpack_from('<I', data, 32)
        count, self.strndx = struct.unpack_from('<HH', data, 48)
        self.heads = [list(struct.unpack_from('<10I', data, self.shoff + 40 * i))
                      for i in range(count)]
        strings = self.body(self.strndx)
        self.names = [text(strings, h[0]) for h in self.heads]

    def body(self, i):
        return bytes(self.data[self.heads[i][4]:self.heads[i][4] + self.heads[i][5]])

    def store(self, i, body=None):
        """Writes section header I back; a new BODY goes to the end of the file."""
        if body is not None:
            self.data += b'\0' * (-len(self.data) % 4)
            self.heads[i][4:6] = len(self.data), len(body)
            self.data += body
        struct.pack_into('<10I', self.data, self.shoff + 40 * i, *self.heads[i])

    def rename(self, unique):
        """Gives every section a name of its own and takes its strings out of the linker's pool,
        where a new string would move the others."""
        strings, seen = bytearray(self.body(self.strndx)) if self.heads else b'', {}
        for i, h in enumerate(self.heads):
            name = self.names[i]
            if not h[2] & SHF_ALLOC or not KIND.match(name) or not h[5]:
                continue
            if (name in ('.rodata.str1.1', '.rodata.str1.4') and h[2] & SHF_POOL == SHF_POOL
                    and h[9] == 1 and h[8] in (1, 4)):
                self.pools.add(i)
            if h[2] & SHF_POOL:
                h[2], h[9] = h[2] & ~SHF_POOL, 0
            seen[name] = seen.get(name, 0) + 1
            # ".text" alone wouldn't match the linker script's ".text.*".
            new = f'{name}{"" if name.count(".") > 1 else "."}~{len(unique)}'
            unique[new] = (self.lib, self.member, name, seen[name])
            h[0], self.names[i] = len(strings), new
            strings += new.encode() + b'\0'
            self.store(i)
        if seen:
            self.store(self.strndx, strings)


def text(strings, at):
    return strings[at:strings.index(b'\0', at)].decode()


class Input:
    """An object file or an archive of the link command."""

    def __init__(self, path, name):
        data = path.read_bytes()
        self.path, self.objects, self.archive = path, [], data[:8] == b'!<arch>\n'
        if not self.archive:
            self.objects.append(Object('-', name, data))
            return
        self.index, self.long, self.heads, at = None, b'', [], 8
        while at + 60 <= len(data):
            head, size = data[at:at + 60], int(data[at + 48:at + 58])
            body, name = data[at + 60:at + 60 + size], head[:16].rstrip()
            if name == b'/':
                self.index = body
            elif name == b'//':
                self.long = body
            else:
                if name[:1] == b'/':
                    start = int(name[1:])
                    name = self.long[start:self.long.index(b'\n', start)]
                self.heads.append((at, head))
                self.objects.append(Object(path.name, name.rstrip(b'/').decode(), body))
            at += 60 + up(size, 2)

    def write(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        if not self.archive:
            path.write_bytes(self.objects[0].data)
            return

        def entry(head, body):
            return head[:48] + str(len(body)).encode().ljust(10) + b'`\n' + body + \
                b'\n' * (len(body) % 2)

        def special(name):
            return name.ljust(16) + b'0           0     0     0       '
        members = [entry(h, bytes(o.data)) for (_, h), o in zip(self.heads, self.objects)]
        long = entry(special(b'//'), self.long) if self.long else b''
        count = struct.unpack_from('>I', self.index)[0] if self.index else 0
        at, moved = 8 + (60 + up(len(self.index), 2) if self.index else 0) + len(long), {}
        for (old, _), m in zip(self.heads, members):
            moved[old] = at
            at += len(m)
        offsets = [moved[o] for o in struct.unpack_from(f'>{count}I', self.index or b'', 4)]
        index = entry(special(b'/'), struct.pack(f'>I{count}I', count, *offsets) +
                      self.index[4 + 4 * count:]) if self.index else b''
        path.write_bytes(b''.join((b'!<arch>\n', index, long, *members)))


# --- What an image has ---------------------------------------------------------------------------

def read_map(path):
    """({unique section: (output section, address, size)}, {output section: (address, size)})."""
    ours = re.compile(r' (\S+~\d+)(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) .*)?$')
    rest = re.compile(r'\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)')
    out = re.compile(r'(\.\w+)(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+))?')
    sections, areas, area, open_ = {}, {}, None, None
    with open(path) as f:
        for line in f:
            if line.startswith('Linker script and memory map'):
                break
        for line in f:
            if open_ and (m := rest.match(line)):
                sections[open_] = (area, int(m[1], 16), int(m[2], 16))
                open_ = None
                continue
            open_ = None
            if m := ours.match(line):
                if m[2]:
                    sections[m[1]] = (area, int(m[2], 16), int(m[3], 16))
                else:
                    open_ = m[1]
            elif line[:1] == '.' and (m := out.match(line)):
                area = m[1]
                if m[2]:
                    areas[area] = (int(m[2], 16), int(m[3], 16))
    return sections, areas


def global_symbols(path):
    elf = Object('', '', path.read_bytes())
    tab = next(i for i, h in enumerate(elf.heads) if h[1] == SHT_SYMTAB)
    strings, first = elf.body(elf.heads[tab][6]), 16 * elf.heads[tab][7]
    return {text(strings, name): value for name, value, _, _, _, section
            in struct.iter_unpack('<IIIBBH', elf.body(tab)[first:]) if section}


# --- sdk/layout/<image>.txt ----------------------------------------------------------------------

# GCC numbers static variables and split functions; the numbers change with the file.
NUMBER = re.compile(r'\.\d+(?=\.|$)')
SPLIT = re.compile(r'\.(isra|part|constprop|cold)\b')
# NuttX names the objects of its applications after their whole path.
FOLDER = re.compile(r'(\.\w+)\..*\.(apps\..*?)(_\d+)?\.o$')


def keys(sections, unique):
    """{unique section: its name in the layout file}."""
    out, seen = {}, collections.Counter()
    for s in sorted(sections, key=lambda s: int(s.rsplit('~', 1)[1])):
        lib, member, name, _ = unique[s]
        member = FOLDER.sub(r'\1.\2.o', member)
        key = f'{sections[s][0]} {lib} {member} {NUMBER.sub("", name)}'.replace('\t', '_')
        seen[key] += 1
        out[s] = f'{key}#{seen[key]}' if seen[key] > 1 else key
    return out


def origin(key):
    """What KEY still has when its file goes to another library or build system, or the compiler
    splits the function another way."""
    area, _, member, name = key.split(' ', 3)
    return area, member.split('.')[0], SPLIT.sub('', name)


def adopt(old, wanted):
    """OLD with the places of WANTED's new keys that are old ones under another name."""
    gone, new = collections.defaultdict(list), collections.defaultdict(list)
    for k in old:
        if k not in wanted and len(k.split(' ')) == 4:
            gone[origin(k)].append(k)
    for k in wanted:
        if k not in old:
            new[origin(k)].append(k)
    out = dict(old)
    for what, names in new.items():
        if len(names) == 1 == len(gone[what]):
            out[names[0]] = out.pop(gone[what][0])
    return out


def parse(content):
    """{key: (offset, room)}."""
    out = {}
    for number, line in enumerate(content.splitlines(), 1):
        if line and line[0] != '#':
            try:
                key, offset, size = line.rsplit(' ', 2)
                out[key] = (int(offset, 16), int(size))
            except ValueError:
                raise Error(f'layout line {number}: "{line}"') from None
    return out


def render(places):
    return HEADER + ''.join(f'{k} {o:#x} {n}\n' for k, (o, n) in sorted(places.items()))


# --- Places --------------------------------------------------------------------------------------

def pack_strings(body, prefix, old, limit, align=1):
    """Retain the offsets of surviving NUL-terminated literals within a shared pool.
    If holes prevent a fit, keep GCC's compact representation instead of moving the pool."""
    if not body.endswith(b'\0'):
        return None
    entries, original = {}, {}
    pos = 0
    while pos < len(body):
        end = body.index(0, pos)
        value = body[pos:end]
        if any(body[end + 1:up(end + 1, align)]):
            return None
        key = prefix + hashlib.blake2s(value, digest_size=16).hexdigest()
        if key in entries:
            return None
        entries[key] = value + b'\0'
        original[pos] = key
        pos = up(end + 1, align)
    compact = {key: (pos, len(entries[key])) for pos, key in original.items()}
    kept = {key: old[key] for key in entries if key in old}
    if len(entries) < 2 and not kept:
        return None
    plan, gaps, at = dict(kept), [], 0
    for key, (offset, size) in sorted(kept.items(), key=lambda t: t[1]):
        if offset % align or offset < at or offset + size > limit or size != len(entries[key]):
            raise Error(f'invalid saved literal offset: {key}')
        if at < offset:
            gaps.append([at, offset])
        at = up(offset + size, align)
    gaps.append([at, limit])
    for key, value in entries.items():
        if key in kept:
            continue
        hole = next((h for h in gaps if h[1] - h[0] >= len(value)), None)
        if hole is None:
            plan = compact
            break
        plan[key] = (hole[0], len(value))
        hole[0] += up(len(value), align)
    if plan == compact:
        return body, {pos: pos for pos in original}, plan
    out = bytearray(max(map(sum, plan.values())))
    for key, (offset, size) in plan.items():
        out[offset:offset + size] = entries[key]
    return out, {pos: plan[key][0] for pos, key in original.items()}, plan


def references(objects, sections, named, old):
    """Count callers and pin literals only in byte pools reached solely by ABS32 section
    relocations. A named symbol, interior pointer or other relocation leaves GCC in charge."""
    calls, external, literals = collections.Counter(), collections.Counter(), {}
    for o in objects:
        tab = next((i for i, h in enumerate(o.heads) if h[1] == SHT_SYMTAB), None)
        if tab is None:
            continue
        symbols = list(struct.iter_unpack('<IIIBBH', o.body(tab)))
        strings = o.body(o.heads[tab][6])
        pools = {i: [] for i in o.pools if o.names[i] in named}
        for name, value, size, info, _, i in symbols:
            if i not in pools:
                continue
            # ARM's local $d mapping symbol just identifies data at the section start.
            if not (info or size or value) and text(strings, name) == '$d':
                continue
            if info != 3 or value:  # STT_SECTION
                del pools[i]
        for h in o.heads:
            if h[1] not in (SHT_REL, 4):  # SHT_RELA has explicit addends
                continue
            source = o.heads[h[7]]
            pools.pop(h[7], None)
            for at in range(h[4], h[4] + h[5], h[9]):
                offset, info = struct.unpack_from('<II', o.data, at)
                sym, _, _, _, _, index = symbols[info >> 8]
                if (info & 255) in REACH and o.names[h[7]] in sections:
                    if index == 0:
                        external[text(strings, sym)] += 1
                    elif index < len(o.names):
                        calls[o.names[index]] += 1
                if index in pools:
                    if ((info & 255) != 2 or h[1] != SHT_REL or h[6] != tab or
                            symbols[info >> 8][3] != 3 or offset + 4 > source[5]):
                        del pools[index]
                    else:
                        pools[index].append(source[4] + offset)
        for i, refs in pools.items():
            s = o.names[i]
            key = named[s]
            body = o.body(i)
            packed = pack_strings(body, f'pool {key} ', old, old.get(key, (0, len(body)))[1],
                                  o.heads[i][8])
            if not packed or not refs:
                continue
            data, offsets, metadata = packed
            values = {r: struct.unpack_from('<I', o.data, r)[0] for r in refs}
            if not all(n in offsets for n in values.values()):
                continue
            literals.update(metadata)
            if data != body:
                for r, n in values.items():
                    struct.pack_into('<I', o.data, r, offsets[n])
                o.store(i, data)
                sections[s] = (*sections[s][:2], len(data))
    return calls, external, literals


class Area:
    """Places in one output section: what is recorded stays, the rest goes into free room."""

    def __init__(self, name, old, block, taken=(), optimize=False):
        self.optimize, self.dirty = optimize, set()
        self.name, self.block = name, block
        # ARM ld can append veneers after the last executable input, at
        # .fw89.text_end. Keep that tail out of the holes for new sections.
        # Existing places still win, including those in a previously full block.
        self.tail = DETOURS if name == '.text' else 0
        self.end = old.get(f'{name} end', (0, 0))[0]
        self.busy, self.first = list(taken), not self.end

    def clear(self, start, end):
        return all(end <= a or start >= b for a, b in self.busy)

    def keep(self, places):
        self.busy = sorted(self.busy + places)
        self.free, at = [], 0
        for start, end in self.busy:
            if start > at:
                self.free.append([at, start])
            at = max(at, end)
        self.free.append([at, max(self.end - self.tail, at)])

    def mark(self, address, size):
        """Blocks that will already change because a section was removed or placed."""
        if size:
            self.dirty.update(range(address // self.block, (address + size - 1) // self.block + 1))

    def put(self, size, align, base, extra=0, previous=None):
        need = room(size)
        if self.first or self.name != '.text' or not self.optimize:
            return self.first_fit(need + extra, align, base)

        # Grow in place if adjacent space permits. A moved function changes callers too.
        if previous is not None and (base + previous) % align == 0:
            for i, (lo, hi) in enumerate(self.free):
                if lo <= previous and previous + up(size, 4) <= hi:
                    return self.take(i, previous, min(need + extra, (hi - previous) & ~3), base)

        # Prefer a hole entirely on already affected blocks. If none fits, keep additions
        # together at the end before consuming interior holes. Don't grow just for extra room.
        choices = []
        for i, (lo, hi) in enumerate(self.free):
            tail = i == len(self.free) - 1
            if not tail and hi - lo < 64:
                continue
            at = up(base + lo, align) - base
            if at + need > hi:
                continue
            while at + need <= hi:
                first = (base + at) // self.block
                last = (base + at + need - 1) // self.block
                cost = sum(b not in self.dirty for b in range(first, last + 1))
                choices.append((cost, not tail, i, at))
                at = up((first + 1) * self.block, align) - base
        if not choices:
            return self.first_fit(need + extra, align, base)
        _, _, i, at = min(choices)
        return self.take(i, at, need + extra if at + need + extra <= self.free[i][1] else need, base)

    def take(self, i, at, size, base):
        lo, hi = self.free[i]
        self.free[i:i + 1] = ([(lo, at)] if lo < at else []) + [[at + size, hi]]
        self.mark(base + at, size)
        return at, size

    def first_fit(self, need, align, base):
        order = self.free if self.first else [self.free[-1], *self.free[:-1]]
        for hole in order:
            at = up(base + hole[0], align) - base
            if at + need <= hole[1] and (self.first or hole is self.free[-1] or
                                         hole[1] - hole[0] >= 64):
                hole[0] = at + need
                return at, need
        hole = self.free[-1]
        at = up(base + hole[0], align) - base
        if self.first:
            hole[1] = at + need
        else:
            hole[1] = up(base + at + need + self.tail, self.block) - base - self.tail
        hole[0] = at + need
        if self.optimize:
            self.mark(base + at, need)
        return at, need

    def finish(self, base):
        """The area's size, spare room included."""
        used = self.free[-1][0]
        if self.first:
            spare = {'.text': 0x8000, '.boot': 0}.get(self.name, max(used // 25 + 64,
                                                                     GROWTH.get(self.name, 0)))
            return up(base + used + spare, self.block) - base
        if used + self.tail <= self.end:
            return self.end
        return up(base + used + self.tail + GROWTH.get(self.name, 0), self.block) - base


def changes():
    """{source: the days it changed on} from ORDER."""
    if not ORDER.exists():
        return {}
    lines = (line.split(' ', 1) for line in ORDER.read_text().splitlines() if line[:1] != '#')
    return {path: int(days) for days, path in lines}


def often(elf, nm, sections, unique):
    """{section: how many days its source changed on}, by the ELF's debug information."""
    days = changes()
    if not days:
        return {}
    known = collections.defaultdict(list)
    for path in days:
        known[path.rsplit('/', 1)[-1]].append(path)
    folders = {name: max((n for p, n in days.items() if p.startswith(folder)), default=0)
               for name, folder in GENERATED.items()}

    def count(source):
        name = source.rsplit('/', 1)[-1]
        # The build has copies of some sources in folders of its own: the longest common end counts.
        mine = [p for p in known[name] if source.endswith('/' + p)] or \
            [p for p in known[name] if source.endswith('/' + '/'.join(p.split('/')[-3:]))]
        return max((days[p] for p in mine), default=folders.get(name, 0))
    ordered = sorted((v[1], v[2], s) for s, v in sections.items() if v[2])
    first = [o[0] for o in ordered]
    out, objects, counted = {}, collections.defaultdict(collections.Counter), {}
    lines = subprocess.run([nm, '-l', elf], capture_output=True, text=True, errors='replace',
                           check=True).stdout
    for line in lines.splitlines():
        symbol, _, source = line.partition('\t')
        if not source:
            continue
        value, source = int(symbol.split()[0], 16) & ~1, source.rsplit(':', 1)[0]
        i = bisect.bisect_right(first, value) - 1
        if i < 0 or value >= ordered[i][0] + ordered[i][1]:
            continue
        if source not in counted:
            counted[source] = count(source)
        s = ordered[i][2]
        out[s] = max(out.get(s, 0), counted[source])
        objects[unique[s][:2]][counted[source]] += 1
    for s in sections:
        if s not in out and unique[s][:2] in objects:
            out[s] = objects[unique[s][:2]].most_common(1)[0][0]
    return out


def reading_order(sections, unique, days):
    """What changes often last, next to the free room, so that updates and additions share erase
    blocks (sdk/layout-order.txt). Else as linked, but large data first and a function's strings after
    it."""
    code = {unique[s][:3]: sections[s][1] for s in sections if unique[s][2].startswith('.text')}

    def key(s):
        area, address, size = sections[s]
        lib, member, name, _ = unique[s]
        if area not in ('.text', '.sdram_text'):
            return 0, 0, address, 0
        often = days.get(s, 0)
        if name.startswith('.text'):
            return often, 1, address, 0
        if m := re.match(r'\.rodata\.(.+)\.(?:str|cst)\d', name):
            owner = code.get((lib, member, f'.text.{m[1]}'))
            if owner:
                return often, 1, owner, 1
        return often, (0 if size > 8192 else 2), address, 0
    return key


def place(sections, areas, unique, aligns, starts, slots, old, block, days, hot=()):
    """({unique section: address}, {layout key: (offset, room)}, {area: (address, size)})."""
    ours = {s: v for s, v in sections.items() if v[0] in starts and v[1] >= starts[v[0]] and v[2]}
    named, order = keys(ours, unique), reading_order(ours, unique, days)
    old = adopt(old, set(named.values()))
    at, places, bounds = {}, {}, {}
    base = 0
    for area in AREAS:
        if area in FAR_SIZE or area in FIRST:
            base = slots.get(area, starts[area])
        # What follows .sdram_text starts later than in the trial.
        elif area == '.data':
            base = up(sum(bounds['.sdram_text']), PAGE)
        else:
            base = up(up(sum(bounds['.data']), PAGE) + areas.get('.pgtable_dyn', (0, 0))[1], 8)
        mine = sorted((s for s in ours if ours[s][0] == area), key=order)
        size = sum(room(ours[s][2]) for s in mine)
        taken = []
        if area in FAR_SIZE:
            used = starts[area] - base
            slots_room = old.get(f'{area} slots', (0, 0))[1]
            if used > slots_room:
                slots_room = up(used + SLOTS_SPARE[area], PAGE)
            places[f'{area} slots'] = (0, slots_room)
            far = old.get(f'{area} far calls')
            if not far or far[0] < slots_room:
                far = (max(slots_room,
                           up(min(FAR_AT, size // 2), PAGE) if area == '.text' else 0), FAR_SIZE[area])
            far = (far[0], max(far[1], FAR_SIZE[area]))  # what a larger one lies over moves away
            places[f'{area} far calls'] = far
            taken = [(0, slots_room), (far[0], sum(far))]
        a = Area(area, old, {'.text': block, '.boot': 32, '.data': 256}.get(area, PAGE),
                 taken, optimize=area == '.text')
        new, kept = [], []
        for s in mine:
            was = old.get(named[s])
            if was and ours[s][2] <= was[1] and (base + was[0]) % max(aligns[s], 1) == 0 and \
                    a.clear(was[0], sum(was)):
                places[named[s]] = was
                at[s] = base + was[0]
                kept.append((was[0], sum(was)))
            else:
                new.append(s)
        a.keep(kept)
        if a.optimize and not a.first:
            a.mark(areas['.text'][0], 1)  # image header
            for k, (off, n) in old.items():
                if k.startswith('.text ') and k not in places and ' far call ' not in k:
                    a.mark(base + off, n)
            new.sort(key=lambda s: named[s] not in old)
        for s in new:
            n = ours[s][2]
            extra = up(min(256, max(12, n // 12)), 4) if s in hot and a.optimize else 0
            previous = old.get(named[s], (None,))[0]
            places[named[s]] = got = a.put(n, max(aligns[s], 4), base, extra, previous)
            at[s] = base + got[0]
        size = a.finish(base)
        places[f'{area} end'] = (size, 0)
        bounds[area] = (base, size)
    return at, places, bounds


# --- Far calls -----------------------------------------------------------------------------------

def far_calls(objects, sections, at, bounds, places, old, symbols, wrapped):
    """Sends every call that is out of reach through the caller's area's table, whose entries keep
    their places too, and returns the table's assembly. The linker would put its own detours
    between the sections, in an order that changes with every new file."""
    ordered = sorted((v[1], v[2], s) for s, v in sections.items() if s in at)
    first = [o[0] for o in ordered]

    def now(value):
        i = bisect.bisect_right(first, value & ~1) - 1
        if i >= 0 and value & ~1 < ordered[i][0] + ordered[i][1]:
            return at[ordered[i][2]] + value - ordered[i][0]
        return value

    tables = {a: {} for a in FAR_SIZE}  # {layout key: (label, target)}
    for number, o in enumerate(objects):
        tab = next((i for i, h in enumerate(o.heads) if h[1] == SHT_SYMTAB), None)
        if tab is None:
            continue
        strtab = o.heads[tab][6]
        syms, strings = list(struct.iter_unpack('<IIIBBH', o.body(tab))), o.body(strtab)
        added, more, labels, changed = [], bytearray(strings), {}, False
        for h in o.heads:
            if h[1] != SHT_REL or o.names[h[7]] not in sections:
                continue
            source = o.names[h[7]]
            here = at.get(source, sections[source][1])
            area = next((a for a in FAR_SIZE if bounds[a][0] <= here < sum(bounds[a])),
                        '.text' if sections[source][0] in ('.boot', '.text') else None)
            for entry in range(h[4], h[4] + h[5], 8):
                offset, info = struct.unpack_from('<II', o.data, entry)
                kind = info & 255
                if kind not in REACH:
                    continue
                name_at, value, _, bind, _, section = syms[info >> 8]
                name = text(strings, name_at)
                local = bind >> 4 == 0 or (section and name not in symbols)
                if local:
                    if section >= len(o.names) or o.names[section] not in at:
                        continue
                    target = at[o.names[section]] + value
                else:
                    if name in wrapped and not section:
                        real = f'__wrap_{name}'
                    else:
                        real = name.removeprefix('__real_') if name[7:] in wrapped else name
                    if real not in symbols:
                        continue
                    target = now(symbols[real])
                far = abs((target & ~1) - here - offset) > REACH[kind]
                if not far and not (kind == JUMP24 and target & 1):
                    continue
                table = bounds[area][0] + places[f'{area} far calls'][0] if area else 0
                if not area or abs(table - here - offset) > REACH[kind]:
                    continue  # the linker's detour, after the caller's output section
                if bind & 15 == 3:
                    raise Error(f'{o.lib}({o.member}): a call from {source} to a label of '
                                f'{o.names[section]} is out of reach: make the label global')
                label = f'__far{area.replace(".", "_")}_{number if local else ""}_{name}'
                key = f'{area} far call {name}' + (f' {o.lib} {o.member}' if local else '')
                if label not in labels:
                    labels[label] = len(syms) + len(added)
                    added.append(struct.pack('<IIIBBH', len(more), 0, 0, 0x10, 0, 0))
                    more += label.encode() + b'\0'
                    word = name
                    if local:
                        word = f'__near_{number}_{name}'
                        added.append(struct.pack('<IIIBBH', len(more), value, 0, 0x12, 0, section))
                        more += word.encode() + b'\0'
                    tables[area].setdefault(key, (label, word))
                struct.pack_into('<II', o.data, entry, offset, labels[label] << 8 | kind)
                changed = True
        if changed:
            o.store(tab, b''.join([o.body(tab), *added]))
            o.store(strtab, bytes(more))

    asm = ['\t.syntax unified', '\t.arch armv5te', '\t.arm']
    # ARM ld puts its veneers after the last executable input, even when
    # constant data follows it at fixed addresses in the same output section.
    asm += ['\t.section .fw89.text_end, "ax", %progbits', '\t.word 0']
    for area, wanted in tables.items():
        start, size = places[f'{area} far calls']
        known = old if old.get(f'{area} far calls', (None,))[0] == start else {}
        entries = {(known[k][0] - start) // 8: k for k in wanted if k in known}
        spare = (i for i in range(size // 8) if i not in entries)
        for k in wanted:
            if k not in known:
                i = next(spare, None)
                if i is None:
                    raise Error(f'{area}: {len(wanted)} far calls, room for {size // 8} (FAR_SIZE)')
                entries[i] = k
        asm.append(f'\t.section .fw89.far{area}, "ax", %progbits\n\t.balign 4')
        for i in range(max(entries, default=-1) + 1):
            if i in entries:
                label, word = wanted[entries[i]]
                places[entries[i]] = (start + 8 * i, 8)
                asm += [f'\t.global {label}', f'\t.type {label}, %function', f'{label}:',
                        '\tldr pc, [pc, #-4]', f'\t.word {word}']
            else:
                asm.append('\t.word 0, 0')
    return '\n'.join(asm) + '\n'


# --- The link ------------------------------------------------------------------------------------

def scripts(at, sections, areas, bounds, places):
    """{area: the linker script lines that put its sections where they belong}."""
    out = {}
    for area, (base, size) in bounds.items():
        start = areas[FIRST.get(area, area)][0] if area in (*FAR_SIZE, *FIRST) else base
        lines = [(a, f'*({s})') for s, a in at.items() if sections[s][0] == area]
        if area in FAR_SIZE:
            lines.append((base + places[f'{area} far calls'][0], f'KEEP(*(.fw89.far{area}))'))
        out[area] = ''.join(f'. = {a - start:#x};\n{line}\n' for a, line in sorted(lines))
        if area == '.text':
            out[area] += 'KEEP(*(.fw89.text_end))\n'
        if area != '.boot':
            out[area] += f'. = {base + size - start:#x};\n'
    return out


def include(folder, area, content):
    name = area.strip('.')
    (folder / f'layout-{name}.ld').write_text(f'_fw89_layout_{name} = .;\n{content}')


def link(command, out, slot_scripts, cc, old, block):
    """Runs the link command COMMAND with every section at its place: the one the layout file OLD
    has, or a new one. SLOT_SCRIPTS: {file name: text} (slots.py). The places go to
    OUT/layout.txt. Returns the linker's exit status."""
    work = out / 'work'
    shutil.rmtree(work, ignore_errors=True)
    elf, unique, inputs, prepared = Path(command[command.index('-o') + 1]), {}, {}, []
    for arg in command:
        if not arg.startswith('-') and arg.endswith(('.a', '.o', '.obj')) and arg not in inputs:
            path = Path(arg)
            inputs[arg] = i = Input(path, '/'.join(path.parts[-3:]))
            for o in i.objects:
                o.rename(unique)
    names = {v[:3]: k for k, v in unique.items() if v[3] == 1}
    paths = {arg: work / f'{n:03}' / i.path.name for n, (arg, i) in enumerate(inputs.items())}

    def exact(m):
        return f'KEEP(*({names[m[1], m[2], m[3]]}))' if (m[1], m[2], m[3]) in names else m[0]
    prepared = [str(paths.get(arg, arg)) for arg in command]
    first = next(n for n, arg in enumerate(command) if arg in inputs)

    errors = []

    def run(folder, objects, name, changed):
        folder.mkdir(parents=True, exist_ok=True)
        for file, content in slot_scripts.items():
            (folder / file).write_text(
                re.sub(r'KEEP\(\*([^:()]+):([^()]+)\(([^()]+)\)\)', exact, content))
        for arg in changed:
            inputs[arg].write(paths[arg])
        args = [*prepared]
        args[args.index('-o') + 1] = str(folder / name)
        # Without --use-blx every call from Thumb to ARM code takes a detour. One group per
        # output section: a detour of the linker's own comes after all we place.
        args[first:first] = ['-Wl,--use-blx', '-Wl,--stub-group-size=100000000', f'-L{folder}',
                             *map(str, objects)]
        args.append(f'-Wl,-Map={folder}/image.map')
        done = subprocess.run(args, stderr=subprocess.PIPE, text=True, errors='replace')
        errors.append(done.stderr)
        return done.returncode

    trial = work / 'trial'
    trial.mkdir(parents=True)
    for area in AREAS:
        include(trial, area, '')
    slots = [out / 'slots-extern.ld', out / 'slots.o']
    if ret := run(trial, slots, 'image.elf', inputs):
        print(errors[-1], end='', file=sys.stderr)
        shutil.rmtree(work)
        return ret
    sections, areas = read_map(trial / 'image.map')
    symbols = global_symbols(trial / 'image.elf')
    starts = {a: symbols[f'_fw89_layout_{a.strip(".")}'] for a in AREAS}
    sections = {s: ('.boot' if starts['.boot'] <= v[1] < symbols['_fw89_layout_boot_end'] else v[0],
                    *v[1:]) for s, v in sections.items()}
    slot_starts = {a: symbols[s] for a, s in SLOTS.items()}
    aligns, objects = {}, []
    for i in inputs.values():
        for o in i.objects:
            mine = [n for n, name in enumerate(o.names) if name in sections]
            aligns.update((o.names[n], o.heads[n][8]) for n in mine)
            if mine:
                objects.append(o)
    was = parse(old.read_text()) if old and old.exists() else {}
    before = {id(o): len(o.data) for i in inputs.values() for o in i.objects}
    named = keys({s: v for s, v in sections.items() if v[0] in starts and v[1] >= starts[v[0]]
                  and v[2]}, unique)
    calls, external, literals = references(objects, sections, named, was)
    days = {} if was else often(trial / 'image.elf', re.sub(r'gcc$', 'nm', str(cc)), sections, unique)
    frequent = {Path(p).name for p, count in changes().items() if count >= 5}
    hot = set()
    for s in named:
        _, member, name, _ = unique[s]
        if not name.startswith('.text.'):
            continue
        source = member.rsplit('/', 1)[-1].removesuffix('.obj')
        if (calls[s] + external[name[6:]] >= 8 or source in frequent or
                source.removesuffix('.o') + '.c' in frequent):
            hot.add(s)
    at, places, bounds = place(sections, areas, unique, aligns, starts, slot_starts, was, block,
                               days, hot)
    places.update(literals)
    wrapped = {n for a in command for n in re.findall(r'--wrap[=,]([^,]+)', a)}
    asm = far_calls(objects, sections, at, bounds, places, was, symbols, wrapped)
    changed = [arg for arg, i in inputs.items() if any(len(o.data) != before[id(o)] for o in i.objects)]

    final = work / 'final'
    final.mkdir()
    for area, content in scripts(at, sections, areas, bounds, places).items():
        include(final, area, content)
    (final / 'far.S').write_text(asm)
    subprocess.run([cc, '-c', '-mcpu=arm926ej-s', final / 'far.S', '-o', final / 'far.o'],
                   check=True)
    if ret := run(final, [*slots, final / 'far.o'], 'image.elf', changed):
        if was and ' will not fit in region ' in errors[-1]:
            print(f'layout: the image does not fit with the places of {old.name}: all are new', flush=True)
            return link(command, out, slot_scripts, cc, None, block)
        print(errors[-1], end='', file=sys.stderr)
        print('layout: the places did not hold: see doc/image-layout.md "When the link fails"',
              file=sys.stderr)
        return ret
    print(errors[-1], end='', file=sys.stderr)
    got, _ = read_map(final / 'image.map')
    wrong = [s for s, (area, address, size) in sections.items() if size and area in AREAS and
             got.get(s, (0, 0))[1] != at.get(s, address)]
    if wrong:
        raise Error(f'{len(wrong)} sections are not at their places, {wrong[0]} among them')
    known = keys({s: sections[s] for s in at}, unique)
    was = adopt(was, set(known.values()))
    moved = sum(sections[s][2] for s in at if places[known[s]] != was.get(known[s]))
    (out / 'layout.txt').write_text(render(places))
    if was:
        print(f'layout: {moved} bytes at new places', flush=True)
    mapped = next((a[len('-Wl,-Map='):] for a in command if a.startswith('-Wl,-Map=')), None)
    if mapped:
        original = {str(p): arg for arg, p in paths.items()}
        content = re.sub(re.escape(str(work)) + r'/\d{3}/[^\s()]+',
                         lambda m: original.get(m[0], m[0]), (final / 'image.map').read_text())
        Path(mapped).write_text(re.sub(r'\.?~\d+\b', '', content))
    shutil.move(final / 'image.elf', elf)
    shutil.rmtree(work)
    return 0


# --- A package's module --------------------------------------------------------------------------

MODULE_HEADER = '''\
# SPDX-License-Identifier: MIT
#
# Where this package's module has its functions, constants and variables (tools/sdk/layout.py,
# doc/image-layout.md): region, library, object, section, offset in the region, room. Written by
# "layout.py save" when a branch is merged into main.
'''


def link_module(ld, script, objects, args, output, old, work, compact=False):
    """The relocatable link of a package's module (fw89pkg.py) with every section at the place that
    the layout text OLD has for it, or a new one: the store then rewrites only the erase blocks that
    differ. OBJECTS: [(library, object, path)]. Returns the layout's text."""
    work.mkdir()
    unique, paths = {}, []
    for n, (lib, member, path) in enumerate(objects):
        o = Object(lib, member, path.read_bytes())
        o.rename(unique)
        paths.append(work / f'{n}.o')
        paths[-1].write_bytes(o.data)
    text_of = script.read_text()

    def run(name, content):
        (work / f'{name}.ld').write_text(content)
        subprocess.run([ld, *args, '-T', work / f'{name}.ld', f'-Map={work}/{name}.map', '-o',
                        work / f'{name}.elf', *paths], check=True)
        sections, areas = read_map(work / f'{name}.map')
        return {s: (area, address - areas[area][0], size)
                for s, (area, address, size) in sections.items() if area in MODULE_AREAS and size}
    sections = run('trial', text_of)
    aligns = {}
    for path in paths:
        o = Object('', '', path.read_bytes())
        aligns.update((name, h[8]) for name, h in zip(o.names, o.heads) if name in sections)
    named, was = keys(sections, unique), parse(old)
    wanted = set(named.values())
    was = adopt(was, wanted)
    # Reclaim the space of a removed library, even if the holes are scattered.
    # Once the new places are saved, ordinary edits keep their stable addresses.
    if compact and sum(size for k, (_, size) in was.items()
                       if k not in wanted and not k.startswith('.bss ')) >= CACHE_WAY:
        was = {}
    at, places = {}, {}
    for area in MODULE_AREAS:
        a = Area(area, was, 64)
        kept, new = [], []
        for s in sorted((s for s in sections if sections[s][0] == area), key=lambda s: sections[s][1]):
            place_ = was.get(named[s])
            if place_ and sections[s][2] <= place_[1] and place_[0] % max(aligns[s], 1) == 0 and \
                    a.clear(place_[0], sum(place_)):
                places[named[s]], at[s] = place_, place_[0]
                kept.append((place_[0], sum(place_)))
            else:
                new.append(s)
        a.keep(kept)
        for s in new:
            places[named[s]] = got = a.put(sections[s][2], max(aligns[s], 4), 0)
            at[s] = got[0]
        used = a.free[-1][0]
        end = up(used + used // 50 + 64, 64) if a.first else max(a.end, up(used, 64))
        places[f'{area} end'] = (end, 0)
        lines = ''.join(f'. = {o:#x}; *({s})\n' for o, s in
                        sorted((at[s], s) for s in at if sections[s][0] == area))
        text_of, n = re.subn(rf'^(\t{re.escape(area)} : {{)(.*)}}$',
                             lambda m: f'{m[1]}\n{lines}{m[2]}. = {end:#x};\n}}' if lines else m[0],
                             text_of, flags=re.M)
        if n != 1:
            raise Error(f'{script}: no output section {area}')
    got = run('final', text_of)
    wrong = [s for s in sections if got.get(s, (0, -1))[1] != at[s]]
    if wrong:
        raise Error(f'{output}: {len(wrong)} sections are not at their places, {wrong[0]} among them')
    shutil.copyfile(work / 'final.elf', output)
    return MODULE_HEADER + render(places)[len(HEADER):]


# --- Commands ------------------------------------------------------------------------------------

def modules(build):
    """The saved places of BUILD's large packages: those of a package that an earlier build left
    beside them don't count."""
    made = sorted((build / 'packages/layout').glob('*.txt'))
    listed = build / 'packages/packages.txt'
    if not listed.exists():
        return made
    names = set()
    for package in listed.read_text().split():
        names.add(Path(package).stem)
        if package.endswith('.pkg89'):
            with zipfile.ZipFile(build / 'packages' / package) as z:
                names.update(Path(n).stem for n in z.namelist())
    return [m for m in made if m.stem in names]


def save(a):
    LAYOUTS.mkdir(exist_ok=True)
    for build in a.builds:
        source = build / 'sdk/slots/layout.txt'
        if not source.exists():
            continue
        target, content = LAYOUTS / f'{build.name}.txt', source.read_text()
        record(target, content)
        for module in modules(build):
            record(LAYOUTS / f'{build.name}.{module.name}', module.read_text())
    return 0


def unsaved(build):
    """How many places of BUILD's image and large packages sdk/layout doesn't have."""
    image = build / 'sdk/slots/layout.txt'
    if not image.exists():
        raise Error(f'{build}: no {image.relative_to(build)}')
    count = 0
    for made, saved in [(image, LAYOUTS / f'{build.name}.txt')] + [
            (m, LAYOUTS / f'{build.name}.{m.name}') for m in modules(build)]:
        old = parse(saved.read_text()) if saved.exists() else {}
        count += sum(old.get(k) != v for k, v in parse(made.read_text()).items())
    return count


def check(a):
    status = 0
    for build in a.builds:
        n = unsaved(build)
        print(f'{build.name}: ' + (
            f'{n} places are not in sdk/layout, so the next update would write more of the flash than '
            'it has to. Run scripts/save-layout.sh and commit what it changes.' if n else
            'every place is in sdk/layout'))
        status |= n > 0
    return status


def close_gaps(old, kept):
    """OLD, a module's places, for the KEPT keys only. What follows a gap moves up by whole cache
    ways: then the same code and data share cache lines as before, and the speed stays."""
    places = {}
    for area in MODULE_AREAS:
        shift = at = 0
        for key, (offset, size) in sorted(((k, v) for k, v in old.items() if k in kept and
                                           k.startswith(f'{area} ') and k != f'{area} end'),
                                          key=lambda e: e[1]):
            shift += max(offset - at, 0) // CACHE_WAY * CACHE_WAY
            places[key] = (offset - shift, size)
            at = max(at, offset + size)
        if at:
            # The next area starts there, so this too stays at the same place of a way.
            end = old[f'{area} end'][0]
            places[f'{area} end'] = (end - shift - (end - at) // CACHE_WAY * CACHE_WAY, 0)
    return places


def close(a):
    for target in sorted(LAYOUTS.glob(f'*.{a.module}.txt')):
        made = ROOT / 'build' / target.name.split('.')[0] / f'packages/layout/{a.module}.txt'
        if not made.exists():
            raise Error(f'{made.relative_to(ROOT)}: build every image first')
        old = parse(target.read_text())
        places = close_gaps(old, parse(made.read_text()))
        print(f'{target.name}: ' + ', '.join(
            f'{area} {old[key][0] >> 10} to {places[key][0] >> 10} KiB'
            for area in MODULE_AREAS if (key := f'{area} end') in places))
        target.write_text(MODULE_HEADER + render(places)[len(HEADER):])
    return 0


def record(target, content):
    parse(content)
    if target.exists() and target.read_text() == content:
        print(f'{target.name}: unchanged')
    else:
        target.write_text(content)
        print(f'{target.name}: written')


def order(a):
    """The sources that changed in the last ORDER_DAYS before the last commit, with the days."""
    def git(folder, *args):
        return subprocess.run(['git', '-C', folder, *args], capture_output=True, text=True,
                              check=True).stdout
    now = int(git(ROOT, 'log', '-1', '--format=%ct'))
    seen = collections.defaultdict(set)
    for folder in ('', *SUBMODULES):
        if folder and not any((ROOT / folder).glob('.git')):
            raise Error(f'{folder}: not checked out')
        day = None
        for line in git(ROOT / folder, 'log', f'--since={now - ORDER_DAYS * 86400}', '--no-merges',
                        '--date=short', '--format=@%cd', '--name-only').splitlines():
            if line[:1] == '@':
                day = line
            elif line and (ROOT / folder / line).is_file():
                seen[f'{folder}/{line}' if folder else line].add(day)
    kept = {p: len(d) for p, d in seen.items() if not p.startswith('test/') and
            p.endswith(('.c', '.cpp', '.h', '.S')) or
            p.startswith(tuple(GENERATED.values()))}
    ORDER.write_text(ORDER_HEADER + ''.join(f'{n} {p}\n' for p, n in sorted(kept.items())))
    print(f'{ORDER.name}: {len(kept)} sources')
    return 0


def diff(a):
    import update_cost
    paths = [a.old, *a.new]
    if a.alternative and len(a.alternative) != len(paths):
        raise Error('supply one alternative per revision, including the initial build')
    try:
        normal = update_cost.report(paths, a.block, a.buffer, a.detail, len(paths) > 2)
        if a.alternative:
            # Include the cost of switching from the installed layout.
            other = update_cost.report([a.old, *a.alternative], a.block, a.buffer, a.detail, True)
            print(f'With migration: {other.erased - normal.erased:+} erases, '
                  f'{other.programmed - normal.programmed:+} programmed bytes')
    except (OSError, ValueError) as exc:
        raise Error(str(exc)) from exc
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    sp = sub.add_parser('save')
    sp.add_argument('builds', type=Path, nargs='+')
    sp.set_defaults(run=save)
    sp = sub.add_parser('check')
    sp.add_argument('builds', type=Path, nargs='+')
    sp.set_defaults(run=check)
    sp = sub.add_parser('close')
    sp.add_argument('module')
    sp.set_defaults(run=close)
    sp = sub.add_parser('order')
    sp.set_defaults(run=order)
    sp = sub.add_parser('diff')
    sp.add_argument('old', type=Path)
    sp.add_argument('new', type=Path, nargs='+')
    sp.add_argument('--alternative', type=Path, nargs='+')
    sp.add_argument('--detail', action='store_true')
    sp.add_argument('--block', type=lambda x: int(x, 0))
    sp.add_argument('--buffer', type=lambda x: int(x, 0))
    sp.set_defaults(run=diff)
    a = p.parse_args()
    try:
        return a.run(a)
    except Error as exc:
        print(f'layout: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
