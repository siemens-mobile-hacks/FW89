// SPDX-License-Identifier: MIT
// Building and checking flashes in memory. File handling is in cli.ts.
import { type Board, IMAGE_KINDS, keptRegions, offsetOf, regionOf } from './board.ts';
import { streamStartsAt, walkStream } from './dsp.ts';
import { checkImage } from './header.ts';
import { type StockBlob, TYPE_AUDIO_SCRIPT, TYPE_DSP_STREAM, TYPE_MIDI_BANK, TYPE_NTC_TABLE, TYPE_SRT_TONES, buildStock } from './stock.ts';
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

// The stock MIDI bank (doc/hw/dsp-midi.md facts 2-3): the instrument table and the wave data, the
// same bytes in every EL71, S75 and S68 firmware checked, found by the table's first index words.
const MIDI_TABLE_WORDS = 0x112D;
const MIDI_BANK_BYTES = (MIDI_TABLE_WORDS + 0x155D) * 2;
const MIDI_BANK_SHA256 = '970e27689d1e70b62a21d001fcfc1fd3a45f4d87796e0bb7d42302a7edfc7532';
const MIDI_SIGNATURE = [0x00, 0x09, 0x07, 0x09, 0x0E, 0x09, 0x15, 0x09];

export function findMidiBank(base: Uint8Array, board: Board): StockBlob | undefined {
	for (let at = 0; at + MIDI_BANK_BYTES <= base.length; at += 2) {
		if (base[at] !== 0x00 || base[at + 1] !== 0x09 || !MIDI_SIGNATURE.every((b, i) => base[at + i] === b))
			continue;
		const data = base.subarray(at, at + MIDI_BANK_BYTES);
		if (sha256(data) === MIDI_BANK_SHA256)
			return { name: 'midi-bank', type: TYPE_MIDI_BANK, param: MIDI_TABLE_WORDS, source: board.flash.base + at, data };
	}
	return undefined;
}

// The stock's NTC table for the board temperature (doc/hw/battery.md fact 33): 110 falling s16
// values, the same bytes in every EL71, S75 and S68 firmware checked, found by shape and hash.
const NTC_POINTS = 110;
const NTC_BYTES = NTC_POINTS * 2;
const NTC_SHA256 = '35f5e64a3c8952a882040a7abca08eddd4715461f82bfae17d07b7954aaaa154';

export function findNtcTable(base: Uint8Array, board: Board): StockBlob | undefined {
	const v = view(base);
	for (let at = 0; at + NTC_BYTES <= base.length; at += 2) {
		let i = 0;
		while (i < NTC_POINTS - 1 && v.getInt16(at + 2 * i, true) > v.getInt16(at + 2 * i + 2, true))
			i++;
		if (i < NTC_POINTS - 1 || v.getInt16(at + NTC_BYTES - 2, true) <= 0)
			continue;
		const data = base.subarray(at, at + NTC_BYTES);
		if (sha256(data) === NTC_SHA256)
			return { name: 'ntc-table', type: TYPE_NTC_TABLE, param: NTC_POINTS, source: board.flash.base + at, data };
	}
	return undefined;
}

// The stock's table of SRT tones (doc/hw/srt.md facts S1-S2): 42 records of the format `SRTF`,
// the same 1272 bytes in every EL71, E71 and S75 firmware checked, found by shape and hash.
// Without it FW89 plays no stock ringtone (the reader is lib/srt).
const SRT_TAG = [0x53, 0x52, 0x54, 0x46];
const SRT_TABLE_BYTES = 1272;
const SRT_TONES = 42;
const SRT_SHA256 = '93800d6c9855a41e5e8bdf3c49275319e3ec59a9b5ffa71e6abdcc27201dd670';

