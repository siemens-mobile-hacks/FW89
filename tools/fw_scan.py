#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Identify Siemens fullflashes: model, software version, bootcore, audio script, DSP stream.

  tools/fw_scan.py scan PATH... [--ref FULLFLASH] [--jobs N] [--json OUT] [--paths]
  tools/fw_scan.py summary SCAN.json

`scan` walks files and directories (read-only, memory-mapped) and prints one line per file. Files
are named by the first 8 hex digits of their SHA-256 unless --paths is given: the owner's file
names carry phone identifiers and must not reach the repository. `summary` groups a --json scan
by model and version and says whether the dumps of one version agree on the script and the stream.

Where the fields come from (doc/hw/firmware-versions.md):
- bootcore name at 0x870 or 0xC70 and version at 0x200 or 0x1200 (followed by "LS"), as
  tools/fw89img's readBootcore() and hal/src/board/board_detect.c read them;
- the firmware's model record: the model (16 bytes) just before the vendor at 0x8FC80 (SGOLD,
  SGOLD2) or 0x7FF80 (E-GOLD), the version byte 0x30 before the vendor (read as hex: 0x45 = v45);
- the audio script(s) as tools/audio_scripts.py finds them, hashed over the table's length;
- the mask 0801 DSP startup stream: a chain of PLOAD/DLOAD records from a 256-word PLOAD to P:0000
  up to a BRANCH, hashed as boards' `[dsp] stream_sha256` (the records as stored, BRANCH included);
- the interpreter (EL71v45 A0510B00-A05123BD, up to get_selector_value) and executor (A04B33E0-A04B383B) of the --ref
  flash, located in the file by exact 16-byte pieces free of BL halves: the share of the pieces
  found near that place (literal pools and moved code lower it a little; other code a lot).

Nothing this tool prints is Siemens data apart from addresses, versions and hashes.
"""
import argparse
import collections
import hashlib
import json
import mmap
import os
import re
import struct
import sys
import time
from multiprocessing import Pool
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio_scripts  # noqa: E402

FLASH_BASE = 0xA0000000
FBK_MAGIC = b'FBK\x00'
FBK_HEADER = 16
MIN_SIZE = 1 << 20

BOOTCORE_NAME_AT = (0x870, 0xC70)
BOOTCORE_VERSION_AT = (0x200, 0x1200)
RECORD_AT = (0x8FC80, 0x7FF80)
VENDORS = (b'SIEMENS\x00', b'BENQ-SIEMENS\x00')

# The bsp's board files (pmb887x-emu bsp lib/data/board/siemens-*.toml, the base each includes).
SGOLD2 = {'C81', 'CL61', 'E71', 'EL71', 'M72', 'M81', 'S68', 'S75', 'SL75'}
SGOLD = {'C65', 'C72', 'C75', 'CF75', 'CX65', 'CX70', 'CX75', 'M65', 'M75', 'ME75', 'S65', 'S66',
	'SK65', 'SL65'}

INTERPRETER = (0xA0510B00, 0xA05123BE)
EXECUTOR = (0xA04B33E0, 0xA04B383C)
SCRIPT_NAMES = (b'ASetAmpG', b'CallSubC', b'DConfJTab', b'ExtLSMic')

STREAM_START = re.compile(rb'\x00\x00\x00\x00\x00\x01')
PLOAD, DLOAD, BRANCH = 0, 1, 2
STREAM_MAX_WORDS = 0x1000
STREAM_MAX_RECORDS = 256
STREAM_0801_MIN_PLOAD = 4000


def flash_view(path):
	"""(mmap, offset of flash byte 0, flash size): FBK backups carry a 16-byte header."""
	fh = open(path, 'rb')
	try:
		m = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ)
	except ValueError:
		fh.close()
		return None, 0, 0
	fh.close()
	skip = FBK_HEADER if m[:4] == FBK_MAGIC else 0
	return m, skip, len(m) - skip


def bootcore(d):
	name = version = None
	for at in BOOTCORE_NAME_AT:
		raw = d[at:at + 8]
		if re.fullmatch(rb'BC[0-9A-Z]{2,6}\x00*', raw):
			name = raw.rstrip(b'\x00').decode()
			break
	for at in BOOTCORE_VERSION_AT:
		if d[at + 2:at + 4] == b'LS':
			version = struct.unpack_from('<H', d, at)[0]
			break
	return name, version


def printable(raw):
	s = raw.split(b'\x00')[0]
	return s.decode() if s and all(32 < c < 127 for c in s) else None


def model_record(d):
	"""(model, version, language, record address) from the firmware's model record."""
	for at in RECORD_AT:
		if len(d) >= at + 16 and d[at:at + 16].startswith(VENDORS):
			model = printable(d[at - 16:at])
			if model:
				return (model, '%02X' % d[at - 0x30], printable(d[at - 0x20:at - 0x10]),
					FLASH_BASE + at - 16)
	return None, None, None, None


