#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""J2ME games end to end in the emulator (doc/java.md, "Games"), against an earlier run.

The games are not FW89's (third-party copyrights): the corpus is a list of jar paths outside
the tree, and the reference is an earlier run's results.csv (java_corpus.py run), both in
tmp/java-corpus/ by default. Without a corpus the test is skipped (exit 77); scripts/check.sh
does not run it.

Each jar of the list runs from the card of a debug image (java_corpus.py run: screenshots at
3, 10 and 20 s with keys between, closed from the switcher) and is classified again. A jar
that drew and answered or animated in the reference and now fails, hangs or stops the phone
is a regression; one that does better is reported. The summary counts every category.

  test/emu/java_games_test.py --board el71 [--list FILE] [--reference results.csv]
      [--shards N] [--no-build]
"""

import argparse
import csv
import subprocess
import sys
from collections import Counter
from pathlib import Path

from java_corpus import excluded, jar_list

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
OUT = ROOT / 'tmp/java-corpus'
SKIP = 77
WORKING = ('draws+responds', 'draws+animates')
BROKEN = ('exception', 'stuck', 'out of memory', 'vm fatal', 'phone crash')


def read(path):
    with open(path, newline='') as f:
        return {r['sha256']: r for r in csv.DictReader(f) if not excluded(r['path'], r['name'])}


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--list', default=str(OUT / 'games.txt'), help='jar paths, one a line')
    p.add_argument('--reference', default=str(OUT / 'games-reference.csv'))
    p.add_argument('--out', default=str(OUT / 'games-run'))
    p.add_argument('--shards', type=int, default=4, help='emulators in parallel')
    p.add_argument('--no-build', action='store_true', help='reuse the corpus flash image')
    a = p.parse_args()

    lst = Path(a.list)
    jars = jar_list(lst) if lst.exists() else []
    jars = [j for j in jars if Path(j).exists()]
    if not jars:
        print(f'SKIP java_games: no corpus ({lst} lists no eligible jar that exists)')
        sys.exit(SKIP)
    out = Path(a.out)
    for old in out.glob('s*/results.csv'):
        old.unlink()
    if not a.no_build:
        # One flash for every shard, made before they start.
        r = subprocess.run([PY, 'test/emu/java_corpus.py', 'run', '/dev/null', '--board',
                            a.board, '--out', out / 'build'], cwd=ROOT)
        if r.returncode != 0:
            sys.exit('FAIL java_games: the image')
    procs = [subprocess.Popen([PY, 'test/emu/java_corpus.py', 'run', lst, '--board', a.board,
                               '--no-build', '--name', f'jc-games-{a.board}-{k}', '--shard',
                               f'{k}/{a.shards}', '--out', out / f's{k}'], cwd=ROOT,
                              stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
             for k in range(a.shards)]
    for pr in procs:
        pr.wait()
    now = {}
    for f in sorted(out.glob('s*/results.csv')):
        now.update(read(f))
    ref = read(a.reference) if Path(a.reference).exists() else {}
    counts = Counter(r['category'] for r in now.values())
    print('java_games: ' + ', '.join(f'{c} {n}' for c, n in counts.most_common()))
    worse, better = [], []
    for sha, r in sorted(now.items(), key=lambda kv: kv[1]['name']):
        before = ref.get(sha, {}).get('category')
        if before in WORKING and r['category'] in BROKEN:
            worse.append(r)
            print(f'FAIL {r["name"]} ({sha[:12]}): {before} -> {r["category"]} {r["detail"]}')
        elif before and before not in WORKING and r['category'] in WORKING:
            better.append(r)
            print(f'better {r["name"]} ({sha[:12]}): {before} -> {r["category"]}')
    missing = len(jars) - len(now)
    if missing:
        print(f'FAIL java_games: {missing} jars have no result')
    print(f'{"PASS" if not worse and not missing else "FAIL"} {a.board}: java_games '
          f'({len(now)} jars, {len(worse)} worse, {len(better)} better)')
    sys.exit(1 if worse or missing else 0)


if __name__ == '__main__':
    main()
