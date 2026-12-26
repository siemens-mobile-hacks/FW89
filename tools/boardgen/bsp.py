# SPDX-License-Identifier: MIT
"""Reads the bsp boards' data from hwdb (third_party/hwdb): board TOMLs with their `extends` chains,
the CPU's GPIO numbers and the CFI geometry of the flash chips. Mirrors hwdb's
tools/lib/Sie/{BoardMetadata,CFI}.pm; nothing here writes to hwdb."""

import re
import tomllib
from pathlib import Path

MAX_EXTENDS = 8


class BoardError(Exception):
    """A board file or the merged board data is wrong; the message says where and why."""


def join_inline_tables(text):
    """Puts multi-line inline tables (TOML 1.1, used by hwdb) on one line, without the comments
    and trailing commas inside them, so that tomllib (TOML 1.0) reads them."""
    out = []
    depth = 0
    quote = None
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if quote:
            if c == '\\' and quote[0] == '"':
                out.append(text[i:i + 2])
                i += 2
                continue
            if text.startswith(quote, i):
                out.append(quote)
                i += len(quote)
                quote = None
                continue
            out.append(c)
            i += 1
            continue
        if c in '"\'':
            quote = c * 3 if text.startswith(c * 3, i) else c
            out.append(quote)
            i += len(quote)
            continue
        if c == '#':
            end = text.find('\n', i)
            end = n if end < 0 else end
            if depth == 0:
                out.append(text[i:end])
            i = end
            continue
        if c == '{':
            depth += 1
        elif c == '}' and depth > 0:
            depth -= 1
            while out and out[-1] in (' ', '\t'):
                out.pop()
            if out and out[-1] == ',':
                out.pop()
            out.append(' ')
        elif c in '\r\n' and depth > 0:
            c = ' '
        out.append(c)
        i += 1
    return ''.join(out)


def parse_toml(path):
    try:
        return tomllib.loads(join_inline_tables(Path(path).read_text(encoding='utf-8')))
    except tomllib.TOMLDecodeError as error:
        raise BoardError(f'{path}: {error}') from None
    except OSError as error:
        raise BoardError(f'{path}: {error.strerror}') from None


def _is_table_list(value):
    return isinstance(value, list) and all(isinstance(item, dict) for item in value)


def merge(base, over):
    """hwdb's merge: tables merge key by key, arrays of tables are concatenated, anything else
    in OVER replaces the value in BASE."""
    for key, value in over.items():
        old = base.get(key)
        if isinstance(old, dict) and isinstance(value, dict):
            merge(old, value)
        elif _is_table_list(old) and _is_table_list(value):
            base[key] = old + value
        else:
            base[key] = value
    return base


def load_board(data_dir, name):
    """The bsp board NAME with its extends chain resolved, later files overriding earlier ones;
    each file's [board] mixins come after its base and before the file itself. Returns (merged
    table, list of the files read, base first)."""
    path = Path(data_dir) / 'board' / f'{name}.toml'
    if not re.fullmatch(r'[a-z0-9-]+', name) or not path.is_file():
        raise BoardError(f'no bsp board "{name}" ({path})')
    chain = []
    for depth in range(MAX_EXTENDS + 2):
        if depth > MAX_EXTENDS:
            raise BoardError(f'{chain[-1][0]}: too many nested extends')
        config = parse_toml(path)
        mixins = []
        for mixin in config.get('board', {}).get('mixins', []):
            mixin_path = path.resolve().parent / mixin
            mixin_config = parse_toml(mixin_path)
            if 'board' in mixin_config:
                raise BoardError(f'{path}: mixin {mixin} must not have a [board] table')
            mixins.append((mixin_path, mixin_config))
        chain[:0] = mixins + [(path, config)]
        extends = config.get('board', {}).get('extends')
        if extends is None:
            break
        if not isinstance(extends, str):
            raise BoardError(f'{path}: board.extends must be a path')
        path = path.resolve().parent / extends
    merged = {}
    for _, config in chain:
        merge(merged, config)
    return merged, [p for p, _ in chain]


def _cpu_lines(data_dir, cpu, keyword):
    """The fields of the KEYWORD lines of soc/pmb887x/<cpu>.cfg."""
    path = Path(data_dir) / 'soc' / 'pmb887x' / f'{cpu}.cfg'
    if not path.is_file():
        raise BoardError(f'no CPU description for "{cpu}" ({path})')
    lines = (re.split(r'\t+', line) for line in path.read_text(encoding='utf-8').splitlines())
    return [fields for fields in lines if fields[0] == keyword]


def cpu_gpios(data_dir, cpu):
    """GPIO numbers by CPU pin name, from the `.gpio` lines of soc/pmb887x/<cpu>.cfg."""
    return {fields[1]: int(fields[2], 0) for fields in _cpu_lines(data_dir, cpu, '.gpio')}


def dsp_rom_version(data_dir, board, cpu):
    """The board's DSP mask ROM version: its [soc.DSP] rom-version, else the CPU's; None without
    either."""
    own = board.get('soc', {}).get('DSP', {}).get('props', {}).get('rom-version')
    if own is not None:
        return own
    lines = _cpu_lines(data_dir, cpu, '.dsp_rom_version')
    return int(lines[0][1], 0) if lines else None


def flash_ids(chip):
    """(vendor ID, device ID) of a cfi-flash peripheral; the device ID of an AMD part is the list
    of its three words (pid, pid2, pid3)."""
    props = chip['props']
    pids = [props[k] for k in ('pid', 'pid2', 'pid3') if k in props]
    return props['vid'], pids if len(pids) > 1 else pids[0]


def chip_select(peripheral):
    """The EBU chip select a memory's CE pin is on."""
    return int(peripheral['pins']['CE'].removeprefix('EBU_CS'))


def cfi_geometry(data_dir, vid, pid):
    """(chip size, list of (blocks, block size)) from hwdb's dump chip/flash/cfi/VID-PID.hex;
    PID may be the list of an AMD part's device IDs (VID-PID1-PID2-PID3.hex)."""
    ids = '-'.join(f'{i:04X}' for i in (pid if isinstance(pid, (list, tuple)) else [pid]))
    path = Path(data_dir) / 'chip' / 'flash' / 'cfi' / f'{vid:04X}-{ids}.hex'
    if not path.is_file():
        raise BoardError(f'no CFI dump for flash {vid:04X}:{ids} ({path})')
    text = re.sub(r'#.*', '', path.read_text(encoding='utf-8'))
    lo = bytes(int(word, 16) & 0xFF for word in text.split())
    if lo[0x10:0x13] != b'QRY':
        raise BoardError(f'{path}: no CFI "QRY" at 0x10')
    size = 1 << lo[0x27]
    regions = []
    for i in range(lo[0x2C]):
        at = 0x2D + 4 * i
        regions.append((lo[at] + (lo[at + 1] << 8) + 1, (lo[at + 2] + (lo[at + 3] << 8)) * 256))
    if sum(blocks * block for blocks, block in regions) != size:
        raise BoardError(f'{path}: the erase regions don\'t add up to the chip size')
    return size, regions
