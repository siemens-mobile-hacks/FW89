// SPDX-License-Identifier: MIT
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parse } from 'smol-toml';
import { fail, hex } from './util.ts';

export const REPO_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '../../..');
export const DEFAULT_BOARDS = join(REPO_ROOT, 'boards');

export const KINDS = ['kept', 'fw', 'apps', 'data', 'spare'] as const;
export type RegionKind = typeof KINDS[number];
export const KEPT_NAMES = ['BCORE', 'EELITE', 'EEFULL'] as const;
// Kinds a board has exactly one region of; it has one or more apps regions (D111).
const SINGLE_KINDS: RegionKind[] = ['fw', 'data'];
// The bootcore jumps through the word at 0xA0080038 (doc/hw/boot-handover.md).
export const FW_SLOT_OFFSET = 0x80000;
// Installed packages call the firmware and are called by it with ARM BL (D43, D111).
export const BL_REACH = 32 * 0x100000;
// The image header has room for this many regions (header.ts): all of a one-board image's, only
// IMAGE_KINDS of a shared image's. A board itself may have a few more.
export const MAX_REGIONS = 10;
const MAX_BOARD_REGIONS = 16;

export interface Region {
	name: string;
	kind: RegionKind;
	start: number;
	size: number;
}

export interface Board {
	name: string;
	file: string;
	// imageIntoApps: the image may run past the fw region into the apps region right after it,
	// whose apps area then starts after the image's end (D111: the EL71/E71).
	// appsMin, appsMax: where the phone may end its apps area and start /data (D154); PC files end
	// at appsMin.
	flash: { base: number; size: number; block: number; mapVersion: number; appsMin: number; appsMax: number; imageIntoApps: boolean };
	regions: Region[];
	bootcore: { name: string; version: number };
	// 0 when the board file doesn't give one.
	hardwareId: number;
	// The id of the image the board shares with other phones (boards/images.toml, D84): the
	// firmware finds the phone at start, so the image header names the image, not the board.
	image?: string;
}

// boards/images.toml: the images of more than one board.
export const IMAGES_FILE = 'images.toml';
// What an image shares among its boards (tools/boardgen/emit.py, Image): the regions FW89 places.
export const IMAGE_KINDS: RegionKind[] = ['fw', 'apps'];

// The id of the multi-board image NAME is in, from DIR's images.toml, if any.
export function sharedImageOf(name: string, dir = DEFAULT_BOARDS): string | undefined {
	const file = join(dir, IMAGES_FILE);
	if (!existsSync(file))
		return undefined;
	let doc: Table;
	try {
		doc = parse(readFileSync(file, 'utf8')) as Table;
	} catch (error) {
		fail(`${file}: ${(error as Error).message}`);
	}
	const images = (doc.image ?? {}) as Record<string, Table>;
	for (const [image, table] of Object.entries(images)) {
		const boards = table.boards;
		if (Array.isArray(boards) && boards.length > 1 && boards.includes(name))
			return str(table, 'id', `${file} [image.${image}]`);
	}
	return undefined;
}

type Table = Record<string, unknown>;

function int(table: Table, key: string, where: string, min = 0, max = 0xFFFFFFFF): number {
	let value = table[key];
	if (typeof value === 'bigint')
		value = Number(value);
	if (typeof value !== 'number' || !Number.isInteger(value))
		fail(`${where}: "${key}" must be an integer`);
	if (value < min || value > max)
		fail(`${where}: "${key}" = ${value} is out of range`);
	return value;
}

function str(table: Table, key: string, where: string): string {
	const value = table[key];
	if (typeof value !== 'string')
		fail(`${where}: "${key}" must be a string`);
	return value;
}

function sub(table: Table, key: string, where: string): Table {
	const value = table[key];
	if (typeof value !== 'object' || value === null || Array.isArray(value))
		fail(`${where}: [${key}] is missing`);
	return value as Table;
}

export function boardFile(name: string, dir = DEFAULT_BOARDS): string {
	if (!/^[a-z0-9_-]+$/.test(name))
		fail(`bad board name "${name}"`);
	const file = join(dir, `${name}.toml`);
	if (!existsSync(file))
		fail(`no board "${name}": ${file} doesn't exist`);
	return file;
}

export function loadBoard(name: string, dir = DEFAULT_BOARDS): Board {
	const file = boardFile(name, dir);
	let doc: Table;
	try {
		doc = parse(readFileSync(file, 'utf8')) as Table;
	} catch (error) {
		fail(`${file}: ${(error as Error).message}`);
	}
	const board = checkBoard(name, file, doc);
	const image = sharedImageOf(name, dir);
	if (image !== undefined)
		board.image = image;
	return board;
}

