// SPDX-License-Identifier: MIT
import { type Board, DEFAULT_BOARDS, keptRegions, listBoards, loadBoard, offsetOf, regionOf } from './board.ts';
import { type Bootcore, bootcoreText, readBootcore } from './flash.ts';
import { type EntryForms, type Fw89Header, FLAG_DEBUG, FLAG_DIRTY, REGION_KEPT, entryForms, readHeader, regionIdName, versionText } from './header.ts';
import { type StockEntry, STOCK_TYPES, readStock } from './stock.ts';
import { ascii, dataShare, hex, sha256, size } from './util.ts';

const SLOT = 0x80000;
const SLOT_ADDRESS = 0xA0080000;
// The stock firmware's model and vendor records (doc/research/flash-and-boot.md, "Emulator model
// detection").
const MODEL_RECORD = 0x8FC70;
const VENDOR_RECORD = 0x8FC80;

export interface Partition {
	name: string;
	start: number;
	size: number;
}

export interface InspectReport {
	file: string;
	size: number;
	sha256: string;
	bootcore: Bootcore;
	board?: string;
	boardFile?: string;
	modelRecord?: string;
	slot: EntryForms;
	fw89?: Fw89Header;
	kept: { name: string; start: number; size: number; share: number; sha256: string }[];
	map: { name: string; kind: string; start: number; size: number }[];
	stock?: StockEntry[];
	partitions?: Partition[];
	partitionsNote?: string;
}

// Phones of one platform share a bootcore (EL71 and S68): the stock model record decides.
export function matchBoard(data: Uint8Array, dir = DEFAULT_BOARDS): Board | undefined {
	const bootcore = readBootcore(data);
	const model = data.length >= VENDOR_RECORD + 16 && ascii(data, VENDOR_RECORD, 16) === 'SIEMENS'
		? ascii(data, MODEL_RECORD, 16).toLowerCase() : undefined;
	const matches = listBoards(dir).map((name) => loadBoard(name, dir)).filter((board) =>
		board.flash.size === data.length && board.bootcore.name === bootcore.name && board.bootcore.version === bootcore.version);
	return matches.find((board) => board.name === model) ?? matches[0];
}

// The stock firmware's own region table, through @sie-js/fw (for information only).
async function stockPartitions(data: Uint8Array): Promise<Partition[] | string> {
	let layout;
	try {
		const { analyzeFlashLayout } = await import('@sie-js/fw');
		layout = analyzeFlashLayout(Buffer.from(data.buffer, data.byteOffset, data.byteLength));
	} catch (error) {
		return `@sie-js/fw failed: ${(error as Error).message}`;
	}
	if (!layout)
		return 'no stock partition table found (normal for a FW89 flash)';
	const blocks = layout.flatBlocks.filter((b) => !b.name.startsWith('__')).sort((a, b) => a.start - b.start);
	const merged = new Map<string, Partition[]>();
	for (const b of blocks) {
		const list = merged.get(b.name) ?? [];
		const last = list.at(-1);
		if (last && b.start <= last.start + last.size)
			last.size = Math.max(last.size, b.start + b.size - last.start);
		else
			list.push({ name: b.name, start: b.start, size: b.size });
		merged.set(b.name, list);
	}
	return [...merged.values()].flat().sort((a, b) => a.start - b.start);
}

export async function inspect(file: string, data: Uint8Array, options: { board?: Board; boards?: string } = {}): Promise<InspectReport> {
	const board = options.board ?? matchBoard(data, options.boards);
	const report: InspectReport = {
		file,
		size: data.length,
		sha256: sha256(data),
		bootcore: readBootcore(data),
		slot: entryForms(data.subarray(SLOT, SLOT + 0x100), SLOT_ADDRESS),
		kept: [],
		map: [],
	};
	if (data.length >= VENDOR_RECORD + 16 && ascii(data, VENDOR_RECORD, 16) === 'SIEMENS')
		report.modelRecord = ascii(data, MODEL_RECORD, 16);
	report.fw89 = readHeader(data.subarray(SLOT, SLOT + 0x100));
	if (board) {
		report.board = board.name;
		report.boardFile = board.file;
		for (const r of keptRegions(board)) {
			const region = data.subarray(offsetOf(board, r.start), offsetOf(board, r.start + r.size));
			report.kept.push({ name: r.name, start: r.start, size: r.size, share: dataShare(region), sha256: sha256(region) });
		}
		report.map = board.regions.map(({ name, kind, start, size }) => ({ name, kind, start, size }));
		const stock = regionOf(board, 'stock');
		report.stock = readStock(data.subarray(offsetOf(board, stock.start), offsetOf(board, stock.start + stock.size)));
	}
	const partitions = await stockPartitions(data);
	if (typeof partitions === 'string')
		report.partitionsNote = partitions;
	else
		report.partitions = partitions;
	return report;
}

