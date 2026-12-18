// SPDX-License-Identifier: MIT
// The FW89 image header (architecture section 4; byte layout in tools/fw89img/README.md).
import { type Board, type Region, IMAGE_KINDS, MAX_REGIONS, imageRoom, imageRoomText, regionOf } from './board.ts';
import { ascii, fail, hex, putAscii, sha256, view } from './util.ts';

export const LDR_PC_PC_M4 = 0xE51FF004;
export const CJKT = 0x544B4A43;
export const ENTRY_POINTER = 0x38;
export const CJKT_OFFSET = 0x3C;
export const HEADER_OFFSET = 0x40;
export const HEADER_END = 0x100;
export const MAGIC = 'FW89';
export const HEADER_VERSION = 1;

const O = {
	magic: 0x40,
	headerVersion: 0x44,
	regionCount: 0x45,
	mapVersion: 0x46,
	fwVersion: 0x48,
	gitId: 0x4C,
	flags: 0x50,
	hardwareId: 0x52,
	board: 0x54,
	imageSize: 0x5C,
	stock: 0x60,
	sha256: 0x64,
	regions: 0x84,
} as const;
const BOARD_LENGTH = 8;
const REGION_SIZE = 12;

export const FLAG_DIRTY = 1 << 0;
export const FLAG_DEBUG = 1 << 1;
export const REGION_KEPT = 1 << 0;

const REGION_IDS: Record<string, number> = {
	BCORE: 0x01, EELITE: 0x02, EEFULL: 0x03,
	fw: 0x10, stock: 0x11, crashlog: 0x12, data: 0x13, spare: 0x14, apps: 0x15,
};
const REGION_NAMES = Object.fromEntries(Object.entries(REGION_IDS).map(([name, id]) => [id, name]));

export interface HeaderRegion {
	id: number;
	flags: number;
	start: number;
	size: number;
}

export interface Fw89Header {
	headerVersion: number;
	mapVersion: number;
	fwVersion: number;
	gitId: number;
	flags: number;
	hardwareId: number;
	board: string;
	imageSize: number;
	stock: number;
	sha256: string;
	regions: HeaderRegion[];
}

export interface HeaderFields {
	fwVersion: number;
	gitId: number;
	flags: number;
}

export function regionId(region: Region): number {
	return REGION_IDS[region.kind === 'kept' ? region.name : region.kind];
}

export function regionIdName(id: number): string {
	return REGION_NAMES[id] ?? `id 0x${hex(id, 2)}`;
}

// The regions the header lists: those the image places (IMAGE_KINDS), the same on every board of an
// image several phones share. Until map version 3 a one-board image listed every region; the S75's
// eleven no longer fit (D111).
export function boardRegions(board: Board): HeaderRegion[] {
	const regions = board.regions.filter((r) => IMAGE_KINDS.includes(r.kind));
	if (regions.length > MAX_REGIONS)
		fail(`${board.file}: the image header would list ${regions.length} regions; it has room for ${MAX_REGIONS}`);
	return [...regions].sort((a, b) => a.start - b.start).map((r) => ({
		id: regionId(r),
		flags: r.kind === 'kept' ? REGION_KEPT : 0,
		start: r.start,
		size: r.size,
	}));
}

export function versionNumber(text: string): number {
	const m = /^(\d+)\.(\d+)\.(\d+)$/.exec(text);
	if (!m || +m[1] > 0xFF || +m[2] > 0xFF || +m[3] > 0xFFFF)
		fail(`bad version "${text}": expected MAJOR.MINOR.PATCH (255.255.65535 at most)`);
	return ((+m[1] << 24) | (+m[2] << 16) | +m[3]) >>> 0;
}

export function versionText(value: number): string {
	return `${value >>> 24}.${(value >>> 16) & 0xFF}.${value & 0xFFFF}`;
}

// The image's SHA-256 with its own hash field taken as zeros.
export function imageHash(image: Uint8Array): string {
	const copy = Uint8Array.from(image);
	copy.fill(0, O.sha256, O.sha256 + 32);
	return sha256(copy);
}

// Fills in 0x00-0xFF: both entry forms (architecture section 4) and the FW89 header.
export function writeHeader(image: Uint8Array, board: Board, entry: number, fields: HeaderFields): void {
	const fw = regionOf(board, 'fw');
	const v = view(image);
	image.fill(0xFF, 0, HEADER_END);
	v.setUint32(0x00, LDR_PC_PC_M4, true);
	v.setUint32(0x04, entry, true);
	v.setUint32(ENTRY_POINTER, fw.start, true);
	v.setUint32(CJKT_OFFSET, CJKT, true);

	const regions = boardRegions(board);
	putAscii(image, O.magic, 4, MAGIC);
	v.setUint8(O.headerVersion, HEADER_VERSION);
	v.setUint8(O.regionCount, regions.length);
	v.setUint16(O.mapVersion, board.flash.mapVersion, true);
	v.setUint32(O.fwVersion, fields.fwVersion, true);
	v.setUint32(O.gitId, fields.gitId, true);
	v.setUint16(O.flags, fields.flags, true);
	// A shared image has no one hardware ID: the firmware checks the phone's at start (D84).
	v.setUint16(O.hardwareId, board.image ? 0 : board.hardwareId, true);
	putAscii(image, O.board, BOARD_LENGTH, board.image ?? board.name);
	v.setUint32(O.imageSize, image.length, true);
	v.setUint32(O.stock, regionOf(board, 'stock').start, true);
	regions.forEach((r, i) => {
		const at = O.regions + i * REGION_SIZE;
		v.setUint8(at, r.id);
		v.setUint8(at + 1, r.flags);
		v.setUint16(at + 2, 0, true);
		v.setUint32(at + 4, r.start, true);
		v.setUint32(at + 8, r.size, true);
	});
	image.set(Buffer.from(imageHash(image), 'hex'), O.sha256);
}

