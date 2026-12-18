# SPDX-License-Identifier: MIT
"""A small reader for 32-bit little-endian ARM ELF files (relocatable modules and images), for
the SDK's tools: sections, symbols and REL relocations. Nothing is written here; changes go
through binutils."""
import struct

SHT_SYMTAB, SHT_STRTAB, SHT_REL, SHT_RELA, SHT_NOBITS = 2, 3, 9, 4, 8
SHF_WRITE, SHF_ALLOC, SHF_EXECINSTR = 1, 2, 4
SHN_UNDEF, SHN_ABS, SHN_COMMON = 0, 0xFFF1, 0xFFF2
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION, STT_FILE, STT_TLS = 0, 1, 2, 3, 4, 6
ET_REL, ET_EXEC = 1, 2
EM_ARM = 40

# ARM relocation types (ELF for the ARM Architecture, AAELF).
R_ARM = {0: 'NONE', 1: 'PC24', 2: 'ABS32', 3: 'REL32', 10: 'THM_CALL', 28: 'CALL', 29: 'JUMP24',
         30: 'THM_JUMP24', 38: 'TARGET1', 40: 'V4BX', 42: 'PREL31', 43: 'MOVW_ABS_NC',
         44: 'MOVT_ABS', 102: 'THM_JUMP11', 103: 'THM_JUMP8'}


class ElfError(ValueError):
    pass


class Section:
    def __init__(self, index, name, type_, flags, addr, offset, size, link, info, align, entsize,
                 data):
        self.index, self.name, self.type, self.flags = index, name, type_, flags
        self.addr, self.offset, self.size, self.link = addr, offset, size, link
        self.info, self.align, self.entsize, self.data = info, align, entsize, data

    @property
    def alloc(self):
        return bool(self.flags & SHF_ALLOC)


class Symbol:
    def __init__(self, index, name, value, size, info, shndx):
        self.index, self.name, self.value, self.size = index, name, value, size
        self.bind, self.type, self.shndx = info >> 4, info & 15, shndx

    @property
    def defined(self):
        return self.shndx != SHN_UNDEF


class Elf:
    def __init__(self, data):
        self.data = data = bytes(data)
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
            raise ElfError('not a 32-bit little-endian ELF file')
        (self.type, machine, _, self.entry, _, shoff, self.flags, _, _, _, shentsize, shnum,
         shstrndx) = struct.unpack_from('<HHIIIIIHHHHHH', data, 16)
        if machine != EM_ARM:
            raise ElfError('not an ARM ELF file')
        if shentsize != 40 or shoff + shnum * 40 > len(data):
            raise ElfError('bad section header table')
        raw = [struct.unpack_from('<IIIIIIIIII', data, shoff + 40 * i) for i in range(shnum)]
        names = raw[shstrndx] if shstrndx < shnum else None
        self.sections = []
        for i, (name, type_, flags, addr, offset, size, link, info, align, entsize) in \
                enumerate(raw):
            body = b'' if type_ == SHT_NOBITS else data[offset:offset + size]
            if type_ != SHT_NOBITS and offset + size > len(data):
                raise ElfError(f'section {i} outside the file')
            self.sections.append(Section(i, name, type_, flags, addr, offset, size, link, info,
                                         align, entsize, body))
        if names:
            strtab = data[names[4]:names[4] + names[5]]
            for s in self.sections:
                s.name = _cstr(strtab, s.name)
        self.symbols = []
        for s in self.sections:
            if s.type == SHT_SYMTAB:
                strtab = self.sections[s.link].data
                for i in range(s.size // 16):
                    name, value, size, info, _, shndx = struct.unpack_from('<IIIBBH', s.data,
                                                                           16 * i)
                    self.symbols.append(Symbol(i, _cstr(strtab, name), value, size, info, shndx))
                break

    def section(self, name):
        return next((s for s in self.sections if s.name == name), None)

    def relocations(self):
        """{target section index: [(offset, type, symbol)]} of the REL sections."""
        out = {}
        for s in self.sections:
            if s.type == SHT_RELA:
                raise ElfError(f'{s.name}: RELA relocations are not used on ARM')
            if s.type != SHT_REL:
                continue
            rels = out.setdefault(s.info, [])
            for i in range(s.size // 8):
                offset, info = struct.unpack_from('<II', s.data, 8 * i)
                rels.append((offset, info & 0xFF, self.symbols[info >> 8]))
        return out

    def undefined(self):
        return sorted({s.name for s in self.symbols[1:] if not s.defined and s.name})

    def globals(self):
        return {s.name: s for s in self.symbols
                if s.defined and s.bind in (STB_GLOBAL, STB_WEAK) and s.name}


def _cstr(table, at):
    end = table.find(b'\0', at)
    return table[at:end if end >= 0 else len(table)].decode('utf-8', 'replace')


def records(data):
    """The NUL-separated "key=value" records of a manifest section, in order."""
    out = []
    for raw in data.split(b'\0'):
        if not raw:
            continue
        text = raw.decode('utf-8')
        key, sep, value = text.partition('=')
        if not sep or not key:
            raise ElfError(f'manifest record "{text}" is not key=value')
        out.append((key, value))
    return out


def strings(data):
    """The NUL-separated strings of an exports section."""
    return [raw.decode('utf-8') for raw in data.split(b'\0') if raw]