const range = (start: number, length: number) => `${hex(start)}-${hex(start + length - 1)}`;

export function formatReport(r: InspectReport): string {
	const out: string[] = [];
	const line = (text = '') => out.push(text);
	line(`file        ${r.file}`);
	line(`size        ${size(r.size)} (0x${hex(r.size, 0)})`);
	line(`sha256      ${r.sha256}`);
	line(`bootcore    ${bootcoreText(r.bootcore)}`);
	line(`model       ${r.board ? `${r.board} (${r.boardFile})` : 'unknown: no board file matches the size and bootcore'}`);
	if (r.modelRecord !== undefined)
		line(`            stock model record at 0x${hex(MODEL_RECORD, 0)}: "${r.modelRecord}"`);

	line();
	line(`firmware slot ${hex(SLOT_ADDRESS)}`);
	line(`  0x38 pointer     ${hex(r.slot.pointer)}  (the bootcore jumps through it)`);
	line(`  0x3C             ${r.slot.cjkt ? '"CJKT" (the bootcore starts the slot)' : 'no "CJKT": the bootcore will not start this slot'}`);
	line(`  0x00 trampoline  ${r.slot.trampoline === undefined ? 'none' : `ldr pc, [pc, #-4] -> ${hex(r.slot.trampoline)}`}`);
	line(`  entry            ${hex(r.slot.entry)}${r.slot.trampoline !== undefined && r.slot.pointer === SLOT_ADDRESS ? ' (0x38 leads to the trampoline)' : ' (directly through 0x38)'}`);
	if (r.fw89) {
		const h = r.fw89;
		const flags = [h.flags & FLAG_DIRTY ? 'dirty' : '', h.flags & FLAG_DEBUG ? 'debug' : ''].filter(Boolean).join(', ');
		line('  FW89 header');
		line(`    header v${h.headerVersion}, board "${h.board}", firmware ${versionText(h.fwVersion)}, git ${hex(h.gitId)}${flags ? ` (${flags})` : ''}`);
		line(`    hardware ID ${h.hardwareId || '(not set)'}, image ${h.imageSize} bytes, stock index at ${hex(h.stock)}`);
		line(`    sha256 ${h.sha256}`);
		line(`    flash map v${h.mapVersion}: ${h.regions.map((x) => `${regionIdName(x.id)}${x.flags & REGION_KEPT ? '(kept)' : ''} ${range(x.start, x.size)}`).join(', ')}`);
	} else {
		line('  FW89 header      none (stock firmware)');
	}

	if (r.board) {
		line();
		line(`kept regions (never written)`);
		for (const k of r.kept)
			line(`  ${k.name.padEnd(8)} ${range(k.start, k.size)}  ${size(k.size).padStart(8)}  ${(k.share * 100).toFixed(1).padStart(5)} % data  sha256 ${k.sha256.slice(0, 16)}`);
		line();
		line(`FW89 flash map (${r.boardFile})`);
		for (const m of r.map)
			line(`  ${m.name.padEnd(8)} ${range(m.start, m.size)}  ${size(m.size).padStart(8)}  ${m.kind}`);
		if (r.stock) {
			line();
			line('stock region index');
			for (const e of r.stock)
				line(`  ${e.name.padEnd(16)} ${STOCK_TYPES[e.type] ?? `type ${e.type}`}, param 0x${hex(e.param, 4)}, ${e.length} bytes at +0x${hex(e.offset, 0)}, from ${hex(e.source)}, sha256 ${e.sha256.slice(0, 16)}`);
		}
	}

	line();
	line('stock partitions (the stock firmware\'s own table, for information; FW89 ignores it)');
	if (r.partitions) {
		for (const p of r.partitions)
			line(`  ${p.name.padEnd(8)} ${range(p.start, p.size)}  ${size(p.size).padStart(10)}`);
	} else {
		line(`  ${r.partitionsNote}`);
	}
	return out.join('\n') + '\n';
}

export function reportJson(r: InspectReport): string {
	return JSON.stringify(r, null, 2) + '\n';
}
