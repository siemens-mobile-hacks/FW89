#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs codecbench (ARM926 build under qemu-arm with the markcount plugin) over the sequences
and configurations, decodes each stream with FFmpeg, and writes one JSON line per run: bytes
(I and P), Y PSNR, SSIM (FFmpeg's, all planes) and guest instructions per I and P frame.
  eval.py WORK OUT.jsonl [SEQ,...] [CONFIG,...]"""
import json
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

RC = Path(sys.argv[1]).resolve()
N, GOP = 45, 30
FMT = {'m4v': ['-f', 'm4v'], 'h264': ['-f', 'h264'], 'pvavc': ['-f', 'h264'], 'vp8': ['-f', 'ivf']}


def configs():
    out = []
    for qp in (4, 5, 6, 8, 10, 12):
        out.append(('m4v', 'mpeg4', GOP, [f'qp={qp}']))
        out.append(('m4v', 'mpeg4-zeromv', GOP, [f'qp={qp}', 'range=0', 'hpel=0']))
    for qp in (24, 26, 28, 30, 32, 34, 36):
        out.append(('h264', 'minih264e', GOP, [f'qp={qp}', 'speed=10']))
        out.append(('h264', 'minih264e-intra', 1, [f'qp={qp}', 'speed=10']))
        out.append(('pvavc', 'pvavc', GOP, [f'qp={qp}']))
        out.append(('pvavc', 'pvavc-nodeblock', GOP, [f'qp={qp}', 'deblock=0']))
        out.append(('pvavc', 'pvavc-zeromv', GOP, [f'qp={qp}', 'range=0']))
        out.append(('pvavc', 'pvavc-qpel', GOP, [f'qp={qp}', 'subpel=1']))
        out.append(('pvavc', 'pvavc-intra', 1, [f'qp={qp}']))
    for q in (8, 12, 16, 20, 24, 28, 32, 40):
        out.append(('vp8', 'vp8-rt16', GOP, [f'q={q}', 'cpu=16']))
        out.append(('vp8', 'vp8-rt8', GOP, [f'q={q}', 'cpu=8']))
    return out


def run(seq, w, h, codec, name, gop, opts, outdir):
    tag = f'{seq}{w}-{name}-' + '-'.join(o.replace('=', '') for o in opts)
    stream = outdir / f'{tag}.bin'
    r = subprocess.run([RC / 'qemu-build/qemu-arm', '-cpu', 'arm926', '-plugin', RC / 'markcount.so',
                        RC / 'codecbench-arm', codec, str(w), str(h), str(N), str(gop),
                        RC / f'seq/{seq}{w}.yuv', stream, *opts],
                       capture_output=True, text=True, timeout=3600)
    if r.returncode:
        return {'tag': tag, 'error': r.stderr[-300:]}
    marks = [int(m.group(2)) for m in re.finditer(r'MARK (\d+) (\d+)', r.stderr)]
    ins = [marks[2 * i + 1] - marks[2 * i] for i in range(len(marks) // 2)]
    frames = [l.split() for l in r.stdout.splitlines() if l.startswith('frame ')]
    tot = r.stdout.splitlines()[-1].split()
    kinds = [f[2] for f in frames]
    size = [int(f[3]) for f in frames]
    dec = outdir / f'{tag}.yuv'
    subprocess.run(['ffmpeg', '-v', 'error', '-y', *FMT[codec], '-i', stream, '-fps_mode',
                    'passthrough', '-f', 'rawvideo', '-pix_fmt', 'yuv420p', dec], check=True)
    fs = w * h * 3 // 2
    import numpy as np
    a = np.fromfile(RC / f'seq/{seq}{w}.yuv', np.uint8).reshape(-1, fs)[:N]
    b = np.fromfile(dec, np.uint8).reshape(-1, fs)
    ok = len(b) == len(a)
    mse = ((a[:len(b), :w * h].astype(float) - b[:, :w * h]) ** 2).mean()
    s = subprocess.run(['ffmpeg', '-v', 'info', '-s', f'{w}x{h}', '-pix_fmt', 'yuv420p', '-f',
                        'rawvideo', '-i', dec, '-s', f'{w}x{h}', '-pix_fmt', 'yuv420p', '-f',
                        'rawvideo', '-i', RC / f'seq/{seq}{w}.yuv', '-lavfi', 'ssim', '-f', 'null',
                        '-'], capture_output=True, text=True)
    m = re.search(r'All:([0-9.]+)', s.stderr)
    dec.unlink()
    stream.unlink()
    isz = [x for x, k in zip(size, kinds) if k == 'I']
    psz = [x for x, k in zip(size, kinds) if k == 'P']
    iin = [x for x, k in zip(ins, kinds) if k == 'I']
    pin = [x for x, k in zip(ins, kinds) if k == 'P']
    return {'tag': tag, 'seq': seq, 'w': w, 'h': h, 'codec': name, 'opts': opts, 'frames': len(b),
            'decoded_all': ok, 'bytes': sum(size), 'kbps': sum(size) * 8 * 15 / len(size) / 1000,
            'i_bytes': sum(isz) / max(1, len(isz)), 'p_bytes': sum(psz) / max(1, len(psz)),
            'psnr': 10 * np.log10(255 ** 2 / mse) if mse else 99,
            'ssim': float(m.group(1)) if m else None,
            'i_kins': sum(iin) / max(1, len(iin)) / 1000, 'p_kins': sum(pin) / max(1, len(pin)) / 1000,
            'heap': int(tot[7]), 'peak': int(tot[9])}


def main():
    seqs = sys.argv[3].split(',') if len(sys.argv) > 3 else [
        'pattern', 'object', 'pan', 'heldstill', 'akiyo', 'foreman', 'mobile']
    only = sys.argv[4].split(',') if len(sys.argv) > 4 else None
    outdir = RC / 'out'
    outdir.mkdir(exist_ok=True)
    jobs = [(s, w, h, *c, outdir) for w, h in ((176, 144), (320, 240)) for s in seqs
            for c in configs() if not only or c[1] in only]
    with open(sys.argv[2], 'a') as log, ThreadPoolExecutor(24) as ex:
        for res in ex.map(lambda j: run(*j), jobs):
            log.write(json.dumps(res) + '\n')
            log.flush()


main()
