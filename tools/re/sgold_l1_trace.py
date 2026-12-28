#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What a firmware's layer 1 writes to an SGOLD phone's radio, read from an emulator trace
(`emu.py start ... --trace-io DSP,TPU,AFC,PMIC,GPIO,CGU,SCCU --trace-time`), and two firmwares compared
(doc/hw/gsm-l1-sgold.md, "FW89 against the stocks").

  tools/re/sgold_l1_trace.py TRACE            the radio's programs, telegrams, ramps and commands
  tools/re/sgold_l1_trace.py STOCK FW89       what only one of the two has

A window's program is its events in the order the timing unit runs them, each with its tick, operation
and strobe, a telegram slot with the telegram in it. Left out: the slot's and the group's number, the
channel of a scan's and a neighbour's monitor (all channels' telegrams are compared on their own; the
Hitachi chips' mode is named), the gain's telegram (it follows the level: compared on their own too), the timing advance. A ramp counts when
the next program goes out: the burst's own program runs a frame after it was written.

"supplies" are the PMIC's RF_VOLTAGE and RF_ENABLE and the radio's pins up to the first init telegrams, and
how the second supply (GPIO 50) goes off for a rest and on again. "burst pattern" is the uplink in time, for
a call, signalling and packet channels on their own: how many of 26 frames in a row carry a burst, the longest
run without a pause, two bursts in one frame.
"""
import argparse
import ast
import collections
import re
import sys

LINE = re.compile(r'^\[ *([\d.]+)\] \[(\w+)\] +(READ|WRITE)\[\d\] ([0-9A-F]{2,8}): ([0-9A-F]+)')
STROBES = {1: 'EQON', 2: 'MONON', 3: 'SCON', 4: 'FCON', 5: 'RXCLR', 6: 'RXON', 7: 'RXOFF', 8: 'TXON', 9: 'TXOFF',
           10: 'GP0', 15: 'FRAME', 17: 'CODON', 18: 'CODOFF'}
KINDS = (('TXON', 'uplink'), ('EQON', 'receive'), ('SCON', 'SCH'), ('FCON', 'FCCH'), ('MONON', 'monitor'))
TPU, DSP, AFC = 0xF6400000, 0xF6000000, 0xF7000000
EVENTS, SLOTS, SLOT_WORDS = 512, 64, 4
RAMPS, RAMP_RUN, RAMP_TRIGGER = 224, 18, 0x30
COMMANDS = {1: 'FC_INIT', 2: 'MODU_INIT', 3: 'IQ_SWAP_1', 4: 'IQ_SWAP_2', 5: 'DEC_INIT', 6: 'CIPH_KEY',
            7: 'CCH_RX', 8: 'CCH_TX', 9: 'TCH_26', 11: 'PDCH', 12: 'RECEIVER', 13: 'BB_OFF', 14: 'IDLE',
            32: '', 33: ''}
# How many parameters; DEC_INIT's profiles and the packet and traffic channels' lengths differ.
PARAMS = {1: 3, 2: 7, 3: 1, 4: 1, 5: 6, 6: 11, 7: 7, 8: 3, 9: 9, 11: 9, 12: 5, 13: 0, 14: 0, 32: 4, 33: 3}
HITACHI_AUX = '000602'  # beside the channel's telegram; the PMB6270 has the channel's second half there
STROBED = {'EQON', 'MONON', 'SCON', 'FCON'}
SEARCH = (0, 0x73, 0x23)  # the first FCCH search's FC_INIT
PACKET_RX, PACKET_TX = 18, 0x1800  # the stock's packet channel program: its receive's group, its uplink's place
FRAME = 60 / 13000
PINS = {43: 'TXONPA', 45: 'GSM switch', 46: 'DCS switch', 48: 'antenna', 50: 'RF2 supply', 51: 'band', 56: 'strobe'}
GPIO, HIGH = 0xF4300020, 0x200
REST = 20  # frames: a shorter pause of the supply belongs to a change of state
CHANNELS = {8: 'signalling', 9: 'a call', 11: 'packet'}  # the commands that tell whose bursts follow
CGU_CON2, SCCU_SCCTRL = 0xF45000AC, 0xF460002C
CAMPED = 10.0  # the last seconds of a trace: both rest between their paging blocks
CLOCK = 0x20  # from here to 2F, and 1C: the frame's length and place, which move with the cell's timing


class Radio:
    def __init__(self):
        self.setup = []                                  # commands up to the first search
        self.registers = {}                              # last value of each register
        self.programs = collections.OrderedDict()        # kind -> Counter of programs
        self.telegrams = collections.defaultdict(collections.Counter)  # 'channel', 'second', 'gain'
        self.commands = collections.OrderedDict()        # id -> Counter of parameters
        self.ramps = collections.Counter()               # (up, down) at each uplink burst
        self.afc = []
        self.supplies = []                               # the PMIC's values and the second supply up to the first init
        self.pins = {}                                   # the other pins then
        self.rests = collections.Counter()               # (frames since the last window, until the next init)
        self.strobes = collections.Counter()             # first RF initialisations after a rest: RFCON1 written before, or not
        self.bursts = collections.defaultdict(list)      # channel -> frame of each uplink burst
        self.clock = []                                  # (time, the DSP's clock on), with CGU in the trace
        self.sleeps = []                                 # (time, asleep), with SCCU in the trace
        self.stopped = 0                                 # commands to a DSP without its clock
        self.unread = 0                                  # reads from it
        self.end = 0.0
        self._channel = 'signalling'
        self._now = self._window = self._published = 0.0
        self._frame = 0                                  # counted by the programs, a lost interrupt by the time
        self._strobe = False
        self._on = False                                 # the second supply
        self._off = None                                 # when the second supply went off, the last window's end
        self._ram = [0] * 2048
        self._words = [0] * 0x20
        self._first = True
        self._burst = None                               # the ramps of the uplink program in front

    def share(self, states):
        """Percent of the last CAMPED seconds in which STATES, (time, on), were on; None without any."""
        if not states:
            return None
        since, on_for = self.end - CAMPED, 0.0
        for (at, on), (then, _) in zip(states, [*states[1:], (self.end, False)]):
            if on:
                on_for += max(0.0, then - max(at, since))
        return 100 * on_for / CAMPED

    def kind(self, title):
        """What this radio has under a section's title."""
        if title.endswith(' telegrams'):
            return self.telegrams[title.split()[0]]
        if title.startswith('bursts, '):
            return self.bursts[title[8:]]
        if title == 'ramps':
            return {str(ramp): n for ramp, n in self.ramps.items()}
        return self.commands.get(int(title.split()[1]), {}) if title.startswith('command ') else \
            self.programs.get(title, {})


def triggers(ram, w):
    """An event's strobe names and its slot's words."""
    t = w[2] | (w[0] & 0x1FF) << 16 | (w[1] >> 15) << 25
    names, slot, rf, strobe = [], None, t & 0x3F, t >> 6 & 0x1F
    if strobe:
        names.append(STROBES.get(strobe, f'STROBE{strobe}'))
    if RAMP_TRIGGER <= rf:
        names.append(f'ramp{rf - RAMP_TRIGGER & 7}')
    elif rf >= 8:
        at = SLOTS + SLOT_WORDS * (rf - 8)
        slot = tuple(ram[at:at + SLOT_WORDS])
    if t >> 11 & 1:
        names.append('ADC')
    names += [f'T{b - 12}' for b in range(12, 25) if t >> b & 1]
    return names, slot, rf


def windows(ram, bottom, top, enables):
    """{group: [(op, tick, names, slot)]} of the enabled groups of the program in front."""
    out = collections.OrderedDict()
    for i in range(bottom, min(top, 1022), 3):
        w = ram[EVENTS + i:EVENTS + i + 3]
        op, group, tick = w[0] >> 14 & 3, w[0] >> 9 & 31, w[1] & 0x7FFF
        if enables >> group & 1:
            names, slot, rf = ([], None, 0) if op == 3 else triggers(ram, w)
            out.setdefault(group, []).append(('RSCA'[op], tick, names, slot, rf))
    return out


def hexes(slot):
    """A slot's telegram: as many bytes as its control word says; the others can be old."""
    return ''.join(f'{w:02X}' for w in slot[1:2 + (slot[0] >> 4 & 3)])


def program(events, kind, radio):
    """A window's events as text. The telegrams in front of each receive strobe are filed: the first is
    the channel's, the last the gain's; they follow the cell and the level, so the text only names them."""
    roles, waiting = {}, []
    if kind in ('monitor', 'receive', 'SCH', 'FCCH'):
        for i, (op, _, names, slot, _) in enumerate(events):
            if op == 'S' and slot is not None:
                waiting.append(i)
            if STROBED & set(names) and waiting:
                roles.update({k: 'second' for k in waiting} | {waiting[-1]: 'gain', waiting[0]: 'channel'})
                waiting = []
    pmb = any(role == 'second' and hexes(events[i][3]) != HITACHI_AUX for i, role in roles.items())
    out = []
    for i, (op, tick, names, slot, _) in enumerate(events):
        if op == 'A':
            out.append('A')
            continue
        what = '+'.join(names)
        if slot is not None:
            text = hexes(slot)
            if i in roles:
                radio.telegrams[roles[i]][text] += 1
                mode = kind == 'monitor' and roles[i] == 'channel' and not pmb and int(text, 16) >> 22
                text = roles[i] + (f' mode {mode}' if mode else '')
            what = f'<{text}>' + (f'+{what}' if what else '')
        out.append(f'{op}{tick:x} {what}')
    return ' | '.join(out)


def read(path):
    radio = Radio()
    ram, words, bottom, top = radio._ram, radio._words, 0, 0
    with open(path, errors='replace') as log:
        for line in log:
            m = LINE.match(line) if line[0] == '[' else None
            if not m:
                continue
            if m[3] != 'WRITE':
                radio.unread += m[2] == 'DSP' and radio.clock[-1:] != [] and not radio.clock[-1][1]
                continue
            unit, address, value = m[2], int(m[4], 16), int(m[5], 16)
            radio._now = radio.end = float(m[1])
            if unit == 'TPU':
                at = address - TPU
                if at >= 0x1000:
                    ram[(at - 0x1000) // 4 & 2047] = value & 0xFFFF
                elif at == 0x40:
                    bottom = value
                elif at == 0x3C:
                    top = value
                elif at == 0x44:
                    publish(radio, windows(ram, bottom, top, value), value)
                elif at == 0x10:
                    radio._strobe = True
                    radio.registers['TPU+10'] = value
                elif at not in (0x1C, 0xF8, 0xFC, 0xE4, 0xE8, 0xEC, 0xF0, 0xF4) and not CLOCK <= at < 0x30:
                    radio.registers[f'TPU+{at:02X}'] = value
            elif unit == 'CGU' and address == CGU_CON2:
                radio.clock.append((radio._now, value >> 28 & 3 == 2 and value & 7 == 2))
            elif unit == 'SCCU' and address == SCCU_SCCTRL:
                radio.sleeps.append((radio._now, value & 3 == 1))
            elif unit == 'PMIC' and address in (0x08, 0x0B):
                if 'init' not in radio.programs:
                    radio.supplies.append(f'PMIC {address:02X} = {value:02X}')
            elif unit == 'GPIO' and (address - GPIO) // 4 in PINS:
                pin(radio, (address - GPIO) // 4, value)
            elif unit == 'AFC':
                if address & 0xFF == 0x10:
                    radio.afc.append(value)
                else:
                    radio.registers[f'AFC+{address & 0xFF:02X}'] = value
            elif unit == 'DSP':
                at = address - DSP
                radio.stopped += at == 0x1C and radio.clock[-1:] != [] and not radio.clock[-1][1]
                if 0x1000 <= at < 0x1000 + 2 * len(words):
                    words[(at - 0x1000) // 2] = value & 0xFFFF
                elif at == 0x1C and value & 1 and words[5] in COMMANDS:
                    command(radio, words[5], words[6:])
    return radio


def pin(radio, number, value):
    text = f'{PINS[number]} = {value & 0x3FFF:04X}'
    # The stocks' port manager resets a pin to an input before it configures it, and repeats itself.
    if 'init' not in radio.programs and value != 0xC100:
        if number != 50:
            radio.pins[number] = text
        elif text not in radio.supplies[-1:]:
            radio.supplies.append(text)
    if number == 50:
        if value & HIGH:
            radio._off = None if radio._off and radio._now - radio._off[0] < REST * FRAME else radio._off
        elif radio._on and not radio._off:
            radio._off = (radio._now, radio._window)
        radio._on = bool(value & HIGH)


def command(radio, number, params):
    params = tuple(params[:PARAMS.get(number, 6)])
    radio._channel = CHANNELS.get(number, radio._channel)
    if number == 1 and params == SEARCH:
        radio._first = False
    if radio._first and number not in (1, 13, 14):
        radio.setup.append((number, params))
    radio.commands.setdefault(number, collections.Counter())[params] += 1


def in_time(radio, groups):
    """The program in front, as part of a rest of the second supply or of the uplink's pattern."""
    names = [n for events in groups.values() for e in events for n in e[2]]
    since, radio._published = (radio._now - radio._published) / FRAME, radio._now
    if since < 0.3:  # another program for the same frame, in place of the last
        for channel, frames in radio.bursts.items():
            radio.bursts[channel] = [f for f in frames if f != radio._frame]
    else:
        radio._frame += max(1, round(since))
    if any(sum(e[3] is not None for e in events) > 3 and not {'RXON', 'TXON'} & {n for e in events for n in e[2]}
           for events in groups.values()):
        if radio._off:
            since, window = radio._off
            if window and radio._now - since >= REST * FRAME:
                frames = round((since - window) / FRAME)
                radio.rests['at most 1' if frames <= 1 else frames] += 1
            radio._off = None
    elif {'RXON', 'TXON', 'MONON'} & set(names):
        radio._window = radio._now
    radio.bursts[radio._channel] += [radio._frame] * names.count('TXON')


def pattern(frames):
    """A channel's bursts in time, as text."""
    out, used = [], sorted(set(frames))
    if len(used) != len(frames):
        out.append(f'{len(frames) - len(used)} frames with two bursts')
    run = longest = busiest = first = 0
    for i, frame in enumerate(used):
        run = run + 1 if i and frame == used[i - 1] + 1 else 1
        longest = max(longest, run)
        while used[first] <= frame - 26:
            first += 1
        busiest = max(busiest, i - first + 1)
    if used:
        out.append(f'at most {busiest} of 26 frames in a row with a burst')
        out.append(f'at most {longest} bursts without a pause')
    return out


def publish(radio, groups, enables):
    in_time(radio, groups)
    if radio._burst:
        radio.ramps[tuple(tuple(radio._ram[RAMPS + RAMP_RUN * r:RAMPS + RAMP_RUN * (r + 1)])
                          for r in radio._burst)] += 1
        radio._burst = None
    if PACKET_RX in groups or any('TXON' in e[2] and e[1] > PACKET_TX for g in groups.values() for e in g):
        text = ' | '.join(program(events, 'packet', radio) for events in groups.values())
        radio.programs.setdefault('packet frame', collections.Counter())[text] += 1
        ramps = [(e[1], e[4] - RAMP_TRIGGER & 7) for events in groups.values() for e in events if e[4] >= RAMP_TRIGGER]
        radio._burst = [r for _, r in sorted(ramps)]  # they have groups of their own here
        return
    for events in groups.values():
        names = {n for e in events for n in e[2]}
        if 'FRAME' in names or not [e for e in events if e[0] != 'A'] or events[-1][1] == 0x7FF8:
            continue
        kind = next((k for strobe, k in KINDS if strobe in names), None)
        if not kind:
            kind = 'init' if sum(e[3] is not None for e in events) > 3 else 'other'
        if kind == 'init' and not enables >> 15 & 1:  # the first after a rest
            radio.strobes['set before' if radio._strobe else 'not set'] += 1
        if kind == 'FCCH' and 'FCCH' not in radio.programs:
            radio.registers['AFC start'] = radio.afc[-1] if radio.afc else 0
        if kind == 'monitor':
            kind += f' {next(e[1] for e in events if "MONON" in e[2]):x}'
        if kind == 'uplink':
            kind = 'uplink burst' if any('ADC' in e[2] for e in events) else 'uplink access'
            radio._burst = [e[4] - RAMP_TRIGGER & 7 for e in events if e[4] >= RAMP_TRIGGER]
        text = program(events, kind.split()[0], radio)
        radio.programs.setdefault(kind, collections.Counter())[text] += 1
    radio._strobe = False


def name(number):
    return f'{number} {COMMANDS.get(number, "")}'.strip()


def parameters(params):
    return ' '.join(f'{p:04X}' for p in params)


def show(radio):
    print('supplies', ' | '.join(radio.supplies))
    print('pins', ' | '.join(radio.pins.values()))
    print('supply off for a rest, frames after the last window:', dict(radio.rests))
    for channel, frames in radio.bursts.items():
        print(f'bursts, {channel} ({len(frames)}):', '; '.join(pattern(frames)))
    for number, params in radio.setup:
        print('set-up', name(number), parameters(params))
    for kind, programs in radio.programs.items():
        for text, n in programs.most_common():
            print(f'{kind} x{n}: {text}')
    for kind, all_ in radio.telegrams.items():
        print(f'{kind} telegrams: {len(all_)}')
    for number, all_ in radio.commands.items():
        print(name(number), f'{len(all_)} kinds of parameters, {sum(all_.values())} times')


def sections(a, b):
    """(title, {only in a}, {only in b}, how many in both) of everything compared."""
    def diff(title, x, y):
        x, y = set(x), set(y)
        return title, sorted(x - y), sorted(y - x), len(x & y)

    yield diff('supplies', [f'{i}: {v}' for i, v in enumerate(a.supplies)],
               [f'{i}: {v}' for i, v in enumerate(b.supplies)])
    yield diff('rests of the second supply', [str(n) for n in a.rests], [str(n) for n in b.rests])
    yield diff('pins', a.pins.values(), b.pins.values())
    for channel in CHANNELS.values():
        yield diff(f'bursts, {channel}', pattern(a.bursts[channel]), pattern(b.bursts[channel]))
    yield diff('registers', [f'{k} = {v:X}' for k, v in a.registers.items()],
               [f'{k} = {v:X}' for k, v in b.registers.items()])
    yield diff("the strobe's level at the first RF initialisation", a.strobes, b.strobes)
    yield diff('set-up commands', [f'{i}: {name(n)} {parameters(p)}' for i, (n, p) in enumerate(a.setup)],
               [f'{i}: {name(n)} {parameters(p)}' for i, (n, p) in enumerate(b.setup)])
    for kind in list(a.programs) + [k for k in b.programs if k not in a.programs]:
        yield diff(kind, a.programs.get(kind, ()), b.programs.get(kind, ()))
    yield diff('gain telegrams', a.telegrams['gain'], b.telegrams['gain'])
    yield diff('channel telegrams', a.telegrams['channel'], b.telegrams['channel'])
    yield diff('second telegrams', a.telegrams['second'], b.telegrams['second'])
    for number in list(a.commands) + [n for n in b.commands if n not in a.commands]:
        yield diff(f'command {name(number)}', [parameters(p) for p in a.commands.get(number, ())],
                   [parameters(p) for p in b.commands.get(number, ())])
    yield diff('ramps', [str(i) for i in a.ramps], [str(i) for i in b.ramps])


def uncorrected(text, own, others):
    """A ramp equal to one of FW89's but for the top's correction: a top as high as the step before it, or
    the rarer of two that the stock sends itself (one burst in a SACCH period)."""
    ramp = ast.literal_eval(text)
    for o in map(ast.literal_eval, others):
        if len(o) == len(ramp) == 2 and o != ramp and o[0][:16] == ramp[0][:16] and o[1][2:] == ramp[1][2:]:
            return ramp[1][1] == ramp[0][16] and o[1][1] == o[0][16] and \
                (ramp[0][16] == ramp[0][15] or own[text] < own.get(str(o), 0))
    return False


def expected(title, first, text, own, other):
    """Why a difference between a stock (first) and FW89 is one FW89 makes on purpose, or None."""
    if title == 'other' and first and 'T12' in text and 'ADC' in text:
        return "the stock samples battery and temperature with the timing unit; FW89 with the ADC's driver"
    if title.startswith('bursts, ') and not other:
        return 'only one of the two used this channel'
    if title == 'packet frame':
        return "the packet channel: the stock's program has room for several slots, FW89 runs a call's"
    if title == 'monitor 23a0' and first:
        return "the packet channel's serving monitor, a timeslot later than FW89's"
    if title == 'monitor 256' and first:
        return "the packet channel's interference measurement (its ticks: test_l1_sgold_radio)"
    if title.startswith('monitor') and first and not other:
        return ('the camp\'s neighbour monitors: without neighbours the stock measures the serving cell in them, '
                'FW89 leaves them out (their ticks: test_l1_sgold_radio)')
    if title == 'uplink access' and ' | '.join(x for x in text.split(' | ') if x != 'A') in {
            ' | '.join(x for x in o.split(' | ') if x != 'A') for o in other}:
        return 'FW89 puts a timing advance of 0 around the access burst'
    if title == 'other' and not first and re.fullmatch(r'C2e6c <(04|0048B2)>\+RXCLR \| C2e6e RXOFF', text):
        return "the end of a neighbour's search in a call's idle frame, the first search's; no neighbour for the stock"
    if title == 'ramps' and first and uncorrected(text, own, other):
        return "the stock's burst after setting the power level: without the channel's correction"
    if title == 'gain telegrams':
        return 'the gain follows the level'
    if title == 'channel telegrams' and first and own.get(text) == 1:
        return "sent once: the camp's first serving monitor, whose channel the stock has not set yet"
    if title.startswith('command 1 ') and re.fullmatch('0000 00(6F|7[0-9A-D]) 0023', text):
        return "a further search: its threshold is the found FCCH's quality less 7, or 11 lower after none, 6F to 7D"
    if title.startswith('command 1 ') and text == '0001 0073 0021':
        return "a neighbour's search in a call's idle frame (the words of S66v34 and the EL71); no neighbour for the other"
    if title.startswith('command 7 ') and first and text == 'FFFF 0000 0002 0000 0000 0001 0001':
        return "the first BCCH block after a search; FW89 uses the later ones' parameters"
    if title.startswith('command 7 ') and text == 'FFFF 0000 0002 0007 0000 0002 0003':
        return 'the paging block: only one of the two read it, the other was on the packet channel'
    if title.startswith('command 11 ') and first and text == '0000 0000 0000 FFFF FFFF 0000 FFFF 0000 0000':
        return "the USF in the third of the packet channel's slots; FW89's channel has one"
    if title.startswith('command 11 ') and not other:
        return 'only one of the two used the packet channel'
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('traces', nargs='+', metavar='TRACE', help="one to list, or the stock's and FW89's")
    args = parser.parse_args()
    if len(args.traces) == 1:
        show(read(args.traces[0]))
        return 0
    if len(args.traces) != 2:
        parser.error('one trace or two')
    stock, ours = (read(path) for path in args.traces)
    return 1 if report(stock, ours) else 0


def report(stock, ours):
    """Prints the comparison; how many differences nothing explains."""
    unexplained = 0
    for title, only_stock, only_ours, both in sections(stock, ours):
        print(f'{title}: {both} the same, {len(only_stock)} only the stock, {len(only_ours)} only FW89')
        reasons = collections.Counter()
        for first, only, others in (True, only_stock, only_ours), (False, only_ours, only_stock):
            for text in only:
                every = others if title == 'uplink access' else (ours if first else stock).kind(title)
                reason = expected(title, first, text, (stock if first else ours).kind(title), every)
                if reason:
                    reasons[reason] += 1
                    continue
                unexplained += 1
                print(f'  {"stock" if first else "FW89"} only: {text[:700]}')
        for reason, n in reasons.items():
            print(f'  {n} expected: {reason}')
    awake = stock.share(stock.clock), ours.share(ours.clock)
    if None not in awake:
        print(f"DSP's clock on in the last {CAMPED:.0f} s: the stock {awake[0]:.1f} %, FW89 {awake[1]:.1f} %; "
              f'commands to a stopped one: {stock.stopped}, {ours.stopped}; reads from it: {stock.unread}, {ours.unread}')
        # A frame of 4.6 ms more for each block of 471 ms and, at every other one, four for the neighbours
        # (doc/hw/sgold-s66-dsp.md, "The DSP's clock").
        unexplained += ours.stopped + (ours.unread > stock.unread) + (awake[1] > awake[0] + 3)
    else:
        print("DSP's clock: not compared, no CGU in the trace")
    asleep = stock.share(stock.sleeps), ours.share(ours.sleeps)
    if asleep[0]:
        print(f'deep sleep in the last {CAMPED:.0f} s: the stock {asleep[0]:.1f} %, FW89 {asleep[1] or 0:.1f} %')
        # FW89's half-second timers cut its sleeps short (doc/sleep.md, "The SGOLD phones").
        unexplained += (asleep[1] or 0) < asleep[0] - 35
    print(f'{unexplained} differences without a reason')
    return unexplained


if __name__ == '__main__':
    sys.exit(main())
