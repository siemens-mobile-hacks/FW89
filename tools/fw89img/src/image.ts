// SPDX-License-Identifier: MIT
// mkimage: the flat image of an ELF's loadable segments at their load addresses (as `objcopy -O
// binary` would make it, but with gaps filled with 0xFF), with the header filled in.
import { execFileSync } from 'node:child_process';
import { type Board, REPO_ROOT, imageRoom, imageRoomText, regionOf } from './board.ts';
import { type HeaderFields, FLAG_DEBUG, FLAG_DIRTY, HEADER_END, checkImage, versionNumber, writeHeader } from './header.ts';
import { fail, hex, view } from './util.ts';

const PT_LOAD = 1;
const EM_ARM = 40;

export interface Segment {
	address: number;
	data: Uint8Array;
}

export interface Elf {
	entry: number;
	segments: Segment[];
}

export function readElf(data: Uint8Array, what = 'ELF'): Elf {
	if (data.length < 0x34 || data[0] !== 0x7F || data[1] !== 0x45 || data[2] !== 0x4C || data[3] !== 0x46)
		fail(`${what} is not an ELF file`);
	if (data[4] !== 1 || data[5] !== 1)
		fail(`${what} is not a 32-bit little-endian ELF`);
	const v = view(data);
	if (v.getUint16(0x12, true) !== EM_ARM)
		fail(`${what} is not an ARM ELF`);
	const phoff = v.getUint32(0x1C, true);
	const phentsize = v.getUint16(0x2A, true);
	const phnum = v.getUint16(0x2C, true);
	if (phentsize < 0x20 || phoff + phnum * phentsize > data.length)
		fail(`${what} has a damaged program header table`);
	const segments: Segment[] = [];
	for (let i = 0; i < phnum; i++) {
		const at = phoff + i * phentsize;
		const type = v.getUint32(at, true);
		const offset = v.getUint32(at + 4, true);
		const paddr = v.getUint32(at + 12, true);
		const filesz = v.getUint32(at + 16, true);
		if (type !== PT_LOAD || filesz === 0)
			continue;
		if (offset + filesz > data.length)
			fail(`${what}: segment ${i} runs past the end of the file`);
		segments.push({ address: paddr, data: data.subarray(offset, offset + filesz) });
	}
	if (!segments.length)
		fail(`${what} has no loadable data`);
	return { entry: v.getUint32(0x18, true), segments };
}

// The git id for the header: the first 32 bits of HEAD, and whether the tree has changes.
export function gitState(dir = REPO_ROOT): { gitId: number; dirty: boolean } {
	try {
		const head = execFileSync('git', ['-C', dir, 'rev-parse', 'HEAD'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] });
		const status = execFileSync('git', ['-C', dir, 'status', '--porcelain', '--untracked-files=no'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] });
		return { gitId: parseInt(head.slice(0, 8), 16) >>> 0, dirty: status.trim() !== '' };
	} catch {
		return { gitId: 0, dirty: false };
	}
}

export function makeImage(board: Board, elf: Elf, fields: HeaderFields): Uint8Array {
	const fw = regionOf(board, 'fw');
	const fwEnd = fw.start + imageRoom(board);
	const segments = [...elf.segments].sort((a, b) => a.address - b.address);
	let end = fw.start + HEADER_END;
	for (const [i, s] of segments.entries()) {
		const sEnd = s.address + s.data.length;
		if (s.address < fw.start || sEnd > fwEnd)
			fail(`ELF segment at ${hex(s.address)}-${hex(sEnd - 1)} lies outside the fw region ${hex(fw.start)}-${hex(fwEnd - 1)}`);
		if (i && s.address < segments[i - 1].address + segments[i - 1].data.length)
			fail(`ELF segments overlap at ${hex(s.address)}`);
		end = Math.max(end, sEnd);
	}
	const length = (end - fw.start + 3) & ~3;
	if (length > fwEnd - fw.start)
		fail(`the image would be ${length} bytes; ${imageRoomText(board)}`);

	const image = new Uint8Array(length).fill(0xFF);
	for (const s of segments)
		image.set(s.data, s.address - fw.start);
	const given = image.slice(0, HEADER_END);
	writeHeader(image, board, elf.entry, fields);
	for (let i = 0; i < HEADER_END; i++) {
		if (given[i] !== 0xFF && given[i] !== 0x00 && given[i] !== image[i])
			fail(`the ELF puts data at ${hex(fw.start + i)}, inside the header (0x00-0xFF of the image); reserve that space for mkimage`);
	}
	checkImage(image, board, 'the new image');
	return image;
}

export function headerFields(options: { version?: string; gitId?: string; dirty?: boolean; debug?: boolean }): HeaderFields {
	let { gitId, dirty } = gitState();
	if (options.gitId !== undefined) {
		if (!/^[0-9a-fA-F]{1,8}$/.test(options.gitId))
			fail(`bad --git-id "${options.gitId}": give up to 8 hex digits`);
		gitId = parseInt(options.gitId, 16) >>> 0;
		dirty = !!options.dirty;
	} else if (options.dirty) {
		dirty = true;
	}
	return {
		fwVersion: versionNumber(options.version ?? '0.0.0'),
		gitId,
		flags: (dirty ? FLAG_DIRTY : 0) | (options.debug ? FLAG_DEBUG : 0),
	};
}
