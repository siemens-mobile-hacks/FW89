// SPDX-License-Identifier: MIT
// Emulator-only diagnostic and S66 application images (doc/hw/sgold-flash.md).
// No installation map or fullflash output.
import { readFileSync, writeFileSync } from 'node:fs';
import type { Board } from './board.ts';
import { headerFields, makeImage, readElf } from './image.ts';

const [elf, out, profile] = process.argv.slice(2);
if (profile && profile !== 's66full')
	throw new Error('unknown SGOLD image profile');
const full = profile === 's66full';
const board: Board = {
	name: full ? 's66full' : 'r65diag',
	file: 'doc/hw/sgold-flash.md',
	flash: { base: 0xA0000000, size: 0x2000000, block: 0x20000, mapVersion: 1, imageIntoApps: false },
	regions: [
		{ name: 'fw', kind: 'fw', start: 0xA0080000, size: full ? 0xD80000 : 0x180000 },
		// The diagnostic has no saved stock copy or recovery entry.
		{ name: 'stock', kind: 'stock', start: 0, size: 0 },
	],
	bootcore: { name: 'BC65', version: 0x0200 },
	hardwareId: full ? 333 : 0,
};

const diagnostic = makeImage(board, readElf(readFileSync(elf), elf), headerFields({}));
writeFileSync(out, diagnostic);