// The flashmap.json format boardgen writes (tools/boardgen/README.md).
export const FLASHMAP_FORMAT = 1;

// boardgen's flashmap.json: the board file's keys, already merged and checked by boardgen.
export function loadFlashmap(file: string): Board {
	let doc: unknown;
	try {
		doc = JSON.parse(readFileSync(file, 'utf8'));
	} catch (error) {
		const e = error as NodeJS.ErrnoException;
		fail(`${file}: ${e.code ?? e.message}`);
	}
	if (typeof doc !== 'object' || doc === null || Array.isArray(doc))
		fail(`${file}: not a flashmap.json`);
	const table = doc as Table;
	if (table.format !== FLASHMAP_FORMAT)
		fail(`${file}: flashmap format ${String(table.format)}; fw89img reads format ${FLASHMAP_FORMAT}`);
	if (typeof table.board !== 'string' || !/^[a-z0-9_-]+$/.test(table.board))
		fail(`${file}: "board" must be a board name`);
	const board = checkBoard(table.board, file, table);
	if (table.image !== undefined)
		board.image = str(table, 'image', file);
	return board;
}

export function checkBoard(name: string, file: string, doc: Table): Board {
	const flashTable = sub(doc, 'flash', file);
	const flash = {
		base: int(flashTable, 'base', `${file} [flash]`),
		size: int(flashTable, 'size', `${file} [flash]`, 1),
		block: int(flashTable, 'block', `${file} [flash]`, 0x1000),
		mapVersion: int(flashTable, 'map_version', `${file} [flash]`, 1, 0xFFFF),
		appsMin: int(flashTable, 'apps_min', `${file} [flash]`),
		appsMax: int(flashTable, 'apps_max', `${file} [flash]`),
		imageIntoApps: false,
	};
	if (flashTable.image_into_apps !== undefined) {
		if (typeof flashTable.image_into_apps !== 'boolean')
			fail(`${file} [flash]: "image_into_apps" must be true or false`);
		flash.imageIntoApps = flashTable.image_into_apps;
	}
	if (flash.block & (flash.block - 1))
		fail(`${file}: the erase block 0x${hex(flash.block, 0)} isn't a power of two`);

	const list = flashTable.region;
	if (!Array.isArray(list) || !list.length)
		fail(`${file}: the flash map has no [[flash.region]]`);
	const regions: Region[] = list.map((entry: Table, i: number) => {
		const where = `${file} [[flash.region]] #${i + 1}`;
		const kind = str(entry, 'kind', where);
		if (!(KINDS as readonly string[]).includes(kind))
			fail(`${where}: unknown kind "${kind}" (kinds: ${KINDS.join(', ')})`);
		return {
			name: str(entry, 'name', where),
			kind: kind as RegionKind,
			start: int(entry, 'start', where),
			size: int(entry, 'size', where, 1),
		};
	});
	checkMap(file, flash, regions);

	const bootTable = sub(doc, 'bootcore', file);
	const bootcore = {
		name: str(bootTable, 'name', `${file} [bootcore]`),
		version: int(bootTable, 'version', `${file} [bootcore]`, 0, 0xFFFF),
	};

	return {
		name, file, flash, regions, bootcore,
		hardwareId: doc.hardware_id === undefined ? 0 : int(doc, 'hardware_id', file, 0, 0xFFFF),
	};
}