def family(model, boot):
	if model in SGOLD2:
		return 'SGOLD2'
	if model in SGOLD:
		return 'SGOLD'
	if boot == 'BC65':
		return 'SGOLD'
	if boot in ('BC75', 'BC85'):
		return 'SGOLD2'
	return None


def streams(d):
	"""Every mask 0801 startup stream as FW89 searches for it (platform/dsp/stream.c): records from
	a PLOAD to P:0000 up to a BRANCH. The 0800 stream starts elsewhere and is much shorter (doc/hw/
	dsp-boot.md), so a chain under STREAM_0801_MIN_PLOAD program words is not one.
	(address, bytes, PLOAD words, DLOAD words, sha256)."""
	out = []
	for m in STREAM_START.finditer(d):
		at = m.start()
		if at % 2:
			continue
		p, pload, dload = at, 0, 0
		for _ in range(STREAM_MAX_RECORDS):
			if p + 4 > len(d):
				break
			kind, dest = struct.unpack_from('<HH', d, p)
			if kind == BRANCH:
				if pload >= STREAM_0801_MIN_PLOAD:
					data = d[at:p + 4]
					out.append((FLASH_BASE + at, len(data), pload, dload,
						hashlib.sha256(data).hexdigest()))
				break
			if kind not in (PLOAD, DLOAD) or p + 6 > len(d):
				break
			n = struct.unpack_from('<H', d, p + 4)[0]
			if n == 0 or n > STREAM_MAX_WORDS or dest + n > 0x10000:
				break
			if kind == PLOAD:
				pload += n
			else:
				dload += n
			p += 6 + 2 * n
	return out


def scripts(d):
	out = []
	try:
		found = audio_scripts.find_scripts(d)
	except (audio_scripts.ScriptError, struct.error):
		return out
	for s in found:
		h = s.header
		data = d[s.offset:s.offset + 2 * s.length]
		out.append({'address': FLASH_BASE + s.offset, 'words': s.length, 'version': h[0],
			'hwid': h[1], 'table': s.table_offset >= 0,
			'sha256': hashlib.sha256(data).hexdigest()})
	return out


# --- the interpreter compared with a reference flash ----------------------------------------

PIECE = 16
BLOCK = 128
WINDOW = 0x10000
VOTE_STEP = 8


def is_bl_half(h):
	return h >> 11 in (0x1D, 0x1E, 0x1F)


def pool_words(a, lo):
	"""Offsets (from lo) of the halfwords that the reference's Thumb `ldr rd, [pc, #i]` read."""
	out = set()
	for i, h in enumerate(a):
		if h & 0xF800 == 0x4800:
			at = ((lo + 2 * i + 4) & ~3) + (h & 0xFF) * 4 - lo
			out.update((at, at + 2))
	return out


