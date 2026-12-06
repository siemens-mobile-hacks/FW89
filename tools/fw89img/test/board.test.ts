// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { REPO_ROOT, loadBoard, loadFlashmap } from '../src/board.ts';
import { boardToml, testBoard, tmpDir } from './helpers.ts';

const MiB = 0x100000;

test('the EL71 and S75 boards load and follow architecture section 4', () => {
	const el71 = loadBoard('el71');
	assert.deepEqual(el71.regions.map((r) => [r.name, r.kind, r.start, r.size]), [
		['BCORE', 'kept', 0xA0000000, 0x40000],
		['EELITE', 'kept', 0xA0040000, 0x40000],
		['fw', 'fw', 0xA0080000, 15 * MiB],
		['stock', 'stock', 0xA0F80000, 0x40000],
		['crashlog', 'crashlog', 0xA0FC0000, 0x40000],
		['data', 'data', 0xA1000000, 0xA3F40000 - 0xA1000000],
		['EEFULL', 'kept', 0xA3F40000, 0x80000],
		['spare', 'spare', 0xA3FC0000, 0x40000],
	]);
	assert.equal(el71.flash.block, 0x40000);
	assert.deepEqual(el71.bootcore, { name: 'BC85', version: 0x0300 });
	assert.equal(el71.dsp?.stream, 0xA0C83C18);
	assert.deepEqual(el71.dsp?.sha256, ['e8c1e3dd24bc5814349e15d35405751c5e9f6bfe6b5ae7b935859e7fcb50dc7b']);

	const s75 = loadBoard('s75');
	assert.deepEqual(s75.regions.map((r) => [r.name, r.kind, r.start, r.size]), [
		['BCORE', 'kept', 0xA0000000, 0x40000],
		['EELITE', 'kept', 0xA0040000, 0x20000],
		['spare_lo', 'spare', 0xA0060000, 0x20000],
		['fw', 'fw', 0xA0080000, 15 * MiB],
		['stock', 'stock', 0xA0F80000, 0x40000],
		['crashlog', 'crashlog', 0xA0FC0000, 0x40000],
		['data', 'data', 0xA1000000, 0xA3FA0000 - 0xA1000000],
		['EEFULL', 'kept', 0xA3FA0000, 0x40000],
		['spare', 'spare', 0xA3FE0000, 0x20000],
	]);
	assert.equal(s75.flash.block, 0x20000);
	assert.deepEqual(s75.bootcore, { name: 'BC75', version: 0x0202 });
	assert.equal(s75.dsp?.stream, 0xA0CBF584);
	assert.deepEqual(s75.dsp?.sha256, ['c7e5cd6a4ca0e5fb52810a3c783b8c28d1898150ee5a866522dfe5ac3a49977b']);
});

test('an unknown board is refused', () => {
	assert.throws(() => loadBoard('nokia3310'), /no board "nokia3310"/);
	assert.throws(() => loadBoard('../el71'), /bad board name/);
});

function region(name: string, kind: string, start: number, size: number): string {
	return `[[flash.region]]\nname = "${name}"\nkind = "${kind}"\nstart = 0x${start.toString(16)}\nsize = 0x${size.toString(16)}\n`;
}

const GOOD = [
	['BCORE', 'kept', 0xA0000000, 0x40000],
	['EELITE', 'kept', 0xA0040000, 0x40000],
	['fw', 'fw', 0xA0080000, 0x80000],
	['stock', 'stock', 0xA0100000, 0x10000],
	['crashlog', 'crashlog', 0xA0110000, 0x10000],
	['data', 'data', 0xA0120000, 0xC0000],
	['EEFULL', 'kept', 0xA01E0000, 0x10000],
	['spare', 'spare', 0xA01F0000, 0x10000],
] as const;

