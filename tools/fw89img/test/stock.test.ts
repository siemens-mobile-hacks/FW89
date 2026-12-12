// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { streamStartsAt, walkStream } from '../src/dsp.ts';
import { TYPE_DSP_STREAM, buildStock, readStock } from '../src/stock.ts';
import { sha256 } from '../src/util.ts';
import { dspStream } from './helpers.ts';

test('a DSP stream is parsed up to its BRANCH', () => {
	const flash = new Uint8Array(0x100).fill(0xEE);
	flash.set(dspStream(), 0x10);
	assert.deepEqual(walkStream(flash, 0x10, 0xA0000010), { length: 26, pload: 3, dload: 2, branch: 0x20, records: 3 });
	assert.ok(streamStartsAt(flash, 0x10), 'it starts with a PLOAD to P:0000');
	assert.ok(!streamStartsAt(flash, 0x16), 'a DLOAD is no start');
});

test('anything else at the stream address is no stream, with the reason', () => {
	assert.match(walkStream(new Uint8Array(0x100).fill(0xFF), 0, 0xA0C83C18) as string, /type 0xFFFF.*no stream at this address/);
	const huge = new Uint8Array(0x100);
	huge.set([0, 0, 0x20, 0, 0x01, 0x20]);
	assert.match(walkStream(huge, 0, 0xA0000000) as string, /not a valid record/);
	const endless = new Uint8Array(257 * 6);
	assert.match(walkStream(endless, 0, 0xA0000000) as string, /no BRANCH within 256/);
	const cut = dspStream().subarray(0, 20);
	assert.match(walkStream(cut, 0, 0xA0000000) as string, /runs past the end/);
});

test('the stock index round trip', () => {
	const stream = dspStream();
	const region = buildStock([{ name: 'dsp-stream', type: TYPE_DSP_STREAM, param: 0x0801, source: 0xA0C83C18, data: stream }], 0x10000);
	assert.equal(Buffer.from(region.subarray(0, 4)).toString(), 'F89S');
	const [entry, ...rest] = readStock(region)!;
	assert.equal(rest.length, 0);
	assert.deepEqual(entry, { name: 'dsp-stream', type: 1, param: 0x0801, offset: 0x100, length: stream.length, source: 0xA0C83C18, sha256: sha256(stream) });
	assert.deepEqual(region.subarray(entry.offset, entry.offset + entry.length), stream);
	assert.ok(region.subarray(entry.offset + entry.length).every((b) => b === 0xFF));
	assert.equal(readStock(new Uint8Array(0x100).fill(0xFF)), undefined);
});

test('blobs that don\'t fit the stock region are refused', () => {
	assert.throws(() => buildStock([{ name: 'big', type: 1, param: 0, source: 0, data: new Uint8Array(0x10000) }], 0x10000), /too small for "big"/);
});
