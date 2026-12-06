// SPDX-License-Identifier: MIT
// Building and checking flashes in memory. File handling is in cli.ts.
import { type Board, keptRegions, offsetOf, regionOf } from './board.ts';
import { parseStream } from './dsp.ts';
import { checkImage } from './header.ts';
import { type StockBlob, TYPE_DSP_STREAM, buildStock } from './stock.ts';
import { ascii, fail, hex, isErased, sha256, size, view } from './util.ts';

// Where the bootcore keeps its name and version (web-tools' and node-sie-ffs' fullflash readers;
// checked in EL71v45 and S75v40lg1): the name at 0x870 (SGOLD2) or 0xC70 (ELKA), the version as a
// little-endian 16-bit word at 0x200 or 0x1200, followed by "LS".
const BOOTCORE_NAME_OFFSETS = [0x870, 0xC70];
const BOOTCORE_VERSION_OFFSETS = [0x200, 0x1200];

export interface Bootcore {
	name?: string;
	version?: number;
}

export function readBootcore(data: Uint8Array): Bootcore {
	const bootcore: Bootcore = {};
	for (const offset of BOOTCORE_NAME_OFFSETS) {
		const name = data.length > offset + 8 ? ascii(data, offset, 8) : '';
		if (/^BC[0-9A-Z]{2,6}$/.test(name)) {
			bootcore.name = name;
			break;
		}
	}
	for (const offset of BOOTCORE_VERSION_OFFSETS) {
		if (data.length > offset + 4 && data[offset + 2] === 0x4C && data[offset + 3] === 0x53) {
			bootcore.version = view(data).getUint16(offset, true);
			break;
		}
	}
	return bootcore;
}

export function bootcoreText(b: Bootcore): string {
	return `${b.name ?? '(no name)'} v${b.version === undefined ? '(none)' : hex(b.version, 4)}`;
}

// Step 1: the base must be a dump of this board's phone. The stock partition table is not read.
export function checkBase(base: Uint8Array, board: Board): void {
	if (base.length !== board.flash.size)
		fail(`the base is ${base.length} bytes, but board "${board.name}" has a ${size(board.flash.size)} flash: wrong board or not a full dump`);
	const bootcore = readBootcore(base);
	if (bootcore.name !== board.bootcore.name || bootcore.version !== board.bootcore.version)
		fail(`the base's bootcore is ${bootcoreText(bootcore)}, board "${board.name}" expects ${bootcoreText(board.bootcore)}: wrong board?`);
	for (const r of keptRegions(board)) {
		const at = offsetOf(board, r.start);
		if (isErased(base.subarray(at, at + r.size)))
			fail(`kept region ${r.name} (${hex(r.start)}-${hex(r.start + r.size - 1)}) of the base is blank: wrong board or a damaged dump`);
	}
}

// Step 2: the vendor blobs for the stock region, each checked against the board's hashes.
export function extractStock(base: Uint8Array, board: Board, warn: (text: string) => void): StockBlob[] {
	const dsp = board.dsp;
	if (!dsp || !dsp.sha256.length) {
		warn(`board "${board.name}" accepts no DSP startup stream yet (${board.file} lists no hashes): the stock region stays erased`);
		return [];
	}
	const stream = parseStream(base, offsetOf(board, dsp.stream!), dsp.stream!);
	const at = offsetOf(board, dsp.stream!);
	const data = base.subarray(at, at + stream.length);
	const hash = sha256(data);
	if (!dsp.sha256.includes(hash))
		fail(`the DSP stream at ${hex(dsp.stream!)} (${stream.length} bytes) has SHA-256 ${hash}, which ${board.file} doesn't accept: another firmware version?`);
	return [{ name: 'dsp-stream', type: TYPE_DSP_STREAM, param: dsp.mask, source: dsp.stream!, data }];
}

export interface KeptMismatch {
	region: string;
	first: number;
	count: number;
}

// Step 5 (and `verify`): every kept region byte-identical to the base.
export function verifyKept(base: Uint8Array, flash: Uint8Array, board: Board): KeptMismatch[] {
	if (flash.length !== base.length)
		fail(`the flash is ${flash.length} bytes, the base ${base.length}`);
	const mismatches: KeptMismatch[] = [];
	for (const r of keptRegions(board)) {
		const at = offsetOf(board, r.start);
		let first = -1;
		let count = 0;
		for (let i = at; i < at + r.size; i++) {
			if (flash[i] !== base[i]) {
				if (first < 0)
					first = r.start + i - at;
				count++;
			}
		}
		if (count)
			mismatches.push({ region: r.name, first, count });
	}
	return mismatches;
}

export function mismatchText(m: KeptMismatch[]): string {
	return m.map((x) => `kept region ${x.region} differs from the base in ${x.count} bytes, the first at ${hex(x.first)}`).join('; ');
}

export interface BuildInput {
	base: Uint8Array;
	board: Board;
	image: Uint8Array;
	dataImage?: Uint8Array;
	warn: (text: string) => void;
}

export function buildFlash({ base, board, image, dataImage, warn }: BuildInput): { flash: Uint8Array; blobs: StockBlob[] } {
	checkBase(base, board);
	const blobs = extractStock(base, board, warn);
	checkImage(image, board);
	const data = regionOf(board, 'data');
	if (dataImage && dataImage.length > data.size)
		fail(`the data image is ${dataImage.length} bytes; the data region holds ${data.size}`);

	const flash = Uint8Array.from(base);
	for (const r of board.regions) {
		if (r.kind !== 'kept')
			flash.fill(0xFF, offsetOf(board, r.start), offsetOf(board, r.start + r.size));
	}
	flash.set(image, offsetOf(board, regionOf(board, 'fw').start));
	if (blobs.length) {
		const stock = regionOf(board, 'stock');
		flash.set(buildStock(blobs, stock.size), offsetOf(board, stock.start));
	}
	if (dataImage)
		flash.set(dataImage, offsetOf(board, data.start));

	const mismatches = verifyKept(base, flash, board);
	if (mismatches.length)
		fail(mismatchText(mismatches));
	return { flash, blobs };
}
