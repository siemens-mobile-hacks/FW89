#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Matched-quality comparison from eval.py's JSON lines: for every sequence and size, each
codec's bit rate and instructions a frame at the PSNR (and SSIM) of MPEG-4 at the recorder's
quantiser (qp 8 at 176x144, 6 at 320x240), interpolated over its quantiser sweep."""
import json
import math
import sys
from collections import defaultdict

GOP = 30
REF_QP = {176: 'qp=8', 320: 'qp=6'}


def interp(points, x):
    """y at x over (x, y) points sorted by x; log-linear in y; None outside the range."""
    pts = sorted(points)
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        if x0 <= x <= x1:
            t = (x - x0) / (x1 - x0) if x1 > x0 else 0
            return math.exp(math.log(y0) + t * (math.log(y1) - math.log(y0)))
    return None


def per_frame(r):
    if r['codec'].endswith('-intra'):
        return r['i_kins']
    return (r['i_kins'] + (GOP - 1) * r['p_kins']) / GOP


def main():
    rows = [json.loads(l) for l in open(sys.argv[1])]
    by = defaultdict(list)
    for r in rows:
        by[(r['w'], r['seq'], r['codec'])].append(r)
    codecs = sorted({r['codec'] for r in rows})
    seqs = ['pattern', 'object', 'pan', 'heldstill', 'akiyo', 'foreman', 'mobile']
    summary = defaultdict(lambda: defaultdict(list))
    for w in (176, 320):
        print(f'\n=== {w}: rate and instructions at MPEG-4 {REF_QP[w]}\'s PSNR, relative to it')
        print(f'{"codec":18}' + ''.join(f'{s:>18}' for s in seqs))
        refs = {}
        for s in seqs:
            ref = [r for r in by[(w, s, 'mpeg4')] if r['opts'][0] == REF_QP[w]][0]
            refs[s] = ref
        print(f'{"mpeg4 ref":18}' + ''.join(
            f'{refs[s]["kbps"]:6.0f}k {refs[s]["psnr"]:4.1f}dB {per_frame(refs[s]) / 1000:4.1f}M'
            for s in seqs))
        for c in codecs:
            cells = []
            for s in seqs:
                ref = refs[s]
                pts = by[(w, s, c)]
                rate = interp([(r['psnr'], r['kbps']) for r in pts], ref['psnr'])
                rate_s = interp([(r['ssim'], r['kbps']) for r in pts], ref['ssim'])
                ins = interp([(r['psnr'], per_frame(r)) for r in pts], ref['psnr'])
                if rate is None:
                    cells.append(f'{"n/a":>18}')
                    continue
                rr, ir = rate / ref['kbps'], ins / per_frame(ref)
                summary[(w, c)]['rate'].append(rr)
                summary[(w, c)]['ins'].append(ir)
                if rate_s:
                    summary[(w, c)]['rate_ssim'].append(rate_s / ref['kbps'])
                cells.append(f'   r{rr:5.2f} s{(rate_s or 0) / ref["kbps"]:5.2f} i{ir:4.1f}')
            print(f'{c:18}' + ''.join(cells))
    print('\n=== geometric means over the sequences (rate at equal PSNR, at equal SSIM, '
          'instructions a frame), relative to MPEG-4')
    for (w, c), d in sorted(summary.items()):
        g = lambda v: math.exp(sum(map(math.log, v)) / len(v)) if v else float('nan')
        print(f'{w} {c:18} rate {g(d["rate"]):5.2f} (n={len(d["rate"])})  rate@ssim '
              f'{g(d["rate_ssim"]):5.2f}  instructions {g(d["ins"]):5.2f}')


main()
