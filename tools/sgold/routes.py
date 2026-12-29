# SPDX-License-Identifier: MIT
"""The routes of a call, of the wired headset and of tones on the SGOLD phones, from their stocks' audio routing
scripts (doc/hw/audio-scripts.md "SGOLD").

    routes.py FULLFLASH...    what a build would take from these

A build reads each phone's script from a fullflash of that phone, FW89_FULLFLASH_<PHONE> or any dump
under the directories of FW89_SGOLD_DUMPS, and keeps the branches that the requests of
sequences() run. platform/dsp/sgold_call.c interprets them. Phones without a dump use their own verified
reduced scripts in third_party/stock-resources. The header is
private data: it lives in build/ only."""
import json
import os
from pathlib import Path
import struct
import sys
import tempfile

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS)]
import stock_resources as stock  # noqa: E402
import audio_scripts as scripts  # noqa: E402

MARKER = b'FW89-SGOLD-RTES\0'
# The mobile type each phone's stock looks its script up by (tools/boardgen/boardgen.py R65; the CX70's
# stock doesn't check its own, 5).
TYPES = {'s66': 6, 's65': 6, 'sp65': 3, 'cx65': 0, 'cx70': 5, 'm65': 4, 'c65': 7, 'c72': 14, 'c6v': 7,
         'sl65': 11, 'sk65': 15, 'c75': 9, 'me75': 13, 'cf75': 10, 'cx75': 1, 'm75': 2}
# Whose script comes closest: the same or nearly the same requests, by routes.py's own comparison.
LIKE = {'s66': ('s65',), 's65': ('sp65',), 'sp65': ('s65',), 'cx65': ('cx70', 'm65'), 'cx70': ('cx65', 'm65'),
        'm65': ('cx65', 'cx70'), 'c65': ('c72', 'c6v'), 'c72': ('c65', 'c6v'), 'c6v': ('c65', 'c72'),
        'sl65': ('sk65',), 'sk65': ('sl65',), 'c75': ('me75', 'cf75'), 'me75': ('c75', 'cf75'),
        'cf75': ('c75', 'me75'), 'cx75': ('m75',), 'm75': ('cx75',)}
MODEL_AT = 0x210
CALL = dict(DL_Dest=1, UL_Source=1, AudioMode=1)
# Every state of a call: the earpiece or the loudspeaker (MMiOpt StdHdsfre), the microphone off or on,
# the four volumes. Step 0 is silence, which no stock offers.
REQUESTS = [dict(CALL, MMiOpt=opt, MicMute=mic, VolSpeech=volume)
            for opt in (0, 2) for mic in (0, 1) for volume in (1, 2, 3, 4)]
# The headset (doc/hw/sgold-board-facts.md, "The headset"), mono and stereo: a song at 16 kHz and the synth
# at 32, without and with the fade-in of a sound that rings (ASP), and its microphone.
PLAYS = [dict(DL_Dest=3, WiredAcc=kind, AudioMode=3, DL_PCM0_S=3, MicMute=1, SMPCM0=rate, ASP=asp)
         for kind in (7, 8) for rate in (3, 6) for asp in (0, 1)]
RECORDS = [dict(UL_Source=2, WiredAcc=kind, AudioMode=5, VoiceMemo=1, MicMute=1, ASP=1) for kind in (7, 8)]
# A tone without a call (doc/hw/srt.md fact G2), at the ear, on the loudspeaker and on either headset.
TONES = [dict(AudioMode=4, MicMute=1, ASP=1, **place)
         for place in (dict(DL_Dest=1, MMiOpt=0), dict(DL_Dest=1, MMiOpt=2),
                       dict(DL_Dest=3, WiredAcc=7), dict(DL_Dest=3, WiredAcc=8))]
HEADSET_GAIN = 0x53


def selectors(request):
    return [request.get(name, 0) for name, _ in scripts.SGOLD_SELECTORS[1:]]


def run(script, sequence, sim=None):
    """The events of (entry, request) pairs, 'vol' being a volume change."""
    sim = sim or scripts.Sim(script, [])
    out = []
    for entry, request in sequence:
        sim.sel, sim.events = selectors(request), []
        out.append(sim.sgold_volume() if entry == 'vol' else sim.request(script.entries[entry]))
    return out


def at_step(request, step):
    """The player's volume; the stock's builder gives the call's the same, as far as it goes."""
    return dict(request, VolPlayer=step, VolSpeech=min(step, 4))


def steps(script):
    """The volume steps the script has for the headset, 1 the quietest."""
    count = 0
    while count < 14:
        try:
            events = run(script, [('on', at_step(PLAYS[0], count + 1))])[0]
        except scripts.ScriptError:
            break
        if not any(e[:2] == ('pmic', HEADSET_GAIN) and e[2] != 0xB9 for e in events):
            break
        count += 1
    return range(1, count + 1)