function checkMap(file: string, flash: Board['flash'], regions: Region[]): void {
	const names = new Set<string>();
	for (const r of regions) {
		if (!/^[A-Za-z0-9_]{1,16}$/.test(r.name))
			fail(`${file}: bad region name "${r.name}"`);
		if (names.has(r.name))
			fail(`${file}: region "${r.name}" is listed twice`);
		names.add(r.name);
		if (r.kind === 'kept' && !(KEPT_NAMES as readonly string[]).includes(r.name))
			fail(`${file}: "${r.name}" can't be kept: only ${KEPT_NAMES.join(', ')} are`);
		if ((r.start - flash.base) % flash.block || r.size % flash.block)
			fail(`${file}: region "${r.name}" isn't aligned to the 0x${hex(flash.block, 0)} erase block`);
	}
	for (const name of KEPT_NAMES) {
		if (!regions.some((r) => r.name === name && r.kind === 'kept'))
			fail(`${file}: kept region ${name} is missing`);
	}
	for (const kind of SINGLE_KINDS) {
		const count = regions.filter((r) => r.kind === kind).length;
		if (count !== 1)
			fail(`${file}: the map needs exactly one "${kind}" region, not ${count}`);
	}
	if (!regions.some((r) => r.kind === 'apps'))
		fail(`${file}: the map needs at least one "apps" region`);
	if (regions.length > MAX_BOARD_REGIONS)
		fail(`${file}: ${regions.length} regions; a board has at most ${MAX_BOARD_REGIONS}`);

	const sorted = [...regions].sort((a, b) => a.start - b.start);
	let at = flash.base;
	for (const r of sorted) {
		if (r.start > at)
			fail(`${file}: gap in the flash map at ${hex(at)}-${hex(r.start - 1)}`);
		if (r.start < at)
			fail(`${file}: region "${r.name}" at ${hex(r.start)} overlaps the one before it`);
		at = r.start + r.size;
	}
	if (at !== flash.base + flash.size)
		fail(`${file}: the flash map ends at ${hex(at)}, the flash at ${hex(flash.base + flash.size)}`);

	const fw = regions.find((r) => r.kind === 'fw')!;
	if (fw.start !== flash.base + FW_SLOT_OFFSET)
		fail(`${file}: the fw region must start at ${hex(flash.base + FW_SLOT_OFFSET)}, where the bootcore starts the firmware`);
	for (const apps of regions.filter((r) => r.kind === 'apps')) {
		if (Math.max(apps.start + apps.size, fw.start + fw.size) - Math.min(apps.start, fw.start) > BL_REACH)
			fail(`${file}: the apps region at ${hex(apps.start)} is out of BL reach of the fw region (32 MiB)`);
	}
	if (flash.imageIntoApps && !regions.some((r) => r.kind === 'apps' && r.start === fw.start + fw.size))
		fail(`${file}: image_into_apps needs an apps region right after the fw region`);
	const data = regions.find((r) => r.kind === 'data')!;
	if ((flash.appsMin - flash.base) % flash.block || (flash.appsMax - flash.base) % flash.block)
		fail(`${file}: apps_min and apps_max must be erase block addresses`);
	if (!(fw.start + fw.size < flash.appsMin && flash.appsMin <= data.start &&
			data.start <= flash.appsMax && flash.appsMax < data.start + data.size))
		fail(`${file}: apps_min and apps_max must lie around the start of the data region, ${hex(data.start)}`);
}

// The apps regions in address order (D111: together, the apps area).
export function appsRegions(board: Board): Region[] {
	return board.regions.filter((r) => r.kind === 'apps').sort((a, b) => a.start - b.start);
}

// The most bytes an image may have: the fw region, and with imageIntoApps the apps region after it.
export function imageRoom(board: Board): number {
	const fw = regionOf(board, 'fw');
	const next = board.flash.imageIntoApps ? appsRegions(board).find((r) => r.start === fw.start + fw.size) : undefined;
	return fw.size + (next?.size ?? 0);
}

export function imageRoomText(board: Board): string {
	const room = imageRoom(board);
	return `${board.flash.imageIntoApps ? 'the fw region and the apps region after it hold' : 'the fw region holds'} ${room} (0x${room.toString(16).toUpperCase()})`;
}

// The apps area's spans in PC files for an image of LENGTH bytes: the apps regions up to appsMin, the
// one after fw starting at the erase block after the image's end when the image runs into it (D111).
export function appsSpans(board: Board, length: number): Region[] {
	const fw = regionOf(board, 'fw');
	const end = fw.start + Math.ceil(length / board.flash.block) * board.flash.block;
	return appsRegions(board).flatMap((r) => {
		const start = r.start + r.size <= fw.start ? r.start : Math.max(r.start, end);
		const top = Math.min(r.start + r.size, board.flash.appsMin);
		return start < top ? [{ ...r, start, size: top - start }] : [];
	});
}

export function regionOf(board: Board, kind: RegionKind): Region {
	return board.regions.find((r) => r.kind === kind)!;
}

export function keptRegions(board: Board): Region[] {
	return board.regions.filter((r) => r.kind === 'kept');
}

// The file offset of an address in a fullflash that starts at the flash base.
export function offsetOf(board: Board, address: number): number {
	return address - board.flash.base;
}

export function listBoards(dir = DEFAULT_BOARDS): string[] {
	if (!existsSync(dir))
		return [];
	return readdirSync(dir).filter((f) => f.endsWith('.toml') && f !== IMAGES_FILE)
		.map((f) => f.slice(0, -5)).sort();
}
