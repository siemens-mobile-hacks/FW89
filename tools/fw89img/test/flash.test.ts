// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { offsetOf, regionOf } from '../src/board.ts';
import { buildFlash, checkBase, extractStock, findAudioScript, findNtcTable, readBootcore, verifyKept } from '../src/flash.ts';
import { TYPE_AUDIO_SCRIPT, readStock } from '../src/stock.ts';
import { sha256 } from '../src/util.ts';
import { STREAM_ADDRESS, boardToml, dspStream, dummyImage, testBase, testBoard } from './helpers.ts';

const { board } = testBoard();
// The synthetic base has no stock NTC table: that warning is expected (tested below).
const NO_NTC = /the base has no stock NTC table/;
const noWarnings = (text: string) => {
	if (!NO_NTC.test(text))
		assert.fail(`unexpected warning: ${text}`);
};

test('step 2: the NTC table is found by shape and hash only', () => {
	const warnings: string[] = [];
	extractStock(testBase(), board, (t) => warnings.push(t));
	assert.equal(warnings.filter((t) => NO_NTC.test(t)).length, 1);

	const base = testBase();
	const table = new DataView(base.buffer, base.byteOffset + 0x150000, 220);
	for (let i = 0; i < 110; i++)
		table.setInt16(2 * i, 3700 - 28 * i, true);
	assert.equal(findNtcTable(base, board), undefined, 'a falling table with another hash is not the stock one');
});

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

test('step 2: the DSP stream is extracted and checked against the accepted hashes', () => {
	const [blob] = extractStock(testBase(), board, noWarnings);
	assert.equal(blob.name, 'dsp-stream');
	assert.equal(blob.source, STREAM_ADDRESS);
	assert.equal(blob.param, 0x0801);
	assert.deepEqual(blob.data, dspStream());
});

test('step 2: a stream elsewhere in the base is found by its hash, as RAM boot does', () => {
	const moved = testBase();
	moved.fill(0xFF, offsetOf(board, STREAM_ADDRESS), offsetOf(board, STREAM_ADDRESS) + 0x100);
	moved.set(dspStream(), 0xC4562);
	const [blob] = extractStock(moved, board, noWarnings);
	assert.equal(blob.source, 0xA00C4562);
	assert.deepEqual(blob.data, dspStream());

	const decoy = dspStream();
	decoy[8] ^= 1;
	moved.set(decoy, 0x90000);
	assert.equal(extractStock(moved, board, noWarnings)[0].source, 0xA00C4562, 'a stream with another hash earlier in the base is passed over');

	const both = testBase();
	both.set(dspStream(), 0x90000);
	assert.equal(extractStock(both, board, noWarnings)[0].source, STREAM_ADDRESS, 'the board\'s address goes first');
});

test('step 2: a base without an accepted stream is refused', () => {
	const absent = testBase();
	absent.fill(0xFF, offsetOf(board, STREAM_ADDRESS), offsetOf(board, STREAM_ADDRESS) + 0x100);
	assert.throws(() => extractStock(absent, board, noWarnings),
		/no DSP startup stream that .*test\.toml accepts \(at A00A0000: .*type 0xFFFF.*; none elsewhere\): another firmware version/);

	const { board: strict } = testBoard(boardToml({ hashes: ['0'.repeat(64)] }));
	assert.throws(() => extractStock(testBase(), strict, noWarnings), /accepts \(at A00A0000: a 26-byte stream with SHA-256 [0-9a-f]{64}; none elsewhere\)/);
	const changed = testBase();
	changed[offsetOf(board, STREAM_ADDRESS) + 6] ^= 1;
	assert.throws(() => extractStock(changed, board, noWarnings), /no DSP startup stream that .* accepts/);
});

test('step 2: with an empty list the stock region stays erased, with a warning', () => {
	const { board: pending } = testBoard(boardToml({ hashes: [] }).replace(/stream = .*\n/, ''));
	const warnings: string[] = [];
	assert.deepEqual(extractStock(testBase(), pending, (t) => warnings.push(t)), []);
	assert.match(warnings[0], /accepts no DSP startup stream yet/);

	const { flash } = buildFlash({ base: testBase(), board: pending, image: dummyImage(pending), warn: () => {} });
	const stock = regionOf(pending, 'stock');
	assert.ok(flash.subarray(offsetOf(pending, stock.start), offsetOf(pending, stock.start + stock.size)).every((b) => b === 0xFF));
});