export function findSrtTones(base: Uint8Array, board: Board): StockBlob | undefined {
	for (let at = 0; at + SRT_TABLE_BYTES <= base.length; at += 2) {
		if (base[at] !== SRT_TAG[0] || !SRT_TAG.every((b, i) => base[at + i] === b))
			continue;
		const data = base.subarray(at, at + SRT_TABLE_BYTES);
		if (sha256(data) === SRT_SHA256)
			return { name: 'srt-tones', type: TYPE_SRT_TONES, param: SRT_TONES, source: board.flash.base + at, data };
	}
	return undefined;
}

// Step 2: the vendor blobs for the stock region, each checked against the board's hashes; the
// NTC table when the base has it (without it FW89 holds the ramp's temperature state at 0); the
// MIDI bank only when asked for (D75: off by default).
export function extractStock(base: Uint8Array, board: Board, warn: (text: string) => void, midiBank = false): StockBlob[] {
	const blobs = extractDsp(base, board, warn);
	const script = extractAudioScript(base, board, warn);
	const ntc = findNtcTable(base, board);
	if (ntc)
		blobs.push(ntc);
	else
		warn('the base has no stock NTC table (doc/hw/battery.md fact 33): FW89 will not read the board temperature');
	if (midiBank) {
		const bank = findMidiBank(base, board);
		if (!bank)
			fail('--stock-midi-bank: the base has no stock MIDI bank (doc/hw/dsp-midi.md fact 3)');
		blobs.push(bank);
	}
	// Without the table (another firmware version) there is no entry: FW89 plays no stock ringtone.
	const tones = findSrtTones(base, board);
	if (tones)
		blobs.push(tones);
	if (script)
		blobs.push(script);
	return blobs;
}

// The stock audio-routing script (doc/hw/audio-scripts.md facts 1-3, D85): at the board's address,
// else wherever the base keeps it, found by the header's format words 2, 22, 1, 4 (words 15-18).
// Only an accepted hash with its length counts.
const SCRIPT_FORMAT = [0x02, 0x00, 0x16, 0x00, 0x01, 0x00, 0x04, 0x00];
const SCRIPT_FORMAT_AT = 0x15 * 2;

function acceptedScript(base: Uint8Array, at: number, audio: NonNullable<Board['audio']>): number {
	for (let i = 0; i < audio.sha256.length; i++) {
		const bytes = audio.words[i] * 2;
		if (at >= 0 && at + bytes <= base.length && sha256(base.subarray(at, at + bytes)) === audio.sha256[i])
			return bytes;
	}
	return 0;
}

export function findAudioScript(base: Uint8Array, board: Board): StockBlob | undefined {
	const audio = board.audio!;
	const blob = (at: number, bytes: number): StockBlob => ({
		name: 'audio-script', type: TYPE_AUDIO_SCRIPT, param: view(base).getUint16(at, true),
		source: board.flash.base + at, data: base.subarray(at, at + bytes),
	});
	const hint = offsetOf(board, audio.script!);
	let bytes = acceptedScript(base, hint, audio);
	if (bytes)
		return blob(hint, bytes);
	for (let p = SCRIPT_FORMAT_AT; p + SCRIPT_FORMAT.length <= base.length; p += 2) {
		if (base[p] !== 0x02 || !SCRIPT_FORMAT.every((b, i) => base[p + i] === b))
			continue;
		const at = p - SCRIPT_FORMAT_AT;
		if (at !== hint && (bytes = acceptedScript(base, at, audio)))
			return blob(at, bytes);
	}
	return undefined;
}

function extractAudioScript(base: Uint8Array, board: Board, warn: (text: string) => void): StockBlob | undefined {
	if (!board.audio)
		return undefined;
	if (!board.audio.sha256.length) {
		warn(`board "${board.name}" accepts no audio script (${board.file} lists no hashes): FW89 will play no sound`);
		return undefined;
	}
	const script = findAudioScript(base, board);
	if (!script)
		fail(`the base has no audio script that ${board.file} accepts (not at ${hex(board.audio.script!)} nor elsewhere): another firmware version?`);
	return script;
}

