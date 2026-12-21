// SPDX-License-Identifier: MIT
// On copies of the user's fullflashes; skipped when FW89_FULLFLASH_* are
// unset. The originals are only read, and their hashes are checked before and after.
import assert from 'node:assert/strict';
import { copyFileSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { appsRegions, loadBoard, offsetOf, regionOf } from '../src/board.ts';
import { dummyElf, fileHash, runTool, tmpDir } from './helpers.ts';

const MiB = 0x100000;
const KiB = 0x400;

// doc/research/flash-and-boot.md
const EL71 = {
	bootcore: { name: 'BC85', version: 0x0300 },
	entry: { pointer: 0xA0090000, cjkt: true, entry: 0xA0090000 },
	partitions: [
		['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 256 * KiB], ['TEGIC', 0xA2000000, 256 * KiB],
		['FFS_2', 0xA2040000, 8 * MiB], ['FFS_0', 0xA2840000, 17.75 * MiB], ['FFS_1', 0xA3A00000, 5 * MiB],
		['EEFULL', 0xA3F40000, 512 * KiB], ['EXIT', 0xA3FC0000, 256 * KiB],
	],
	kept: [['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 256 * KiB], ['EEFULL', 0xA3F40000, 512 * KiB]],
} as const;

const DOCUMENTED = {
	el71: EL71,
	e71: EL71,
	s75: {
		bootcore: { name: 'BC75', version: 0x0202 },
		entry: { pointer: 0xA0080000, cjkt: true, trampoline: 0xA0090000, entry: 0xA0090000 },
		partitions: [
			['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 128 * KiB], ['UNUSED', 0xA0060000, 128 * KiB],
			['FFS_0', 0xA1C00000, 27.75 * MiB], ['FFS_1', 0xA37C0000, 2 * MiB], ['FFS_2', 0xA39C0000, 5.75 * MiB],
			['EEFULL', 0xA3FA0000, 256 * KiB], ['EXIT', 0xA3FE0000, 128 * KiB],
		],
		kept: [['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 128 * KiB], ['EEFULL', 0xA3FA0000, 256 * KiB]],
	},
} as const;

for (const name of ['el71', 'e71', 's75'] as const) {
	const original = process.env[`FW89_FULLFLASH_${name.toUpperCase()}`];
	describe(`${name} fullflash`, { skip: original ? false : `FW89_FULLFLASH_${name.toUpperCase()} is unset` }, () => {
		const board = loadBoard(name);
		const doc = DOCUMENTED[name];
		let originalHash = '';
		let dir = '';
		let base = '';
		let image = '';

		before(() => {
			originalHash = fileHash(original!);
			dir = tmpDir();
			base = join(dir, `${name}-base.bin`);
			copyFileSync(original!, base);
			const elf = join(dir, 'dummy.elf');
			writeFileSync(elf, dummyElf());
			image = join(dir, 'dummy.img');
			const r = runTool(['mkimage', '--board', name, '--elf', elf, '--out', image]);
			assert.equal(r.status, 0, r.stderr);
		});

		after(() => {
			try {
				assert.equal(fileHash(original!), originalHash, 'the original fullflash is unchanged');
			} finally {
				if (dir) rmSync(dir, { recursive: true, force: true });
			}
		});

		test('inspect prints the documented layout', () => {
			const r = runTool(['inspect', original!, '--json']);
			assert.equal(r.status, 0, r.stderr);
			const report = JSON.parse(r.stdout);
			assert.equal(report.board, name);
			assert.deepEqual(report.bootcore, doc.bootcore);
			assert.deepEqual(report.slot, doc.entry);
			assert.equal(report.fw89, undefined);
			assert.deepEqual(report.kept.map((k: { name: string; start: number; size: number }) => [k.name, k.start, k.size]), doc.kept);
			assert.ok(report.kept.every((k: { share: number }) => k.share > 0.2));
			assert.deepEqual(report.partitions.map((p: { name: string; start: number; size: number }) => [p.name, p.start, p.size]), doc.partitions);

			const text = runTool(['inspect', original!]);
			assert.match(text.stdout, new RegExp(`bootcore {4}${doc.bootcore.name} v${doc.bootcore.version.toString(16).padStart(4, '0')}`));
			assert.match(text.stdout, /FW89 header {6}none \(stock firmware\)/);
		});

		test('build-flash with a dummy image, then verify', () => {
			const out = join(dir, 'flash.bin');
			const r = runTool(['build-flash', '--board', name, '--base', base, '--image', image, '--out', out]);
			assert.equal(r.status, 0, r.stderr);
			const flash = readFileSync(out);
			// Flash map 5: the apps area is one run from fw's end, and the image places nothing else.
			const apps = appsRegions(board);
			const appsRange = [offsetOf(board, apps[0].start), offsetOf(board, apps.at(-1)!.start + apps.at(-1)!.size)];
			const fw = regionOf(board, 'fw');
			assert.equal(apps[0].start, fw.start + fw.size);
			assert.ok(readFileSync(base).subarray(appsRange[0], appsRange[1]).some((b) => b !== 0xFF), 'the stock firmware has data under apps');
			assert.ok(flash.subarray(appsRange[0], appsRange[1]).every((b) => b === 0xFF), 'the apps area is erased (D43)');
			const v = runTool(['verify', '--board', name, '--base', base, '--flash', out]);
			assert.equal(v.status, 0, v.stderr);

			const i = JSON.parse(runTool(['inspect', out, '--json']).stdout);
			assert.equal(i.board, name);
			// Shared headers identify the image, while the retained tag identifies the phone.
			assert.equal(i.fw89.board, board.image ?? name);
			assert.deepEqual(i.slot, { pointer: 0xA0080000, cjkt: true, trampoline: 0xA0080100, entry: 0xA0080100 });
		});

		test('negative: a kept-region byte changed, a wrong board', () => {
			const out = join(dir, 'flash.bin');
			const flash = readFileSync(out);
			const eefull = board.regions.find((r) => r.name === 'EEFULL')!;
			flash[offsetOf(board, eefull.start) + 0x10] ^= 0x01;
			const changed = join(dir, 'changed.bin');
			writeFileSync(changed, flash);
			let r = runTool(['verify', '--board', name, '--base', base, '--flash', changed]);
			assert.equal(r.status, 1);
			assert.match(r.stderr, /kept region EEFULL differs from the base in 1 bytes/);

			const other = name === 'el71' ? 'e71' : 'el71';
			r = runTool(['build-flash', '--board', other, '--base', base, '--image', image]);
			assert.equal(r.status, 1);
			assert.match(r.stderr, /wrong board/);
		});

		test('the original is never an output', () => {
			const r = runTool(['build-flash', '--board', name, '--base', original!, '--image', image, '--out', original!]);
			assert.equal(r.status, 1);
			assert.match(r.stderr, /refusing to overwrite an input/);
		});
	});
}