def code_pieces(ref, lo, hi):
	"""Pieces of the reference code at lo..hi without BL halves: (offset in range, bytes)."""
	out = []
	for p in range(lo, hi - PIECE, PIECE):
		hw = struct.unpack_from('<%dH' % (PIECE // 2), ref, p)
		if not any(is_bl_half(h) for h in hw) and len(set(hw)) > 4:
			out.append((p - lo, ref[p:p + PIECE]))
	return out


def find_once(d, piece, a, b):
	at = d.find(piece, a, b)
	return at if at >= 0 and d.find(piece, at + 1, b) < 0 else -1


def compare_code(d, ref, rng):
	"""(address of the range in d, share of its halfwords that match) or None.

	The range is placed by votes of exact 16-byte pieces, then each 128-byte block is aligned on
	its own (moved functions). A halfword matches when it is equal or both are halves of a BL;
	the reference's literal-pool words are left out. Code that differs only in branch offsets and
	literal pools (doc/hw/audio-scripts.md fact 5) gives 100%."""
	lo, hi = rng[0] - FLASH_BASE, rng[1] - FLASH_BASE
	n = (hi - lo) // 2
	a = struct.unpack_from('<%dH' % n, ref, lo)
	pool = pool_words(a, lo)
	pieces = [(rel, piece) for rel, piece in code_pieces(ref, lo, hi)
		if not any(rel + k in pool for k in range(0, PIECE, 2))]
	votes = collections.Counter()
	for rel, piece in pieces[::VOTE_STEP]:
		at = find_once(d, piece, 0, len(d))
		if at >= 0:
			votes[at - rel] += 1
	if not votes:
		return None
	start = votes.most_common(1)[0][0]
	wa, wb = max(0, start - WINDOW), min(len(d), start + (hi - lo) + WINDOW)
	block_delta = {}
	for rel, piece in pieces:
		at = find_once(d, piece, wa, wb)
		if at >= 0:
			block_delta.setdefault(rel // BLOCK, collections.Counter())[at - rel] += 1
	delta, same, counted = start, 0, 0
	for i, x in enumerate(a):
		rel = 2 * i
		if rel % BLOCK == 0 and rel // BLOCK in block_delta:
			delta = block_delta[rel // BLOCK].most_common(1)[0][0]
		if rel in pool:
			continue
		counted += 1
		at = delta + rel
		if 0 <= at < len(d) - 1:
			y = d[at] | d[at + 1] << 8
			same += x == y or (is_bl_half(x) and is_bl_half(y))
	return FLASH_BASE + start, same / counted


# --- scanning ---------------------------------------------------------------------------------

REF = None


def init_worker(ref_path):
	global REF
	REF = None
	if ref_path:
		m, skip, size = flash_view(ref_path)
		if m is not None:
			REF = m[skip:]
			m.close()


def file_sha(m):
	h = hashlib.sha256()
	for p in range(0, len(m), 1 << 24):
		h.update(m[p:p + (1 << 24)])
	return h.hexdigest()


def scan_file(path):
	t0 = time.monotonic()
	r = {'path': path, 'size': os.path.getsize(path)}
	m, skip, size = flash_view(path)
	if m is None:
		r['kind'] = 'empty'
		return r
	try:
		r['sha256'] = file_sha(m)
		r['fbk'] = bool(skip)
		r['flash_size'] = size
		d = m[skip:]
		r['bootcore'], r['bootcore_version'] = bootcore(d)
		r['model'], r['sw'], r['lang'], r['record'] = model_record(d)
		r['family'] = family(r['model'], r['bootcore'])
		r['scripts'] = scripts(d)
		r['streams'] = [dict(zip(('address', 'bytes', 'pload', 'dload', 'sha256'), s))
			for s in streams(d)]
		r['names'] = all(d.find(n) >= 0 for n in SCRIPT_NAMES)
		if REF is not None and r['names']:
			r['interpreter'] = compare_code(d, REF, INTERPRETER)
			r['executor'] = compare_code(d, REF, EXECUTOR)
		r['kind'] = classify(r)
	finally:
		m.close()
	r['seconds'] = round(time.monotonic() - t0, 1)
	return r


def classify(r):
	if r['flash_size'] < MIN_SIZE:
		return 'not a flash'
	if not r['model']:
		if all(r[k] is None for k in ('bootcore',)):
			return 'unidentified'
		return 'no firmware record'
	if r['family'] is None:
		return 'E-GOLD or other'
	if r['family'] == 'SGOLD2' and r['bootcore'] == 'BC75' and r['model'] in ('EL71', 'E71', 'CL61',
			'M72', 'S68'):
		return 'firmware of another bootcore'
	return r['family']


def walk(paths):
	for p in paths:
		if os.path.isdir(p):
			for root, _, files in os.walk(p):
				for f in sorted(files):
					q = os.path.join(root, f)
					if os.path.isfile(q) and os.path.getsize(q) >= MIN_SIZE:
						yield q
		elif os.path.isfile(p):
			yield p


def short(h):
	return (h or '')[:8]


def fmt(r, paths):
	who = r['path'] if paths else short(r.get('sha256'))
	if r.get('kind') in ('empty', 'not a flash'):
		return '%s %s' % (who, r.get('kind'))
	sw = 'v' + r['sw'] if r.get('sw') else '-'
	bc = '%s/%s' % (r['bootcore'] or '-', '%04X' % r['bootcore_version']
		if r['bootcore_version'] is not None else '-')
	sc = ' '.join('%08X:%dw:v%X:hw%X:%s%s' % (s['address'], s['words'], s['version'], s['hwid'],
		short(s['sha256']), '' if s['table'] else '(no table)') for s in r['scripts']) or 'none'
	st = ' '.join('%08X:%s' % (s['address'], short(s['sha256']))
		for s in r['streams']) or 'none'
	code = ''
	if r.get('interpreter') or r.get('executor'):
		code = ' code ' + '/'.join('%.1f%%' % (100 * x[1]) if x else '-'
			for x in (r.get('interpreter'), r.get('executor')))
	elif r.get('names'):
		code = ' names'
	return '%s %dM %s %s %s %s | script %s | dsp %s%s' % (who, r['flash_size'] >> 20,
		r['kind'], r.get('model') or '-', sw, bc, sc, st, code)


def default_ref():
	for p in (os.environ.get('FW89_FULLFLASH_EL71'), '/workspace/es89/EL71v45.bin'):
		if p and os.path.isfile(p):
			return p
	return None


def cmd_scan(args):
	files = list(walk(args.paths))
	ref = args.ref or default_ref()
	results = []
	with Pool(args.jobs, initializer=init_worker, initargs=(ref,)) as pool:
		for r in pool.imap_unordered(scan_file, files):
			print(fmt(r, args.paths_shown), flush=True)
			if not args.paths_shown:
				r['path'] = None
			results.append(r)
	if args.json:
		Path(args.json).write_text(json.dumps(results, indent=1))


def summary(results):
	"""Per (model, version): dump count, and the distinct scripts and 0801 streams with counts."""
	groups = collections.defaultdict(list)
	for r in results:
		if r.get('model'):
			groups[(r['family'] or 'other', r['model'], r['sw'] or '-')].append(r)
	out = []
	for key in sorted(groups):
		rs = groups[key]
		sc = collections.Counter((s['address'], s['words'], s['version'], s['hwid'], s['sha256'])
			for r in rs for s in r['scripts'] if s['table'])
		st = collections.Counter((s['address'], s['sha256']) for r in rs for s in r['streams'])
		code = [r.get('interpreter') for r in rs if r.get('interpreter')]
		out.append({'family': key[0], 'model': key[1], 'sw': key[2], 'dumps': len(rs),
			'kinds': collections.Counter(r['kind'] for r in rs),
			'bootcores': collections.Counter('%s/%04X' % (r['bootcore'], r['bootcore_version'] or 0)
				for r in rs),
			'scripts': sc, 'streams': st, 'names': sum(1 for r in rs if r.get('names')),
			'interpreter': max((c[1] for c in code), default=None),
			'executor': max((r['executor'][1] for r in rs if r.get('executor')), default=None)})
	return out


def cmd_summary(args):
	results = json.loads(Path(args.paths[0]).read_text())
	kinds = collections.Counter(r.get('kind') for r in results)
	print('files: %d; %s' % (len(results), ', '.join('%s %d' % kv for kv in kinds.most_common())))
	for g in summary(results):
		share = ['-' if x is None else '%.1f%%' % (100 * x) for x in (g['interpreter'], g['executor'])]
		print('%-6s %-5s v%-3s dumps %-3d %s bootcore %s names %d/%d code %s/%s' % (g['family'],
			g['model'], g['sw'], g['dumps'], dict(g['kinds']), dict(g['bootcores']), g['names'],
			g['dumps'], *share))
		for (addr, words, ver, hw, sha), n in g['scripts'].most_common():
			print('    script %08X %#06x words v%X hw%X %s x%d' % (addr, words, ver, hw, sha, n))
		for (addr, sha), n in g['streams'].most_common():
			print('    0801 stream %08X %s x%d' % (addr, sha, n))


def main(argv=None):
	ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
	ap.add_argument('cmd', choices=['scan', 'summary'])
	ap.add_argument('paths', nargs='+')
	ap.add_argument('--ref', help='reference flash for the code comparison (default: EL71v45, '
		'FW89_FULLFLASH_EL71)')
	ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) // 2))
	ap.add_argument('--json', help='scan: write every field, without paths unless --paths')
	ap.add_argument('--paths', dest='paths_shown', action='store_true',
		help='print file paths instead of short file hashes (local use only)')
	args = ap.parse_args(argv)
	(cmd_scan if args.cmd == 'scan' else cmd_summary)(args)


if __name__ == '__main__':
	main()
