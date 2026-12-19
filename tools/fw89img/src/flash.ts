// SPDX-License-Identifier: MIT
// Building and checking flashes in memory. File handling is in cli.ts.
import { type Board, IMAGE_KINDS, keptRegions, offsetOf, regionOf } from './board.ts';
import { checkImage } from './header.ts';
import { ascii, fail, hex, isErased, size, view } from './util.ts';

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

// The stock firmware's model and vendor records (doc/research/flash-and-boot.md, "Emulator model
// detection").
export const MODEL_RECORD = 0x8FC70;
const VENDOR_RECORD = 0x8FC80;

export function modelRecord(data: Uint8Array): string | undefined {
	if (data.length < VENDOR_RECORD + 16)
		return undefined;
	const vendor = ascii(data, VENDOR_RECORD, 16);
	return vendor === 'SIEMENS' || vendor === 'BENQ-SIEMENS' ? ascii(data, MODEL_RECORD, 16) : undefined;
}

// These model tags survive installation. BC85 v0300 alone identifies three phones.
export function bootcoreModel(data: Uint8Array, core: Bootcore): string | undefined {
	const offset = core.name === 'BC85' ? 0x3E000 : core.name === 'BC75' ? 0x210 : undefined;
	if (offset === undefined || offset + 8 > data.length)
		return undefined;
	const tag = ascii(data, offset, 8);
	return /^[A-Z][A-Z0-9]{1,7}$/.test(tag) ? tag : undefined;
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
	const retained = bootcoreModel(base, bootcore);
	const stock = modelRecord(base);
	if ((retained && retained.toLowerCase() !== board.name) || (stock && stock.toLowerCase() !== board.name))
		fail(`the base identifies bootcore model ${retained ?? '(none)'} and firmware model ${stock ?? '(none)'}: wrong board for "${board.name}"`);
	// Some E71s have no tag at 0x3E000 (doc/hw/board-e71.md fact 4); their stock record names them.
	if (bootcore.name === 'BC85' && board.flash.size === 64 * 0x100000 && !retained && !stock)
		fail('the base has neither a BC85 model tag nor a firmware model record: wrong board or damaged dump');
	for (const r of keptRegions(board)) {
		const at = offsetOf(board, r.start);
		if (isErased(base.subarray(at, at + r.size)))
			fail(`kept region ${r.name} (${hex(r.start)}-${hex(r.start + r.size - 1)}) of the base is blank: wrong board or a damaged dump`);
	}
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

// Another phone of the same image and its own backup (D84): the image carries every phone's stock
// data (D124), so one install file serves both once the two place the image's regions alike.
export interface OtherPhone {
	base: Uint8Array;
	board: Board;
}

export function checkOther(other: OtherPhone, board: Board): void {
	if (!board.image || other.board.image !== board.image)
		fail(`board "${other.board.name}" doesn't share board "${board.name}"'s image: one install file can't serve both`);
	for (const kind of IMAGE_KINDS) {
		const place = (b: Board) => JSON.stringify(b.regions.filter((r) => r.kind === kind).map((r) => [r.start, r.size]));
		if (place(board) !== place(other.board))
			fail(`boards "${board.name}" and "${other.board.name}" place region ${kind} differently`);
	}
	checkBase(other.base, other.board);
}

export interface BuildInput {
	base: Uint8Array;
	board: Board;
	image: Uint8Array;
	dataImage?: Uint8Array;
	also?: OtherPhone[];
}

export function buildFlash({ base, board, image, dataImage, also }: BuildInput): Uint8Array {
	checkBase(base, board);
	for (const other of also ?? [])
		checkOther(other, board);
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
	if (dataImage)
		flash.set(dataImage, offsetOf(board, data.start));

	const mismatches = verifyKept(base, flash, board);
	if (mismatches.length)
		fail(mismatchText(mismatches));
	return flash;
}