function extractDsp(base: Uint8Array, board: Board, warn: (text: string) => void): StockBlob[] {
	const dsp = board.dsp;
	if (!dsp || !dsp.sha256.length) {
		warn(`board "${board.name}" accepts no DSP startup stream yet (${board.file} lists no hashes): the stock region stays erased`);
		return [];
	}
	const found = findDspStream(base, board);
	if (typeof found === 'string')
		fail(`the base has no DSP startup stream that ${board.file} accepts (at ${hex(dsp.stream!)}: ${found}; none elsewhere): another firmware version?`);
	return [found];
}

// The DSP startup stream (doc/hw/dsp-boot.md facts 18, 23), as RAM boot's dsp_stream_search()
// finds it: at the board's address, else the first chain of records from a PLOAD to P:0000 up to
// a BRANCH whose SHA-256 is accepted. Otherwise what is at the board's address.
export function findDspStream(base: Uint8Array, board: Board): StockBlob | string {
	const dsp = board.dsp!;
	const accepted = (at: number): StockBlob | string => {
		const stream = walkStream(base, at, board.flash.base + at);
		if (typeof stream === 'string')
			return stream;
		const data = base.subarray(at, at + stream.length);
		const hash = sha256(data);
		if (!dsp.sha256.includes(hash))
			return `a ${stream.length}-byte stream with SHA-256 ${hash}`;
		return { name: 'dsp-stream', type: TYPE_DSP_STREAM, param: dsp.mask, source: board.flash.base + at, data };
	};
	const hint = offsetOf(board, dsp.stream!);
	const atHint = accepted(hint);
	if (typeof atHint !== 'string')
		return atHint;
	for (let at = 0; at + 6 <= base.length; at += 2) {
		if (at === hint || !streamStartsAt(base, at))
			continue;
		const blob = accepted(at);
		if (typeof blob !== 'string')
			return blob;
	}
	return atHint;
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

// Another phone of the same image and its own backup: its audio script joins the stock region,
// so that one install file serves both phones (the runtime takes the script its board accepts).
export interface OtherPhone {
	base: Uint8Array;
	board: Board;
}

export function otherScript(other: OtherPhone, board: Board, blobs: StockBlob[]): StockBlob | undefined {
	if (!board.image || other.board.image !== board.image)
		fail(`board "${other.board.name}" doesn't share board "${board.name}"'s image: one install file can't serve both`);
	for (const kind of IMAGE_KINDS) {
		const place = (b: Board) => JSON.stringify(b.regions.filter((r) => r.kind === kind).map((r) => [r.start, r.size]));
		if (place(board) !== place(other.board))
			fail(`boards "${board.name}" and "${other.board.name}" place region ${kind} differently`);
	}
	checkBase(other.base, other.board);
	if (!other.board.audio?.sha256.length)
		fail(`board "${other.board.name}" accepts no audio script (${other.board.file} lists no hashes)`);
	const script = findAudioScript(other.base, other.board);
	if (!script)
		fail(`the ${other.board.name} base has no audio script that ${other.board.file} accepts: another firmware version?`);
	const hash = sha256(script.data);
	return blobs.some((b) => b.type === TYPE_AUDIO_SCRIPT && sha256(b.data) === hash) ? undefined : script;
}

export interface BuildInput {
	base: Uint8Array;
	board: Board;
	image: Uint8Array;
	dataImage?: Uint8Array;
	midiBank?: boolean;
	also?: OtherPhone[];
	warn: (text: string) => void;
}

export function buildFlash({ base, board, image, dataImage, midiBank, also, warn }: BuildInput): { flash: Uint8Array; blobs: StockBlob[] } {
	checkBase(base, board);
	const blobs = extractStock(base, board, warn, midiBank);
	for (const other of also ?? []) {
		const script = otherScript(other, board, blobs);
		if (script)
			blobs.push({ ...script, name: `script-${other.board.name}` });
	}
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
