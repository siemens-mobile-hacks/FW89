// SPDX-License-Identifier: MIT
// The stock region (doc/decisions.md D19): vendor code copied from the user's fullflash at build
// time, behind a small index. Byte layout in tools/fw89img/README.md.
import { ascii, fail, putAscii, sha256, view } from './util.ts';

export const STOCK_MAGIC = 'F89S';
export const STOCK_VERSION = 1;
const INDEX_HEADER = 0x10;
const ENTRY_SIZE = 0x40;
const NAME_LENGTH = 16;
const BLOB_ALIGN = 0x100;

export const STOCK_TYPES: Record<number, string> = { 1: 'DSP startup stream', 2: 'MIDI bank', 3: 'NTC table', 4: 'audio script', 5: 'SRT tones' };
export const TYPE_DSP_STREAM = 1;
export const TYPE_MIDI_BANK = 2;
export const TYPE_NTC_TABLE = 3;
export const TYPE_AUDIO_SCRIPT = 4;
export const TYPE_SRT_TONES = 5;

export interface StockBlob {
	name: string;
	type: number;
	// Type-specific: the DSP mask ROM revision for a DSP stream, the instrument table's length in
	// 16-bit words for a MIDI bank, the script's version (header word 0) for an audio script.
	param: number;
	// The address in the stock firmware it was copied from.
	source: number;
	data: Uint8Array;
}

export interface StockEntry {
	name: string;
	type: number;
	param: number;
	offset: number;
	length: number;
	source: number;
	sha256: string;
}

const align = (value: number) => (value + BLOB_ALIGN - 1) & ~(BLOB_ALIGN - 1);

// The region's contents: the index, then each blob. Unused space stays 0xFF.
export function buildStock(blobs: StockBlob[], regionSize: number): Uint8Array {
	const region = new Uint8Array(regionSize).fill(0xFF);
	const v = view(region);
	putAscii(region, 0, 4, STOCK_MAGIC);
	v.setUint16(4, STOCK_VERSION, true);
	v.setUint16(6, blobs.length, true);
	const indexSize = INDEX_HEADER + blobs.length * ENTRY_SIZE;
	v.setUint32(8, indexSize, true);
	let offset = align(indexSize);
	blobs.forEach((blob, i) => {
		if (offset + blob.data.length > regionSize)
			fail(`the stock region (${regionSize} bytes) is too small for "${blob.name}" (${blob.data.length} bytes)`);
		const at = INDEX_HEADER + i * ENTRY_SIZE;
		putAscii(region, at, NAME_LENGTH, blob.name);
		v.setUint16(at + 16, blob.type, true);
		v.setUint16(at + 18, blob.param, true);
		v.setUint32(at + 20, offset, true);
		v.setUint32(at + 24, blob.data.length, true);
		v.setUint32(at + 28, blob.source, true);
		region.set(Buffer.from(sha256(blob.data), 'hex'), at + 32);
		region.set(blob.data, offset);
		offset = align(offset + blob.data.length);
	});
	return region;
}

// The index of a stock region, or undefined when the region holds none.
export function readStock(region: Uint8Array): StockEntry[] | undefined {
	if (region.length < INDEX_HEADER || ascii(region, 0, 4) !== STOCK_MAGIC)
		return undefined;
	const v = view(region);
	const count = v.getUint16(6, true);
	const entries: StockEntry[] = [];
	for (let i = 0; i < count && INDEX_HEADER + (i + 1) * ENTRY_SIZE <= region.length; i++) {
		const at = INDEX_HEADER + i * ENTRY_SIZE;
		entries.push({
			name: ascii(region, at, NAME_LENGTH),
			type: v.getUint16(at + 16, true),
			param: v.getUint16(at + 18, true),
			offset: v.getUint32(at + 20, true),
			length: v.getUint32(at + 24, true),
			source: v.getUint32(at + 28, true),
			sha256: Buffer.from(region.subarray(at + 32, at + 64)).toString('hex'),
		});
	}
	return entries;
}