def sequences(script):
    for request in REQUESTS:
        yield [('on', request), *(('vol', dict(request, VolSpeech=v)) for v in (1, 2, 3, 4)), ('off', request)]
    every = steps(script)
    for request in PLAYS:
        for step in every:
            yield [('on', at_step(request, step)), *(('vol', at_step(request, v)) for v in every),
                   ('off', at_step(request, step))]
    for request in RECORDS:
        yield [('on', request), ('off', request)]
    for request in TONES:
        for step in (1, 2, 3, 4):
            yield [('on', at_step(request, step)), ('off', at_step(request, step))]


class _Recorder(scripts.Sim):
    def select(self, pos, sel):
        node = scripts.branches(self.s, pos)[0]
        self.used.setdefault(pos, set()).add(sel[node - 1] if node else 0)
        return super().select(pos, sel)


class _Reads:
    """A script that remembers the words read from it."""

    def __init__(self, script):
        self.script, self.seen = script, set()

    def w(self, i):
        self.seen.add(i)
        return self.script.w(i)


def _commands(script, branch):
    pos, count = branch + 1, script.w(branch) >> 10
    for _ in range(count):
        cmd = scripts.cmd_at(script, pos)
        yield cmd
        pos += cmd.size


def _template_words(script, cmd):
    reads = _Reads(script)
    scripts.expand_template(reads, cmd)
    own = [i for i in reads.seen if not cmd.pos <= i < cmd.pos + cmd.size]
    return max(own) + 1 - cmd.template


def reduce(script):
    """The script's words with nothing but what sequences() needs, every other branch left out."""
    sim = _Recorder(script, [])
    sim.used = {}
    for sequence in sequences(script):
        run(script, sequence, sim)
    first = min(script.w(at) for at in script.entries.values())
    head = min(first, 0x17 if 'vol' in script.entries else 0x16)
    words, moved, fixups, templates = script.words[:head], {}, [], {}
    for node in sorted(sim.used):
        moved[node] = len(words)
        words.append(script.w(node))
        for value, (at, count, _) in enumerate(scripts.branches(script, node)[1]):
            if script.w(at) == scripts.LEFT_OUT:
                raise ValueError(f'a stock branch at {at:#x} looks as if left out')
            if value not in sim.used[node]:
                words.append(scripts.LEFT_OUT)
                continue
            start = len(words)
            words.append(script.w(at))
            for cmd in _commands(script, at):
                if cmd.op in (0x3E, 0x3F):
                    fixups.append(len(words) + 1)
                if cmd.op == 0x3E:
                    templates[cmd.template] = max(templates.get(cmd.template, 0), _template_words(script, cmd))
                words += script.words[cmd.pos:cmd.pos + max(cmd.size, 1)]
            if count:
                words[start] = count << 10 | (len(words) - start)
    for at, size in sorted(templates.items()):
        moved[at] = len(words)
        words += script.words[at:at + size]
    for at in fixups:
        words[at] = moved[words[at]]
    for at in script.entries.values():
        words[at] = moved[script.w(at)]
    small = scripts.Script(words, script.offset, len(words), selectors=script.selectors,
                           entries=script.entries, scaling=script.scaling, type=script.type)
    for sequence in sequences(script):
        if run(small, sequence) != run(script, sequence):
            raise ValueError('the reduced script does not do the same')
    return words


def model(path):
    try:
        with open(path, 'rb') as handle:
            handle.seek(MODEL_AT)
            return handle.read(8).split(b'\0')[0].decode('ascii').strip().lower()
    except (OSError, UnicodeDecodeError):
        return ''


def dumps():
    """{phone: path} from the environment: the phones' own variables first, then the directories' last
    names in order."""
    found = {phone: Path(os.environ[f'FW89_FULLFLASH_{phone.upper()}']) for phone in TYPES
             if os.environ.get(f'FW89_FULLFLASH_{phone.upper()}')}
    for folder in filter(None, os.environ.get('FW89_SGOLD_DUMPS', '').split(os.pathsep)):
        for path in sorted(Path(folder).rglob('*.bin'), reverse=True):
            if path.stat().st_size >= 32 << 20 and (phone := model(path)) in TYPES:
                found.setdefault(phone, path)
    return found


def take(phone, path):
    """The phone's reduced script; ValueError when the dump has none for it."""
    script = scripts.phone_script(scripts.find_sgold_scripts(Path(path).read_bytes()), TYPES[phone])
    if script is None:
        raise ValueError(f'{path}: no audio routing script for mobile type {TYPES[phone]}')
    return reduce(script)


