#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare FW89 dsp-bench SD reports individually. A positive gain favors the
right-hand mode. Only normal and pictures runs enter the medians."""

import argparse
import sys
from collections import defaultdict
from pathlib import Path
from statistics import median


# ARM926 pvmp3 and the independent integer synthesis model differ by at
# most one PCM unit on these exact fixtures. See doc/dsp-phone-bench.md.
# A mismatch requires both full reference hashes, never just the filename.
MP3_REFERENCE = {
    'm16': (
        '3402af683d1cc532d85ee9e476f77b1048a0cedb16f2e3171817a0f655037435',
        'b5863b468d55cc25c03f9eb4b069526076d1f264998f1ca345b723931aa71ce8',
    ),
    'm44': (
        'b21425550d75d78c6f7d64c58fea4276203e8044e29ec733ccbe6c45abf6129e',
        '2150735ee49bc2a29c52a00df41dc4b24bb99b402e872dfdbf0820c5d397c407',
    ),
}


def fields(tokens):
    result = {}
    for token in tokens:
        key, sep, value = token.partition('=')
        if not sep or not value or key in result:
            raise ValueError(f'invalid field {token!r}')
        result[key] = value
    return result


def parse(text):
    header, case, done = {}, {}, None
    cases = []
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip():
            continue
        tag, *tokens = line.split()
        if done is not None:
            raise ValueError(f'line {number} after done')
        if tag == 'dsp-bench' and not header and not cases and not case:
            header = fields(tokens)
        elif tag == 'case' and not case:
            case = {'case': fields(tokens)}
        elif tag == 'hash' and case.get('case', {}).get('load') == 'trace':
            case['hash'] = fields(tokens)
        elif tag == 'done' and not case:
            done = int(fields(tokens)['rc'])
        elif tag in ('cpu', 'codec', 'pcm', 'video', 'audio', 'result') and case and tag not in case:
            case[tag] = {k: int(v) for k, v in fields(tokens).items()}
            if tag == 'result':
                cases.append(case)
                case = {}
        elif tag in ('dsp-prof:', 'dsp-time:', 'dsp-max:') and case.get('case', {}).get('load') == 'trace':
            data = {k: int(v) for k, v in fields(tokens).items()}
            if tag == 'dsp-prof:':
                case.setdefault('trace', []).append(data)
            else:
                case.setdefault(tag, {})[data['id']] = data
        else:
            raise ValueError(f'unexpected record at line {number}: {tag}')
    if not header:
        raise ValueError('missing dsp-bench header')
    if case or not cases or done is None:
        raise ValueError('incomplete report (expected result and done)')
    return header, cases, done


def modes(kind, clip, helix=False):
    if helix:
        return 'auto', 'helix'
    return ('arm', 'auto') if kind == 'video' and clip.endswith('16') else ('auto', 'dsp')


def measure(case, helix=False):
    meta, cpu, codec, pcm = (case[k] for k in ('case', 'cpu', 'codec', 'pcm'))
    kind, clip, mode, load = (meta[k] for k in ('kind', 'clip', 'mode', 'load'))
    if kind not in ('idle', 'audio', 'video') or load not in ('normal', 'pictures', 'trace'):
        raise ValueError(f'unknown case {meta}')
    if clip not in (('none',) if kind == 'idle' else ('a16', 'm16', 'a44', 'm44')):
        raise ValueError(f'unknown clip {clip}')
    if mode not in (('auto', 'helix') if helix else ('arm', 'auto', 'dsp')):
        raise ValueError(f'unknown mode {mode}')
    bad = []
    wall, mhz = cpu['wall_us'], cpu['start_mhz']
    if wall <= 0 or wall != cpu['busy_us'] + cpu['idle_us']:
        bad.append('cpu-time')
    if mhz <= 0 or mhz != cpu['end_mhz']:
        bad.append('clock')
    if case['result']['rc']:
        bad.append(f"rc={case['result']['rc']}")
    for row in (cpu, codec, pcm, case.get(kind, {})):
        if any(v < 0 for v in row.values()):
            bad.append('negative-counter')
        if not row.get('valid', 1):
            bad.append('invalid')
    for row, key in [(codec, 'errors'), (pcm, 'underruns'), (pcm, 'starved'), (pcm, 'starved_ms')]:
        if row[key]:
            bad.append(f'{key}={row[key]}')
    if load == 'trace':
        if not case.get('trace'):
            bad.append('missing-trace')
        if kind == 'audio' and 'hash' not in case:
            bad.append('missing-pcm-comparison')
    for trace in case.get('trace', []):
        for key in ('errors', 'timeouts', 'sem_timeouts'):
            if trace[key]:
                bad.append(f"dsp-{trace['id']}-{key}={trace[key]}")
    # Silence includes ordinary drain padding. Underruns count missing blocks.
    metrics = {}
    if load == 'pictures':
        metrics['pictures/s'] = cpu['pictures'] * 1e6 / max(wall, 1)
        if kind == 'idle' and not cpu['pictures']:
            bad.append('idle-worker')
    else:
        metrics['busy-ms/s'] = cpu['busy_us'] * 1000 / max(wall, 1)
    if kind != 'idle' and (not pcm['blocks'] or not pcm['frames']):
        bad.append('no-pcm')
    details = ''
    if kind == 'video':
        v = case[kind]
        if not (v['ended'] == v['sound'] == 1 and v['decoded'] and v['shown'] and v['ui']):
            bad.append('video')
        if not 11000 <= v['ms'] <= 13200 or not 11000000 <= wall <= 17000000:
            bad.append('duration')
        metrics['ui-fps'] = 1000 * v['ui'] / max(v['ms'], 1)
        details = f" ui={v['ui']} drop={v['dropped']} skip={v['skipped']}"
    elif kind == 'audio':
        a = case[kind]
        expected = (16000, 1) if clip.endswith('16') else (44100, 2)
        if (a['hz'], a['channels']) != expected or not a['out_hz']:
            bad.append('format')
        if not (2500 <= a['last_ms'] <= 3600 and 2500 <= a['duration_ms'] <= 3600
                and 2500000 <= wall <= 6000000):
            bad.append('duration')
        details = f" route={a['route']} volume={a['volume']} out-hz={a['out_hz']}"
    elif not 2500000 <= wall <= 4000000:
        bad.append('duration')

    if 'hash' in case:
        h = case['hash']
        pair = h['arm'], h['dsp']
        exact = pair[0] == pair[1] and h['equal'] == '1' and len(pair[0]) == 64
        model = MP3_REFERENCE.get(clip) == pair and h['equal'] == '0'
        if model:
            details += ' verified-mp3-rounding'
        if not (exact or model) or int(h['work']) <= 0:
            bad.append('pcm-compare')
        details += f" pcm-equal={h['equal']} hash-work={h['work']} hash-fallback={h['fallback']}"
    work = {k: codec[k] for k in ('fir', 'mp3', 'aac', 'fft') if codec[k]}
    fallback = {k: codec[k + '_fallback'] for k in ('fir', 'mp3', 'aac') if codec[k + '_fallback']}
    if mode == 'arm' and work:
        bad.append('unexpected-offload')
    if helix:
        count = codec.get('helix', 0)
        if codec.get('helix_errors', 0):
            bad.append('helix-errors')
        if (mode == 'helix') != bool(count) or any(k in work for k in ('aac', 'mp3', 'fft')):
            bad.append('decoder-selection')
        details += f' helix-frames={count}'
    elif kind != 'idle' and mode == modes(kind, clip)[1]:
        target = ('fir',) if mode == 'auto' else ('aac', 'fft') if clip.startswith('a') else ('mp3',)
        if not any(k in work for k in target):
            bad.append('no-target-work')
    activity = ','.join(f'{k}={n}' for k, n in work.items()) or 'no-offload'
    if fallback:
        activity += ' fallback=' + ','.join(f'{k}:{n}' for k, n in fallback.items())
        if work:
            activity += ' mixed'
    details += f" {activity} silence={pcm['silence']}"
    if 'ring_min_ms' in pcm:
        details += f" ring-min-ms={pcm['ring_min_ms']}"
    return (kind, clip, load, mode), mhz, metrics, details, bad


def summarize(text):
    header, cases, done = parse(text)
    helix = header.get('suite') in ('helix', 'helix-audio', 'helix-video')
    rows = [measure(c, helix) for c in cases]
    output = [' '.join(f'{k}={v}' for k, v in header.items()) + f' done={done}']
    idle = defaultdict(list)
    for (kind, _, load, _), mhz, metrics, _, bad in rows:
        if kind == 'idle' and load == 'pictures' and not bad:
            idle[mhz].append(metrics['pictures/s'])
    groups = defaultdict(lambda: defaultdict(list))
    failed = bool(done)
    failed_pcm = {row[0][:2] for row in rows if 'pcm-compare' in row[-1] or
                  'missing-pcm-comparison' in row[-1]}
    for case, (key, mhz, metrics, details, bad) in zip(cases, rows):
        kind, clip, load, mode = key
        if load == 'pictures':
            if idle[mhz]:
                metrics['%idle'] = 100 * metrics['pictures/s'] / median(idle[mhz])
            else:
                bad.append('missing-idle-clock')
        status = 'FAIL ' + ','.join(bad) if bad else 'OK'
        failed |= bool(bad)
        numbers = ' '.join(f'{k}={v:.2f}' for k, v in metrics.items())
        output.append(f'{kind} {clip} {load} {mode} {mhz}MHz {numbers}{details} {status}')
        for trace in case.get('trace', []):
            cmd = trace['id']
            times = case.get('dsp-time:', {}).get(cmd, {})
            maxima = case.get('dsp-max:', {}).get(cmd, {})
            counts = ' '.join(f'{k}={trace[k]}' for k in
                              ('threads', 'irq', 'chain', 'miss', 'retries', 'spins', 'loops') if k in trace)
            intervals = ' '.join(f'{k}_us={times[k]}' for k in
                                 ('prep', 'sem', 'resume', 'spin', 'tx', 'rx') if k in times)
            output.append(f"  command {cmd} {counts} {intervals} max_sem_us={maxima.get('sem', '-')}")
        if load != 'trace' and kind != 'idle':
            a = case.get('audio', {})
            setting = (mhz, a.get('out_hz'), a.get('route'), a.get('volume'))
            fallback = any(v for k, v in case['codec'].items() if k.endswith('_fallback'))
            groups[kind, clip, load][mode].append((setting, metrics, bad, fallback))

    for (kind, clip, load), group in groups.items():
        left, right = modes(kind, clip, helix)
        title = f'{kind} {clip} {load} {left} -> {right}'
        a, b = group[left], group[right]
        if not a or len(a) != len(b) or len({r[0] for r in a + b}) != 1:
            output.append(title + ' UNPAIRED (counts, clock or output settings)')
            failed = True
        elif done or (kind, clip) in failed_pcm or any(r[2] for r in a + b):
            output.append(title + ' EXCLUDED')
        else:
            if any(r[3] for r in a + b):
                title += ' (includes fallback)'
            for key in a[0][1]:
                x, y = (median(r[1][key] for r in side) for side in (a, b))
                delta = (y - x) * (-1 if key == 'busy-ms/s' else 1)
                output.append(f'{title} n={len(a)} median {key}={x:.2f} -> {y:.2f} gain={delta:+.2f}')
    return output, failed


def self_test():
    def case(kind, mode, load, work):
        clip = 'none' if kind == 'idle' else 'a16'
        extra = ''
        wall = 3000000
        if kind == 'video':
            wall = 12000000
            extra = 'video ms=12000 decoded=300 shown=280 ui=240 dropped=20 skipped=0 ended=1 sound=1\n'
        elif kind == 'audio':
            extra = 'audio last_ms=3000 duration_ms=3072 hz=16000 channels=1 out_hz=32000 route=1 volume=2\n'
        return (f'case kind={kind} clip={clip} load={load} mode={mode}\n'
                f'cpu wall_us={wall} idle_us=0 busy_us={wall} start_mhz=208 end_mhz=208 pictures=30\n'
                f'codec fir={work} fir_fallback={work} mp3=0 mp3_fallback=0 aac=0 fft=0 aac_fallback=0 errors=0\n'
                f'pcm blocks=30 underruns=0 silence=2 starved=0 starved_ms=0 frames=96000\n'
                f'{extra}result rc=0\n')

    text = ('dsp-bench board=s75 suite=quick\n' + case('idle', 'auto', 'pictures', 0)
            + case('video', 'arm', 'pictures', 0) + case('video', 'auto', 'pictures', 1)
            + case('video', 'auto', 'trace', 1).replace(
                'result rc=', 'dsp-prof: id=57 errors=0 timeouts=0 sem_timeouts=0\nresult rc=')
            + 'done rc=0\n')
    lines, failed = summarize(text)
    assert not failed and 'mixed' in lines[3] and 'ui-fps=20.00' in lines[3]
    assert '%idle=25.00' in lines[3] and not any('trace' in l and 'gain=' in l for l in lines)
    audio = ('dsp-bench board=s75 suite=audio\n' + case('audio', 'auto', 'normal', 0)
             + case('audio', 'dsp', 'normal', 0).replace('aac=0', 'aac=47').replace(
                 'aac_fallback=0', 'aac_fallback=3') + 'done rc=0\n')
    lines, failed = summarize(audio)
    assert not failed and 'mixed' in lines[2] and 'busy-ms/s=' in lines[-1]
    probe = case('audio', 'dsp', 'trace', 0).replace('aac=0', 'aac=47').replace(
        'result rc=', 'dsp-prof: id=56 errors=0 timeouts=0 sem_timeouts=0\n'
        + 'hash arm=' + 'a' * 64 + ' dsp=' + 'a' * 64 + ' equal=1 work=47 fallback=0\nresult rc=')
    checked = audio.replace('done rc=0', probe + 'done rc=0')
    assert not summarize(checked)[1]
    lines, failed = summarize(checked.replace('dsp=aaa', 'dsp=bbb'))
    assert failed and 'EXCLUDED' in lines[-1]
    a, b = MP3_REFERENCE['m16']
    verified = checked.replace('a16', 'm16').replace('id=56', 'id=55')
    verified = verified.replace('mp3', 'other').replace('aac', 'mp3').replace('other', 'aac')
    verified = verified.replace(
        'arm=' + 'a' * 64 + ' dsp=' + 'a' * 64 + ' equal=1', f'arm={a} dsp={b} equal=0')
    assert not summarize(verified)[1]
    assert summarize(verified.replace(b, '0' * 64))[1]
    assert summarize(verified.replace(a, '0' * 64))[1]
    hx = audio.replace('suite=audio', 'suite=helix-audio').replace('mode=dsp', 'mode=helix')
    hx = hx.replace('aac=47', 'aac=0 helix=48 helix_errors=0')
    lines, failed = summarize(hx)
    assert not failed and 'auto -> helix' in lines[-1]
    assert summarize(hx.replace('helix=48', 'helix=0'))[1]
    assert summarize(hx.replace('helix_errors=0', 'helix_errors=1'))[1]
    assert summarize(audio.replace('aac=47', 'aac=0'))[1]
    assert summarize(audio.replace('route=1', 'route=2', 1))[1]
    assert summarize(audio.replace('duration_ms=3072', 'duration_ms=100'))[1]
    assert summarize(audio.replace('frames=96000', 'frames=0'))[1]
    assert summarize(audio.replace('208', '104', 2))[1]
    trace = 'dsp-prof: id=58 errors=1 timeouts=0 sem_timeouts=0\n'
    assert summarize(text.replace('result rc=0\ndone', trace + 'result rc=0\ndone'))[1]
    for key in ('underruns', 'starved', 'starved_ms', 'errors'):
        assert summarize(text.replace(key + '=0', key + '=1'))[1]
    for old, new in [('end_mhz=208', 'end_mhz=104'), ('fir=1', 'fir=0'), ('ended=1', 'ended=0'),
                     ('ms=12000', 'ms=8000'), ('result rc=0', 'result rc=-1'), ('done rc=0', 'done rc=-1')]:
        assert summarize(text.replace(old, new))[1]
    try:
        parse(text.split('done')[0])
    except ValueError:
        pass
    else:
        raise AssertionError('accepted truncated report')
    print('dsp_profile_report self-test passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--self-test', action='store_true')
    parser.add_argument('reports', type=Path, nargs='*')
    args = parser.parse_args()
    if args.self_test:
        self_test()
    elif not args.reports:
        parser.error('supply a dsp-bench report or --self-test')
    failed = False
    for path in args.reports:
        print(path)
        try:
            lines, invalid = summarize(path.read_text(encoding='utf-8-sig'))
            print(*lines, sep='\n')
            failed |= invalid
        except (OSError, ValueError, KeyError) as error:
            print(f'{path}: invalid report ({error})', file=sys.stderr)
            failed = True
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
