#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read video playback summaries from FW89 dmesg or serial logs as CSV."""
import argparse
import csv
import re
import sys
from pathlib import Path

SUMMARY = re.compile(r'video summary: (end|stop|error) (.+?) (\d+x\d+)@(\d+\.\d+) ')
COUNTS = 'ms segments decoded shown dropped skipped ui copied direct'.split()
TIMING = 'screen audio hz channels key_ms decode_ms late very_late max_late_ms'.split()
FIELDS = ['log', 'line', 'end', 'codec', 'size', 'fps', *COUNTS, 'decoded_fps', 'ui_fps',
          'drop_pct', 'direct_pct', *TIMING]


def fields(text):
    return dict(part.split('=', 1) for part in text.split() if '=' in part)


def ratio(numerator, denominator):
    return f'{numerator / denominator:.2f}' if denominator else ''


def rows(lines, name):
    timing = {}
    for number, line in enumerate(lines, 1):
        # Only associate adjacent lines. Rotation and interleaved console output
        # can lose a measurement. Never attach it to the next clip.
        previous, timing = timing, {}
        if 'video timing: ' in line:
            parsed = fields(line.split('video timing: ', 1)[1])
            if all(k in parsed for k in TIMING):
                timing = {k: parsed[k] for k in TIMING}
        m = SUMMARY.search(line)
        if not m:
            continue
        parsed = fields(line[m.end():])
        if not all(re.fullmatch(r'[0-9]{1,12}', parsed.get(k, '')) for k in COUNTS):
            print(f'{name}:{number}: incomplete playback summary', file=sys.stderr)
            continue
        c = {k: int(parsed[k]) for k in COUNTS}
        end, codec, size, fps = m.groups()
        yield dict(log=name, line=number, end=end, codec=codec, size=size, fps=fps, **c,
                   decoded_fps=ratio(1000 * c['decoded'], c['ms']),
                   ui_fps=ratio(1000 * c['ui'], c['ms']),
                   drop_pct=ratio(100 * c['dropped'], c['decoded']),
                   direct_pct=ratio(100 * c['direct'], c['ui']), **previous)


STAGE_FIELDS = 'n total_us p95_le_us max_us'.split()
CLOCK_FIELDS = ['forward_ms', 'back_ms']
PROFILE_FIELDS = 'read_bytes lag0_us lag1_us lag2_us lag3_us'.split()


def stages(lines, name):
    """One row per stage. Drop a torn group, including across log rotation."""
    group = {}
    profile = timing = None
    for number, line in enumerate(lines, 1):
        if 'video stage: ' in line:
            text = line.split('video stage: ', 1)[1].strip()
            stage = text.split(' ', 1)[0]
            data = fields(text)
            if profile is not None or stage in group:
                group = {}
            profile = timing = None
            if all(data.get(k, '').isdigit() for k in STAGE_FIELDS):
                group[stage] = {k: int(data[k]) for k in STAGE_FIELDS}
        elif 'video h263: ' in line:
            profile = fields(line.split('video h263: ', 1)[1])
            if (profile.get('stages') != str(len(group)) or
                    not all(profile.get(k, '').isdigit() for k in PROFILE_FIELDS)):
                print(f'{name}:{number}: incomplete H.263 profile', file=sys.stderr)
                group = {}
        elif 'video timing: ' in line:
            timing = fields(line.split('video timing: ', 1)[1])
        elif 'video summary: ' in line:
            m = SUMMARY.search(line)
            if m and m[2] == 'H.263' and profile and timing:
                for stage, data in group.items():
                    yield dict(log=name, line=number, size=m[3], fps=m[4],
                               audio=timing.get('audio'), stage=stage, **data,
                               avg_us=ratio(data['total_us'], data['n']),
                               **{k: profile.get(k, '') for k in PROFILE_FIELDS + CLOCK_FIELDS})
            group = {}
            profile = timing = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stages', action='store_true', help='H.263 stage timings in microseconds')
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    columns = (['log', 'line', 'size', 'fps', 'audio', 'stage', *STAGE_FIELDS,
                'avg_us', *PROFILE_FIELDS, *CLOCK_FIELDS] if args.stages else FIELDS)
    out = csv.DictWriter(sys.stdout, columns, lineterminator='\n')
    out.writeheader()
    for path in args.logs:
        with path.open(encoding='utf-8', errors='replace') as f:
            out.writerows((stages if args.stages else rows)(f, path.name))


if __name__ == '__main__':
    main()