function mapWith(change: (rows: [string, string, number, number][]) => void): string {
	const rows = GOOD.map((r) => [...r] as [string, string, number, number]);
	change(rows);
	return boardToml({ regions: rows.map((r) => region(...r)).join('\n') });
}

test('broken flash maps are refused with a clear message', () => {
	const cases: [string, (rows: [string, string, number, number][]) => void][] = [
		['gap in the flash map at A0120000-A012FFFF', (rows) => { rows[5][2] += 0x10000; rows[5][3] -= 0x10000; }],
		['overlaps the one before it', (rows) => { rows[4][2] = 0xA0100000; rows[4][3] = 0x20000; }],
		['isn\'t aligned', (rows) => { rows[3][3] = 0x8000; rows[4][2] = 0xA0108000; rows[4][3] = 0x18000; }],
		['kept region EEFULL is missing', (rows) => { rows[6][1] = 'spare'; rows[6][0] = 'spare2'; }],
		['"TEGIC" can\'t be kept', (rows) => { rows[7] = ['TEGIC', 'kept', 0xA01F0000, 0x10000]; }],
		['listed twice', (rows) => { rows[7][0] = 'data'; }],
		['exactly one "stock" region, not 0', (rows) => { rows[3][1] = 'spare'; }],
		['unknown kind "ffs"', (rows) => { rows[5][1] = 'ffs'; }],
		['the flash map ends at A01F0000', (rows) => { rows.pop(); }],
		['must start at A0080000', (rows) => {
			rows[1][3] = 0x50000; rows[2][2] = 0xA0090000; rows[2][3] = 0x70000;
		}],
	];
	for (const [message, change] of cases)
		assert.throws(() => testBoard(mapWith(change)), (e: Error) => e.message.includes(message), message);
});

test('other board-file errors are refused', () => {
	assert.throws(() => testBoard(boardToml().replace('[bootcore]', '[bootcorex]')), /\[bootcore\] is missing/);
	assert.throws(() => testBoard(boardToml().replace(/stream = 0x[0-9a-f]+\n/, '')), /"stream" \(its address\) is missing/);
	assert.throws(() => testBoard(boardToml({ hashes: ['ABC'] })), /lower-case SHA-256/);
	assert.throws(() => testBoard(boardToml().replace('size = 0x200000', 'size = "big"')), /"size" must be an integer/);
	assert.throws(() => testBoard('[flash\n'), /test\.toml/);
});

const PYTHON = existsSync(join(REPO_ROOT, '.venv', 'bin', 'python')) ? join(REPO_ROOT, '.venv', 'bin', 'python') : 'python3';

test('boardgen\'s flashmap.json loads like the board file', () => {
	for (const name of ['el71', 's75']) {
		const out = tmpDir();
		const r = spawnSync(PYTHON, [join(REPO_ROOT, 'tools', 'boardgen', 'boardgen.py'), '--board', name, '--out', out], { encoding: 'utf8' });
		assert.equal(r.status, 0, r.stderr);
		const file = join(out, 'flashmap.json');
		assert.deepEqual(loadFlashmap(file), { ...loadBoard(name), file });
	}
});

test('a broken flashmap.json is refused', () => {
	const dir = tmpDir();
	const write = (name: string, text: string) => { writeFileSync(join(dir, name), text); return join(dir, name); };
	assert.throws(() => loadFlashmap(join(dir, 'missing.json')), /ENOENT/);
	assert.throws(() => loadFlashmap(write('bad.json', '{')), /bad\.json: /);
	assert.throws(() => loadFlashmap(write('list.json', '[]')), /not a flashmap\.json/);
	assert.throws(() => loadFlashmap(write('v2.json', '{"format": 2, "board": "el71"}')), /flashmap format 2/);
	assert.throws(() => loadFlashmap(write('noboard.json', '{"format": 1}')), /"board" must be a board name/);
	assert.throws(() => loadFlashmap(write('noflash.json', '{"format": 1, "board": "x"}')), /\[flash\] is missing/);
});
