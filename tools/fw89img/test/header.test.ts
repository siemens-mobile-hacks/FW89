// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { loadBoard } from '../src/board.ts';
import { CJKT, LDR_PC_PC_M4, checkImage, entryForms, imageHash, readHeader, regionIdName, versionNumber, versionText, writeHeader } from '../src/header.ts';
import { headerFields, makeImage, readElf } from '../src/image.ts';
import { FIELDS, dummyElf, dummyImage, makeElf, testBoard } from './helpers.ts';

// Retain coverage of single-board headers used by per-phone diagnostics.
const el71 = { ...loadBoard('el71'), image: undefined };

test('EL71 and E71 accept one installed image and reject the smaller display family', () => {
	const slider = loadBoard('el71');
	const bar = loadBoard('e71');
	const image = dummyImage(slider);
	assert.equal(checkImage(image, slider).board, '240x320');
	assert.equal(checkImage(image, bar).board, '240x320');
	assert.throws(() => checkImage(image, loadBoard('s68')), /132x176/);
});
const s75 = loadBoard('s75');

test('mkimage fills in both entry forms and the header', () => {
	const image = makeImage(el71, readElf(dummyElf()), FIELDS);
	const v = new DataView(image.buffer);
	assert.equal(v.getUint32(0x00, true), LDR_PC_PC_M4);
	assert.equal(v.getUint32(0x04, true), 0xA0080100);
	assert.ok(image.subarray(0x08, 0x38).every((b) => b === 0xFF));
	assert.equal(v.getUint32(0x38, true), 0xA0080000);
	assert.equal(v.getUint32(0x3C, true), CJKT);
	assert.deepEqual([...image.subarray(0x100, 0x104)], [0xFE, 0xFF, 0xFF, 0xEA]);
	assert.equal(image.length, 0x1100);

	const h = readHeader(image)!;
	assert.equal(h.board, 'el71');
	assert.equal(h.headerVersion, 2);
	assert.equal(h.mapVersion, 5);
	assert.equal(versionText(h.fwVersion), '0.1.2');
	assert.equal(h.gitId, 0x1234ABCD);
	assert.equal(h.imageSize, image.length);
	assert.equal(v.getUint32(0x60, true), 0xFFFFFFFF, 'version 1\'s stock address is reserved');
	assert.equal(h.sha256, imageHash(image));
	assert.deepEqual(h.regions.map((r) => regionIdName(r.id)), ['fw', 'apps', 'apps']);
	assert.deepEqual(h.regions.map((r) => r.id), [0x10, 0x15, 0x15]);
	assert.deepEqual(h.regions.map((r) => r.flags), [0, 0, 0]);
	assert.equal(checkImage(image, el71).board, 'el71');

	const forms = entryForms(image, 0xA0080000);
	assert.deepEqual(forms, { pointer: 0xA0080000, cjkt: true, trampoline: 0xA0080100, entry: 0xA0080100 });
});

test('a header lists the regions the image places (D111): fw and apps', () => {
	assert.equal(s75.regions.length, 9);
	const h = readHeader(dummyImage({ ...s75, image: undefined }))!;
	assert.deepEqual(h.regions.map((r) => [regionIdName(r.id), r.start, r.size]), [
		['fw', 0xA0080000, 0x780000], ['apps', 0xA0800000, 0x800000], ['apps', 0xA1000000, 0x800000]]);
	assert.equal(h.board, 's75');
	const many = { ...s75, image: undefined, regions: [...s75.regions, ...Array.from({ length: 8 }, (_, i) => ({ name: `a${i}`, kind: 'apps' as const, start: 0xA4000000 + i * 0x20000, size: 0x20000 }))] };
	assert.throws(() => dummyImage(many), /the image header would list 11 regions; it has room for 10/);
});

test('an image the S75 and S68 share (D84): its id, no hardware ID, the regions it places', () => {
	const s68 = loadBoard('s68');
	assert.equal(s75.image, '132x176');
	assert.equal(s68.image, '132x176');
	assert.equal(el71.image, undefined);
	const image = dummyImage(s75);
	const h = readHeader(image)!;
	assert.equal(h.board, '132x176');
	assert.equal(h.hardwareId, 0);
	assert.deepEqual(h.regions.map((r) => regionIdName(r.id)), ['fw', 'apps', 'apps']);
	// Made with the S75's map, it is good for the S68's: the regions it places are the same.
	assert.equal(checkImage(image, s68).board, '132x176');
	assert.throws(() => checkImage(image, el71), /for board "132x176", not "el71"/);
	assert.throws(() => checkImage(dummyImage(el71), s68), /for image "el71", not "132x176" \(board s68\)/);
	assert.throws(() => checkImage(dummyImage({ ...s75, image: undefined }), s75), /for image "s75"/);
});