// The FW89 header of an image or firmware slot, or undefined when there is none.
export function readHeader(image: Uint8Array): Fw89Header | undefined {
	if (image.length < HEADER_END || ascii(image, O.magic, 4) !== MAGIC)
		return undefined;
	const v = view(image);
	const count = Math.min(v.getUint8(O.regionCount), MAX_REGIONS);
	const regions: HeaderRegion[] = [];
	for (let i = 0; i < count; i++) {
		const at = O.regions + i * REGION_SIZE;
		regions.push({
			id: v.getUint8(at),
			flags: v.getUint8(at + 1),
			start: v.getUint32(at + 4, true),
			size: v.getUint32(at + 8, true),
		});
	}
	return {
		headerVersion: v.getUint8(O.headerVersion),
		mapVersion: v.getUint16(O.mapVersion, true),
		fwVersion: v.getUint32(O.fwVersion, true),
		gitId: v.getUint32(O.gitId, true),
		flags: v.getUint16(O.flags, true),
		hardwareId: v.getUint16(O.hardwareId, true),
		board: ascii(image, O.board, BOARD_LENGTH),
		imageSize: v.getUint32(O.imageSize, true),
		stock: v.getUint32(O.stock, true),
		sha256: Buffer.from(image.subarray(O.sha256, O.sha256 + 32)).toString('hex'),
		regions,
	};
}

export interface EntryForms {
	pointer: number;
	cjkt: boolean;
	// The target of an `ldr pc, [pc, #-4]` at 0x00, if there is one.
	trampoline?: number;
	// Where the bootcore ends up.
	entry: number;
}

// How the bootcore enters a firmware slot (doc/research/flash-and-boot.md, "How the firmware is
// started"): through the pointer at 0x38, which may lead to the trampoline at 0x00.
export function entryForms(slot: Uint8Array, slotAddress: number): EntryForms {
	const v = view(slot);
	const pointer = v.getUint32(ENTRY_POINTER, true);
	const forms: EntryForms = { pointer, cjkt: v.getUint32(CJKT_OFFSET, true) === CJKT, entry: pointer };
	if (v.getUint32(0, true) === LDR_PC_PC_M4) {
		forms.trampoline = v.getUint32(4, true);
		if (pointer === slotAddress)
			forms.entry = forms.trampoline;
	}
	return forms;
}

// Step 3 of build-flash: the image must be a FW89 image for this board and intact.
export function checkImage(image: Uint8Array, board: Board, what = 'image'): Fw89Header {
	const fw = regionOf(board, 'fw');
	if (image.length > imageRoom(board))
		fail(`${what} is ${image.length} bytes; ${imageRoomText(board)}`);
	const header = readHeader(image);
	if (!header)
		fail(`${what} has no FW89 header (no "${MAGIC}" at 0x${hex(O.magic, 2)}); make it with fw89img mkimage`);
	if (header.headerVersion !== HEADER_VERSION)
		fail(`${what} has header version ${header.headerVersion}; this tool knows version ${HEADER_VERSION}`);
	const name = board.image ?? board.name;
	if (header.board !== name)
		fail(`${what} is for ${board.image ? 'image' : 'board'} "${header.board}", not "${name}"${board.image ? ` (board ${board.name})` : ''}`);
	if (header.imageSize !== image.length)
		fail(`${what} is ${image.length} bytes but its header says ${header.imageSize}`);
	const hash = imageHash(image);
	if (header.sha256 !== hash)
		fail(`${what}'s SHA-256 doesn't match its header (header ${header.sha256}, data ${hash}): the image is damaged`);
	if (!board.image && board.hardwareId && header.hardwareId !== board.hardwareId)
		fail(`${what} expects hardware ID ${header.hardwareId}, the board ${board.hardwareId}`);
	if (header.stock !== regionOf(board, 'stock').start)
		fail(`${what} looks for the stock region at ${hex(header.stock)}, the board has it at ${hex(regionOf(board, 'stock').start)}`);
	const expected = boardRegions(board);
	const same = header.mapVersion === board.flash.mapVersion && header.regions.length === expected.length
		&& header.regions.every((r, i) => r.id === expected[i].id && r.flags === expected[i].flags
			&& r.start === expected[i].start && r.size === expected[i].size);
	if (!same)
		fail(`${what}'s flash map (version ${header.mapVersion}) differs from ${board.file} (version ${board.flash.mapVersion}); rebuild the image`);

	const forms = entryForms(image, fw.start);
	if (!forms.cjkt)
		fail(`${what} has no "CJKT" at 0x3C, so the bootcore wouldn't start it`);
	if (forms.pointer !== fw.start || forms.trampoline === undefined)
		fail(`${what} lacks the dual entry: 0x38 must hold ${hex(fw.start)} and 0x00 the trampoline`);
	if (forms.entry < fw.start + HEADER_END || forms.entry >= fw.start + image.length || forms.entry % 4)
		fail(`${what}'s entry ${hex(forms.entry)} isn't an ARM address inside the image after the header`);
	return header;
}
