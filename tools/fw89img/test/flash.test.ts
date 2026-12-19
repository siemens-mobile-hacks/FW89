// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { offsetOf, regionOf } from '../src/board.ts';
import { buildFlash, checkBase, checkOther, readBootcore, verifyKept } from '../src/flash.ts';
import { sha256 } from '../src/util.ts';
import { boardToml, dummyImage, testBase, testBoard } from './helpers.ts';

const { board } = testBoard();

test('step 1: a base that fits the board passes', () => {
	assert.deepEqual(readBootcore(testBase()), { name: 'BC85', version: 0x0300 });
	checkBase(testBase(), board);
});

test('step 1: a base of the wrong size, bootcore or with a blank kept region is refused', () => {
	assert.throws(() => checkBase(testBase().subarray(0, 0x100000), board), /the base is 1048576 bytes.*2 MiB flash: wrong board/);

	const s75ish = testBase();
	s75ish.fill(0xFF, 0xC70, 0xC78);
	s75ish.set(Buffer.from('BC75\0\0\0\0', 'latin1'), 0x870);
	s75ish.fill(0xFF, 0x1200, 0x1204);
	s75ish.set([0x02, 0x02, 0x4C, 0x53], 0x200);
	assert.throws(() => checkBase(s75ish, board), /bootcore is BC75 v0202, board "test" expects BC85 v0300: wrong board/);

	const blank = testBase();
	blank.fill(0xFF, 0x1E0000, 0x1F0000);
	assert.throws(() => checkBase(blank, board), /kept region EEFULL \(A01E0000-A01EFFFF\) of the base is blank/);
});

// The same pair as tools/stock_resources.py's check_base (test_stock_resources.py, tagless base).
test('step 1: a base without a bootcore model tag is taken by its stock model record', () => {
	const e71 = testBoard(boardToml(), 'e71').board;
	const el71 = testBoard(boardToml(), 'el71').board;
	const base = testBase();
	base.fill(0xFF, 0x3E000, 0x3E008);
	base.set(Buffer.from('E71\0\0\0\0\0', 'latin1'), 0x8FC70);
	base.set(Buffer.from('BENQ-SIEMENS\0\0\0\0', 'latin1'), 0x8FC80);
	checkBase(base, e71);
	assert.throws(() => checkBase(base, el71), /bootcore model \(none\) and firmware model E71: wrong board for "el71"/);
	base.set(Buffer.from('EL71\0\0\0\0', 'latin1'), 0x3E000);
	assert.throws(() => checkBase(base, e71), /bootcore model EL71 and firmware model E71: wrong board for "e71"/);
});

test('steps 3-5: the flash holds the image and erased FW89 regions; kept regions are the base\'s', () => {
	const base = testBase();
	const before = sha256(base);
	const image = dummyImage(board);
	const flash = buildFlash({ base, board, image });
	assert.equal(sha256(base), before, 'the base buffer is not changed');
	assert.equal(flash.length, base.length);

	const at = (name: string) => board.regions.find((r) => r.name === name)!;
	const slice = (name: string) => flash.subarray(offsetOf(board, at(name).start), offsetOf(board, at(name).start + at(name).size));
	const baseSlice = (name: string) => base.subarray(offsetOf(board, at(name).start), offsetOf(board, at(name).start + at(name).size));

	assert.deepEqual(slice('fw').subarray(0, image.length), image);
	assert.ok(slice('fw').subarray(image.length).every((b) => b === 0xFF), 'the old firmware is gone');
	for (const name of ['apps', 'data'])
		assert.ok(baseSlice(name).some((b) => b !== 0xFF), `the base has old data in ${name}`);
	for (const name of ['apps', 'data', 'spare'])
		assert.ok(slice(name).every((b) => b === 0xFF), `${name} is erased`);
	for (const name of ['BCORE', 'EELITE', 'EEFULL'])
		assert.deepEqual(slice(name), baseSlice(name));
	assert.deepEqual(verifyKept(base, flash, board), []);
});

test('step 4: a data image is written into the data region; one too large is refused', () => {
	const dataImage = new Uint8Array(0x20000).fill(0x42);
	const flash = buildFlash({ base: testBase(), board, image: dummyImage(board), dataImage });
	const data = regionOf(board, 'data');
	assert.deepEqual(flash.subarray(offsetOf(board, data.start), offsetOf(board, data.start) + dataImage.length), dataImage);
	assert.ok(flash.subarray(offsetOf(board, data.start) + dataImage.length, offsetOf(board, data.start + data.size)).every((b) => b === 0xFF));
	const apps = regionOf(board, 'apps');
	assert.ok(flash.subarray(offsetOf(board, apps.start), offsetOf(board, apps.start + apps.size)).every((b) => b === 0xFF), 'apps stays erased');
	assert.throws(() => buildFlash({ base: testBase(), board, image: dummyImage(board), dataImage: new Uint8Array(data.size + 1) }),
		/the data image is 524289 bytes; the data region holds 524288/);
});

test('step 5: a changed kept-region byte is found', () => {
	const base = testBase();
	const flash = buildFlash({ base, board, image: dummyImage(board) });
	flash[0x40010] ^= 0xFF;
	flash[0x40020] ^= 0xFF;
	assert.deepEqual(verifyKept(base, flash, board), [{ region: 'EELITE', first: 0xA0040010, count: 2 }]);
	assert.throws(() => verifyKept(base, flash.subarray(1), board), /the flash is \d+ bytes, the base \d+/);
});

test('an oversized image is refused', () => {
	assert.throws(() => buildFlash({ base: testBase(), board, image: new Uint8Array(0x80001) }), /the fw region holds 524288/);
});

// --also (D84): another phone of the image, with its own base; nothing of it is copied (D124).
test('another phone of the same image passes; one of another image or map is refused', () => {
	const { board: one } = testBoard(boardToml());
	const { board: two } = testBoard(boardToml());
	one.image = 'shared';
	two.image = 'shared';
	checkOther({ base: testBase(), board: two }, one);
	assert.throws(() => checkOther({ base: testBase(), board: { ...two, image: 'other' } }, one), /doesn't share board/);
	const moved = { ...two, regions: two.regions.map((r) => r.kind === 'apps' ? { ...r, size: r.size - 0x10000 } : r) };
	assert.throws(() => checkOther({ base: testBase(), board: moved }, one), /place region apps differently/);
	assert.throws(() => checkOther({ base: testBase().subarray(0, 0x100000), board: two }, one), /wrong board or not a full dump/);
});
