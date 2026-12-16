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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    args = parser.parse_args()
    out = csv.DictWriter(sys.stdout, FIELDS, lineterminator='\n')
    out.writeheader()
    for path in args.logs:
        with path.open(encoding='utf-8', errors='replace') as f:
            out.writerows(rows(f, path.name))


if __name__ == '__main__':
    main()
