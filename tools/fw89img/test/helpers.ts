// SPDX-License-Identifier: MIT
// Synthetic boards, flashes and ELF files for the tests. Nothing here comes from a
// real phone.
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { type Board, REPO_ROOT, loadBoard } from '../src/board.ts';
import { makeImage } from '../src/image.ts';
import { sha256 } from '../src/util.ts';

export const TOOL = join(REPO_ROOT, 'tools', 'fw89img', 'fw89img');
export const TMP_ROOT = join(REPO_ROOT, 'build', 'host-tests', 'fw89img');

export function tmpDir(): string {
	mkdirSync(TMP_ROOT, { recursive: true });
	return mkdtempSync(join(TMP_ROOT, 't-'));
}

// A 2 MiB flash with 64 KiB blocks, laid out like the real boards: fw, then the apps area up to
// data (flash map 5).
export function boardToml(overrides: { extra?: string; regions?: string } = {}): string {
	const regions = overrides.regions ?? [
		['BCORE', 'kept', 0xA0000000, 0x40000],
		['EELITE', 'kept', 0xA0040000, 0x40000],
		['fw', 'fw', 0xA0080000, 0x80000],
		['apps', 'apps', 0xA0100000, 0x60000],
		['data', 'data', 0xA0160000, 0x80000],
		['EEFULL', 'kept', 0xA01E0000, 0x10000],
		['spare', 'spare', 0xA01F0000, 0x10000],
	].map(([name, kind, start, size]) => `[[flash.region]]\nname = "${name}"\nkind = "${kind}"\nstart = 0x${start.toString(16)}\nsize = 0x${size.toString(16)}\n`).join('\n');
	return `[flash]
base = 0xA0000000
size = 0x200000
block = 0x10000
map_version = 1
apps_min = 0xA0120000
apps_max = 0xA0180000

${regions}
[bootcore]
name = "BC85"
version = 0x0300
${overrides.extra ?? ''}`;
}

// A boards directory with one board "test" (and the given TOML).
export function testBoard(toml = boardToml(), name = 'test'): { dir: string; board: Board } {
	const dir = tmpDir();
	writeFileSync(join(dir, `${name}.toml`), toml);
	return { dir, board: loadBoard(name, dir) };
}

function fill(data: Uint8Array, start: number, length: number, seed: number): void {
	let x = seed;
	for (let i = start; i < start + length; i++) {
		x = (x * 1103515245 + 12345) >>> 0;
		data[i] = x >>> 24;
	}
}

// A base fullflash for the test board: kept regions with data, a bootcore marker, an old firmware,
// and old file-system data under the apps and data regions.
export function testBase(): Uint8Array {
	const base = new Uint8Array(0x200000).fill(0xFF);
	fill(base, 0x2000, 0x3E000, 1);
	fill(base, 0x40000, 0x8000, 2);
	fill(base, 0x1E0000, 0x4000, 3);
	base.set(Buffer.from('BC85\0\0\0\0', 'latin1'), 0xC70);
	base.set([0x00, 0x03, 0x4C, 0x53], 0x1200);
	fill(base, 0x80000, 0x80000, 4);
	fill(base, 0x100000, 0xE0000, 5);
	return base;
}

// A minimal ARM ELF32 with one PT_LOAD per segment (p_paddr = p_vaddr = address).
export function makeElf(entry: number, segments: { address: number; data: Uint8Array }[]): Uint8Array {
	const ehsize = 0x34;
	const phsize = 0x20;
	let offset = ehsize + phsize * segments.length;
	const total = offset + segments.reduce((n, s) => n + s.data.length, 0);
	const elf = new Uint8Array(total);
	const v = new DataView(elf.buffer);
	elf.set([0x7F, 0x45, 0x4C, 0x46, 1, 1, 1], 0);
	v.setUint16(0x10, 2, true);
	v.setUint16(0x12, 40, true);
	v.setUint32(0x14, 1, true);
	v.setUint32(0x18, entry, true);
	v.setUint32(0x1C, ehsize, true);
	v.setUint16(0x28, ehsize, true);
	v.setUint16(0x2A, phsize, true);
	v.setUint16(0x2C, segments.length, true);
	segments.forEach((s, i) => {
		const at = ehsize + i * phsize;
		v.setUint32(at, 1, true);
		v.setUint32(at + 4, offset, true);
		v.setUint32(at + 8, s.address, true);
		v.setUint32(at + 12, s.address, true);
		v.setUint32(at + 16, s.data.length, true);
		v.setUint32(at + 20, s.data.length, true);
		v.setUint32(at + 24, 5, true);
		elf.set(s.data, offset);
		offset += s.data.length;
	});
	return elf;
}

// A dummy program: an endless loop (`b .`), then filler up to LENGTH bytes.
function dummyCode(length: number): Uint8Array {
	const code = new Uint8Array(length).fill(0xA5);
	code.set([0xFE, 0xFF, 0xFF, 0xEA], 0);
	return code;
}

// Its ELF, linked at fw + 0x100 like FW89.
export function dummyElf(fwStart = 0xA0080000, length = 0x1000): Uint8Array {
	return makeElf(fwStart + 0x100, [{ address: fwStart + 0x100, data: dummyCode(length) }]);
}

export const FIELDS = { fwVersion: 0x00010002, gitId: 0x1234ABCD, flags: 0 };

export function dummyImage(board: Board, length = 0x1000): Uint8Array {
	return makeImage(board, { entry: 0xA0080100, segments: [{ address: 0xA0080100, data: dummyCode(length) }] }, FIELDS);
}

export function runTool(args: string[], cwd = REPO_ROOT): { status: number; stdout: string; stderr: string } {
	const r = spawnSync(TOOL, args, { cwd, encoding: 'utf8' });
	return { status: r.status ?? -1, stdout: r.stdout, stderr: r.stderr };
}

export function fileHash(path: string): string {
	return sha256(readFileSync(path));
}