test('header fields: version, git id, flags', () => {
	assert.equal(versionNumber('1.2.3'), 0x01020003);
	assert.throws(() => versionNumber('1.2'), /MAJOR.MINOR.PATCH/);
	assert.deepEqual(headerFields({ version: '2.0.1', gitId: 'deadbeef', debug: true }), { fwVersion: 0x02000001, gitId: 0xDEADBEEF, flags: 2 });
	assert.deepEqual(headerFields({ gitId: '1', dirty: true }).flags, 1);
	assert.throws(() => headerFields({ gitId: 'xyz' }), /--git-id/);
});

test('mkimage refuses ELFs that don\'t fit', () => {
	assert.throws(() => makeImage(el71, readElf(dummyElf(0xA0080000, 15.5 * 0x100000)), FIELDS), /outside the fw region/);
	const low = makeElf(0xA0080100, [{ address: 0xA0000000, data: new Uint8Array(16) }]);
	assert.throws(() => makeImage(el71, readElf(low), FIELDS), /outside the fw region/);
	const inHeader = makeElf(0xA0080100, [{ address: 0xA0080040, data: new Uint8Array(0x200).fill(0x5A) }]);
	assert.throws(() => makeImage(el71, readElf(inHeader), FIELDS), /inside the header/);
	const badEntry = makeElf(0xA0080010, [{ address: 0xA0080100, data: new Uint8Array(16) }]);
	assert.throws(() => makeImage(el71, readElf(badEntry), FIELDS), /entry A0080010/);
	assert.throws(() => readElf(new Uint8Array(100)), /not an ELF/);
});

test('image_into_apps (D111): an EL71 image past 7.5 MiB is made and checked, an S75 one refused', () => {
	const big = readElf(dummyElf(0xA0080000, 8 * 0x100000));
	const image = makeImage(el71, big, FIELDS);
	assert.ok(image.length > 7.5 * 0x100000);
	assert.equal(checkImage(image, el71).imageSize, image.length);
	assert.throws(() => makeImage({ ...s75, image: undefined }, big, FIELDS), /outside the fw region/);
});

test('an ELF whose header area is reserved as zeros or matches is accepted', () => {
	const zeros = makeElf(0xA0080100, [{ address: 0xA0080000, data: new Uint8Array(0x200) }]);
	assert.equal(makeImage(el71, readElf(zeros), FIELDS).length, 0x200);
});

test('checkImage refuses images for another board, damaged or oversized ones', () => {
	const image = dummyImage(el71);
	assert.throws(() => checkImage(image, { ...s75, image: undefined }), /is for board "el71", not "s75"/);

	const damaged = Uint8Array.from(image);
	damaged[0x800] ^= 1;
	assert.throws(() => checkImage(damaged, el71), /SHA-256 doesn't match/);

	const truncated = image.subarray(0, 0x800);
	assert.throws(() => checkImage(truncated, el71), /its header says/);

	assert.throws(() => checkImage(new Uint8Array(0x200).fill(0xFF), el71), /no FW89 header/);

	const { board: other } = testBoard();
	assert.throws(() => checkImage(new Uint8Array(0x80001), other), /the fw region holds 524288/);
	assert.throws(() => checkImage(new Uint8Array(15.5 * 0x100000 + 4), el71), /the fw region and the apps region after it hold 16252928/);
	assert.throws(() => checkImage(new Uint8Array(7.5 * 0x100000 + 4), { ...s75, image: undefined }), /the fw region holds 7864320/);

	const remapped = { ...el71, flash: { ...el71.flash, mapVersion: 6 } };
	assert.throws(() => checkImage(image, remapped), /flash map \(version 5\) differs/);

	// A version 1 header (flash map 4 and before) is refused: such an image is rebuilt.
	const old = Uint8Array.from(image);
	old[0x44] = 1;
	rehash(old);
	assert.throws(() => checkImage(old, el71), /header version 1; this tool knows version 2/);

	const noCjkt = Uint8Array.from(image);
	noCjkt[0x3C] = 0;
	rehash(noCjkt);
	assert.throws(() => checkImage(noCjkt, el71), /no "CJKT"/);

	const direct = Uint8Array.from(image);
	new DataView(direct.buffer).setUint32(0x38, 0xA0080100, true);
	rehash(direct);
	assert.throws(() => checkImage(direct, el71), /lacks the dual entry/);
});

test('writeHeader is what mkimage uses', () => {
	const image = new Uint8Array(0x400).fill(0xFF);
	writeHeader(image, el71, 0xA0080200, FIELDS);
	assert.equal(checkImage(image, el71).imageSize, 0x400);
});

// Updates the hash after a deliberate change, so that the check under test is the one that fires.
function rehash(image: Uint8Array): void {
	image.set(Buffer.from(imageHash(image), 'hex'), 0x64);
}