def pack(own):
    """The image's data from {phone: words}, and {phone: whose script it gets}."""
    source = {phone: next((p for p in (phone, *LIKE[phone], 's66', *own) if p in own), None) for phone in TYPES}
    if None in source.values():
        raise ValueError('no routing script at all')
    placed, body, table = {}, [], b''
    head = len(MARKER) // 2 + 1 + 8 * len(TYPES)
    for phone, words in own.items():
        key = tuple(words)
        if key not in placed:
            placed[key] = head + len(body)
            body += words
    for phone, whose in source.items():
        table += struct.pack('<6s6sHH', phone.encode(), whose.encode(), placed[tuple(own[whose])], len(own[whose]))
    return MARKER + struct.pack('<H', len(TYPES)) + table + struct.pack(f'<{len(body)}H', *body), source


def sources(image):
    """{phone: whose script it has} of an image, {} without the table."""
    at = image.find(MARKER)
    if at < 0:
        return {}
    at += len(MARKER)
    rows = [struct.unpack_from('<6s6s', image, at + 2 + 16 * i) for i in range(struct.unpack_from('<H', image, at)[0])]
    return {a.rstrip(b'\0').decode(): b.rstrip(b'\0').decode() for a, b in rows}


def warning(source):
    """What to tell the builder about phones that get another's script, or None."""
    others = [f'{phone.upper()} (from the {whose.upper()})' for phone, whose in source.items() if phone != whose]
    if not others:
        return None
    return ('WARNING: the sound of calls, tones and the headset on these phones follows another phone\'s stock: '
            + ', '.join(others) + '. Set FW89_FULLFLASH_<PHONE> to a stock backup of each, or FW89_SGOLD_DUMPS to a directory with '
            'them (doc/hw/audio-scripts.md)')


def write(path, text):
    handle, name = tempfile.mkstemp(dir=path.parent)
    with os.fdopen(handle, 'w') as f:
        f.write(text)
    os.replace(name, path)


def header_of(data):
    words = struct.unpack(f'<{len(data) // 2}H', data)
    return '\n'.join(
        ['/* SPDX-License-Identifier: MIT */', '#pragma once', '#include <stdint.h>',
         f'#define FW89_ROUTES_WORDS {len(words)}', '#ifdef FW89_ROUTES_IMPLEMENTATION',
         'static const uint16_t fw89_routes[] __attribute__((aligned(4))) = {',
         *('\t' + ', '.join(f'0x{w:04x}' for w in words[i:i + 12]) + ',' for i in range(0, len(words), 12)),
         '};', '#endif', ''])


def generate(out, log=lambda line: None):
    """Write OUT/fw89_routes.h. The scripts of dumps that didn't change are taken from the last run."""
    found = dumps()
    header, note = Path(out) / 'fw89_routes.h', Path(out) / 'fw89_routes.json'
    assets = {p: stock.vendor(f'{p}.sgold') for p in TYPES if p not in found}
    tools = [Path(__file__), TOOLS / 'audio_scripts.py', stock.VENDOR / 'sha256.json']
    key = {str(p): [p.stat().st_size, p.stat().st_mtime_ns] for p in [*found.values(), *tools]}
    key['models'] = {p: str(path) for p, path in found.items()}
    try:
        last = json.loads(note.read_text())
    except (OSError, ValueError):
        last = {}
    if header.is_file() and last.get('key') == key:
        source = last['source']
    else:
        own = {}
        for phone, path in found.items():
            try:
                own[phone] = take(phone, path)
            except (ValueError, scripts.ScriptError) as exc:
                log(f'WARNING: {phone.upper()}: {exc}')
        for phone in TYPES.keys() - own.keys():
            raw = assets.get(phone) or stock.vendor(f'{phone}.sgold')
            own[phone] = list(struct.unpack(f'<{len(raw) // 2}H', raw))
        data, source = pack({p: own[p] for p in TYPES})
        header.parent.mkdir(parents=True, exist_ok=True)
        write(header, header_of(data))
        write(note, json.dumps({'key': key, 'source': source}))
    if text := warning(source):
        log(text)
    return source


def main():
    own = {}
    for path in sys.argv[1:]:
        phone = model(path)
        if phone not in TYPES:
            print(f'{path}: not a SGOLD phone')
            continue
        own[phone] = take(phone, path)
        same = [p for p in own if p != phone and own[p] == own[phone]]
        print(f'{phone:5} {len(own[phone])} words' + (f', the same as {", ".join(same)}' if same else ''))
    if own:
        data, source = pack(own)
        print(f'{len(data)} bytes', *(f'{a}:{b}' for a, b in source.items() if a != b))


if __name__ == '__main__':
    main()
