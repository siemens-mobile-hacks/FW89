// SPDX-License-Identifier: MIT
// On copies of the user's fullflashes; skipped when FW89_FULLFLASH_* are
// unset. The originals are only read, and their hashes are checked before and after.
import assert from 'node:assert/strict';
import { copyFileSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { loadBoard, offsetOf, regionOf } from '../src/board.ts';
import { readStock } from '../src/stock.ts';
import { dummyElf, fileHash, runTool, tmpDir } from './helpers.ts';

const MiB = 0x100000;
const KiB = 0x400;

// doc/research/flash-and-boot.md; the mask 0801 DSP streams from doc/hw/dsp-boot.md
const EL71 = {
	stream: { address: 0xA0C83C18, length: 14742, sha256: 'e8c1e3dd24bc5814349e15d35405751c5e9f6bfe6b5ae7b935859e7fcb50dc7b' },
	bootcore: { name: 'BC85', version: 0x0300 },
	midiBank: 0xA086BA64, // doc/hw/dsp-midi.md
	ntcTable: 0xA01DDDCC, // doc/hw/battery.md fact 33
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
	e71: {
		...EL71,
		stream: { ...EL71.stream, address: 0xA0C77414 },
		midiBank: 0xA086166C,
		ntcTable: 0xA01E8CA4,
	},
	s75: {
		stream: { address: 0xA0CBF584, length: 14752, sha256: 'c7e5cd6a4ca0e5fb52810a3c783b8c28d1898150ee5a866522dfe5ac3a49977b' },
		bootcore: { name: 'BC75', version: 0x0202 },
		midiBank: 0xA042F578,
		ntcTable: 0xA041BB18,
		entry: { pointer: 0xA0080000, cjkt: true, trampoline: 0xA0090000, entry: 0xA0090000 },
		partitions: [
			['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 128 * KiB], ['UNUSED', 0xA0060000, 128 * KiB],
			['FFS_0', 0xA1C00000, 27.75 * MiB], ['FFS_1', 0xA37C0000, 2 * MiB], ['FFS_2', 0xA39C0000, 5.75 * MiB],
			['EEFULL', 0xA3FA0000, 256 * KiB], ['EXIT', 0xA3FE0000, 128 * KiB],
		],
		kept: [['BCORE', 0xA0000000, 256 * KiB], ['EELITE', 0xA0040000, 128 * KiB], ['EEFULL', 0xA3FA0000, 256 * KiB]],
	},
} as const;

// The S75 v40, v47 and v52 releases put the same resources at different offsets.
const S75_OFFSETS = new Map([
	[0x47, { stream: 0xA0CBE718, script: 0xA03F8CF2, ntcTable: 0xA041B2D0, midiBank: 0xA042EC68 }],
	[0x52, { stream: 0xA0CBF610, script: 0xA03F9252, ntcTable: 0xA041B818, midiBank: 0xA042F26C }],
]);

for (const name of ['el71', 'e71', 's75'] as const) {
	const original = process.env[`FW89_FULLFLASH_${name.toUpperCase()}`];
	describe(`${name} fullflash`, { skip: original ? false : `FW89_FULLFLASH_${name.toUpperCase()} is unset` }, () => {
		const board = loadBoard(name);
		const doc = DOCUMENTED[name];
		const offsets = name === 's75' && original ? S75_OFFSETS.get(readFileSync(original)[0x8FC50]) : undefined;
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
			assert.equal(fileHash(original!), originalHash, 'the original fullflash is unchanged');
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

		test('build-flash --stock-midi-bank copies the stock MIDI bank', () => {
			const out = join(dir, 'midi.bin');
			const r = runTool(['build-flash', '--board', name, '--base', base, '--image', image, '--out', out, '--stock-midi-bank']);
			assert.equal(r.status, 0, r.stderr);
			const stock = regionOf(board, 'stock');
			const flash = readFileSync(out);
			const index = readStock(flash.subarray(offsetOf(board, stock.start), offsetOf(board, stock.start + stock.size)));
			assert.deepEqual(index?.map((e) => e.name), ['dsp-stream', 'ntc-table', 'midi-bank', 'srt-tones', 'audio-script']);
			assert.equal(index![2].source, offsets?.midiBank ?? doc.midiBank);
			assert.equal(index![2].length, 19732);
			assert.equal(index![2].sha256, '970e27689d1e70b62a21d001fcfc1fd3a45f4d87796e0bb7d42302a7edfc7532');
		});

		test('build-flash with a dummy image, then verify', () => {
			const out = join(dir, 'flash.bin');
			const r = runTool(['build-flash', '--board', name, '--base', base, '--image', image, '--out', out]);
			assert.equal(r.status, 0, r.stderr);
			const flash = readFileSync(out);
			const stock = regionOf(board, 'stock');
			const index = readStock(flash.subarray(offsetOf(board, stock.start), offsetOf(board, stock.start + stock.size)));
			assert.deepEqual(index?.map((e) => e.name), ['dsp-stream', 'ntc-table', 'srt-tones', 'audio-script']);
			assert.equal(index![2].type, 5);
			assert.equal(index![2].length, 1272);
			assert.equal(index![2].sha256, '93800d6c9855a41e5e8bdf3c49275319e3ec59a9b5ffa71e6abdcc27201dd670');
			assert.ok(index![2].source! > board.flash.base && index![2].source! < board.flash.base + board.flash.size - 1272);
			assert.equal(index![3].source, offsets?.script ?? board.audio!.script);
			assert.ok(board.audio!.sha256.includes(index![3].sha256));
			assert.equal(index![3].type, 4);
			assert.equal(index![1].source, offsets?.ntcTable ?? doc.ntcTable);
			assert.equal(index![1].length, 220);
			assert.equal(index![1].sha256, '35f5e64a3c8952a882040a7abca08eddd4715461f82bfae17d07b7954aaaa154');
			assert.equal(index![0].source, offsets?.stream ?? doc.stream.address);
			assert.equal(index![0].sha256, doc.stream.sha256);
			assert.equal(index![0].length, doc.stream.length);
			assert.doesNotMatch(r.stderr, /DSP startup stream/);
			const apps = regionOf(board, 'apps');
			const appsRange = [offsetOf(board, apps.start), offsetOf(board, apps.start + apps.size)];
			assert.ok(readFileSync(base).subarray(appsRange[0], appsRange[1]).some((b) => b !== 0xFF), 'the stock firmware has data under apps');
			assert.ok(flash.subarray(appsRange[0], appsRange[1]).every((b) => b === 0xFF), 'the apps region is erased (D43)');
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