test('steps 3-5: the flash holds the image, the stock index and erased FW89 regions; kept regions are the base\'s', () => {
	const base = testBase();
	const before = sha256(base);
	const image = dummyImage(board);
	const { flash, blobs } = buildFlash({ base, board, image, warn: noWarnings });
	assert.equal(sha256(base), before, 'the base buffer is not changed');
	assert.equal(blobs.length, 1);
	assert.equal(flash.length, base.length);

	const at = (name: string) => board.regions.find((r) => r.name === name)!;
	const slice = (name: string) => flash.subarray(offsetOf(board, at(name).start), offsetOf(board, at(name).start + at(name).size));
	const baseSlice = (name: string) => base.subarray(offsetOf(board, at(name).start), offsetOf(board, at(name).start + at(name).size));

	assert.deepEqual(slice('fw').subarray(0, image.length), image);
	assert.ok(slice('fw').subarray(image.length).every((b) => b === 0xFF), 'the old firmware is gone');
	assert.equal(readStock(slice('stock'))![0].sha256, sha256(dspStream()));
	for (const name of ['apps', 'data'])
		assert.ok(baseSlice(name).some((b) => b !== 0xFF), `the base has old data in ${name}`);
	for (const name of ['crashlog', 'apps', 'data', 'spare'])
		assert.ok(slice(name).every((b) => b === 0xFF), `${name} is erased`);
	for (const name of ['BCORE', 'EELITE', 'EEFULL'])
		assert.deepEqual(slice(name), baseSlice(name));
	assert.deepEqual(verifyKept(base, flash, board), []);
});

test('step 4: a data image is written into the data region; one too large is refused', () => {
	const dataImage = new Uint8Array(0x20000).fill(0x42);
	const { flash } = buildFlash({ base: testBase(), board, image: dummyImage(board), dataImage, warn: noWarnings });
	const data = regionOf(board, 'data');
	assert.deepEqual(flash.subarray(offsetOf(board, data.start), offsetOf(board, data.start) + dataImage.length), dataImage);
	assert.ok(flash.subarray(offsetOf(board, data.start) + dataImage.length, offsetOf(board, data.start + data.size)).every((b) => b === 0xFF));
	const apps = regionOf(board, 'apps');
	assert.ok(flash.subarray(offsetOf(board, apps.start), offsetOf(board, apps.start + apps.size)).every((b) => b === 0xFF), 'apps stays erased');
	assert.throws(() => buildFlash({ base: testBase(), board, image: dummyImage(board), dataImage: new Uint8Array(data.size + 1), warn: noWarnings }),
		/the data image is 524289 bytes; the data region holds 524288/);
});

test('step 5: a changed kept-region byte is found', () => {
	const base = testBase();
	const { flash } = buildFlash({ base, board, image: dummyImage(board), warn: noWarnings });
	flash[0x40010] ^= 0xFF;
	flash[0x40020] ^= 0xFF;
	assert.deepEqual(verifyKept(base, flash, board), [{ region: 'EELITE', first: 0xA0040010, count: 2 }]);
	assert.throws(() => verifyKept(base, flash.subarray(1), board), /the flash is \d+ bytes, the base \d+/);
});

test('an oversized image is refused', () => {
	assert.throws(() => buildFlash({ base: testBase(), board, image: new Uint8Array(0x80001), warn: noWarnings }), /the fw region holds 524288/);
});

// A synthetic audio-routing script: a header with the format words 2, 22, 1, 4 and some body.
function fakeScript(words = 0x40): Uint8Array {
	const s = new Uint8Array(words * 2);
	const v = new DataView(s.buffer);
	for (let i = 0; i < words; i++)
		v.setUint16(2 * i, (i * 0x1234 + 7) & 0xFFFF, true);
	[2, 22, 1, 4].forEach((w, i) => v.setUint16(2 * (0x15 + i), w, true));
	v.setUint16(0, 0x25, true);
	return s;
}

const SCRIPT_ADDRESS = 0xA00B0000;
const audioToml = (hash: string, words = 0x40) =>
	boardToml({ extra: `\n[audio]\nscript = 0x${SCRIPT_ADDRESS.toString(16)}\nscript_sha256 = ["${hash}"]\nscript_words = [0x${words.toString(16)}]\n` });

test('step 2: the audio script is copied at its address or found elsewhere, by hash and length', () => {
	const script = fakeScript();
	const { board: withAudio } = testBoard(audioToml(sha256(script)));
	const base = testBase();
	base.set(script, SCRIPT_ADDRESS - 0xA0000000);
	const blob = extractStock(base, withAudio, noWarnings).at(-1)!;
	assert.equal(blob.name, 'audio-script');
	assert.equal(blob.type, TYPE_AUDIO_SCRIPT);
	assert.equal(blob.source, SCRIPT_ADDRESS);
	assert.equal(blob.param, 0x25);
	assert.deepEqual(blob.data, script);

	const moved = testBase();
	moved.set(script, 0xC1236);
	assert.equal(findAudioScript(moved, withAudio)?.source, 0xA00C1236);

	const { board: other } = testBoard(audioToml('0'.repeat(64)));
	assert.throws(() => extractStock(base, other, noWarnings), /has no audio script that .* accepts/);
	const { board: longer } = testBoard(audioToml(sha256(script), 0x41));
	assert.throws(() => extractStock(base, longer, noWarnings), /has no audio script/);
});
